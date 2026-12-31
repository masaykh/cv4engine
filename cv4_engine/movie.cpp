#include "movie.h"
#include "platform.h"
#include "audio.h"
#include <algorithm>
#include <deque>
#include <math.h>
#include <stdio.h>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
}

namespace cv4engine {

static const double kAhead = 0.7;                /* seconds read in advance */

struct Movie::Impl
{
    Audio& audio;
    AVFormatContext* in = nullptr;
    AVCodecContext *video = nullptr, *sound = nullptr;
    AVPacket* packet = nullptr; AVFrame* frame = nullptr;
    int videoAt = -1, soundAt = -1;
    double perFrame = 1.0 / 30;
    struct Picture { double at; std::vector<uint8_t> rgba; };
    std::deque<Picture> ready;
    std::vector<std::vector<uint8_t>> spare;
    int64_t read = 0;                            /* pictures so far */
    bool ended = false, started = false, finished = false, speaking = false;
    double origin = 0, now = 0, heard = 0;       /* heard: seconds of sound handed over */
    bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
    std::vector<float> pcm;

    explicit Impl(Audio& a) : audio(a) {}
    ~Impl()
    {
        if (speaking) audio.filmEnd();
        if (bgfx::isValid(tex)) bgfx::destroy(tex);
        av_frame_free(&frame); av_packet_free(&packet);
        avcodec_free_context(&video); avcodec_free_context(&sound);
        avformat_close_input(&in);
    }
    AVCodecContext* decoder(int stream)
    {
        const AVCodecParameters* p = in->streams[stream]->codecpar;
        const AVCodec* codec = avcodec_find_decoder(p->codec_id);
        AVCodecContext* c = codec ? avcodec_alloc_context3(codec) : nullptr;
        if (c && (avcodec_parameters_to_context(c, p) < 0 || avcodec_open2(c, codec, nullptr) < 0)) avcodec_free_context(&c);
        return c;
    }
    void addPicture()
    {
        const int w = video->width, h = video->height;
        if (!frame->data[0] || !frame->data[1] || !frame->data[2] || frame->width != w || frame->height != h) return;
        Picture p; p.at = read * perFrame;
        if (!spare.empty()) { p.rgba.swap(spare.back()); spare.pop_back(); }
        p.rgba.resize((size_t)w * h * 4);
        /* BT.601; studio range unless the film says otherwise. */
        const bool full = frame->color_range == AVCOL_RANGE_JPEG;
        const int ky = full ? 65536 : 76309, kr = full ? 91881 : 104597, kgu = full ? 22554 : 25675,
                  kgv = full ? 46802 : 53279, kb = full ? 116130 : 132201, black = full ? 0 : 16;
        auto clip = [](int v) { v >>= 16; return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); };
        for (int y = 0; y < h; ++y) {
            const uint8_t* Y = frame->data[0] + y * frame->linesize[0];
            const uint8_t* U = frame->data[1] + (y / 2) * frame->linesize[1];
            const uint8_t* V = frame->data[2] + (y / 2) * frame->linesize[2];
            uint8_t* o = p.rgba.data() + (size_t)y * w * 4;
            for (int x = 0; x < w; ++x, o += 4) {
                const int l = (Y[x] - black) * ky + 32768, u = U[x / 2] - 128, v = V[x / 2] - 128;
                o[0] = clip(l + kr * v); o[1] = clip(l - kgu * u - kgv * v); o[2] = clip(l + kb * u); o[3] = 255;
            }
        }
        ready.push_back(std::move(p));
        ++read;
    }
    void addSound()
    {
        const int ch = frame->ch_layout.nb_channels, n = frame->nb_samples;
        if (!speaking || ch < 1 || n < 1) return;
        const AVSampleFormat f = (AVSampleFormat)frame->format;
        const bool planar = av_sample_fmt_is_planar(f), real = av_get_packed_sample_fmt(f) == AV_SAMPLE_FMT_FLT;
        if (!real && av_get_packed_sample_fmt(f) != AV_SAMPLE_FMT_S16) return;
        pcm.resize((size_t)n * 2);
        for (int i = 0; i < n; ++i) for (int c = 0; c < 2; ++c) {
            const int s = std::min(c, ch - 1), k = planar ? i : i * ch + s;
            const uint8_t* d = frame->extended_data[planar ? s : 0];
            pcm[(size_t)i * 2 + c] = real ? ((const float*)d)[k] : ((const int16_t*)d)[k] / 32768.0f;
        }
        audio.filmSound(pcm.data(), n);
        heard += (double)n / sound->sample_rate;
    }
    void take(AVCodecContext* c, const AVPacket* p)
    {
        if (avcodec_send_packet(c, p) < 0) { if (c == video && p) ++read; return; }
        while (avcodec_receive_frame(c, frame) >= 0) { if (c == video) addPicture(); else addSound(); av_frame_unref(frame); }
    }
    void readOn()
    {
        for (int n = 0; !ended && n < 40 && (ready.size() < 2 || ready.back().at < now + kAhead); ++n) {
            if (av_read_frame(in, packet) < 0) { ended = true; take(video, nullptr); if (sound) take(sound, nullptr); break; }
            if (packet->stream_index == videoAt) take(video, packet);
            else if (sound && packet->stream_index == soundAt) take(sound, packet);
            av_packet_unref(packet);
        }
    }
};

Movie::Movie(Audio& audio) : m(new Impl(audio)) {}
Movie::~Movie() {}

bool Movie::open(const std::string& file)
{
    if (avformat_open_input(&m->in, cv4engine::nativePath(file).c_str(), nullptr, nullptr) < 0) { fprintf(stderr, "[film] cannot open %s\n", file.c_str()); return false; }
    avformat_find_stream_info(m->in, nullptr);
    m->videoAt = av_find_best_stream(m->in, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    m->soundAt = av_find_best_stream(m->in, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (m->videoAt < 0 || !(m->video = m->decoder(m->videoAt))) { fprintf(stderr, "[film] no picture in %s\n", file.c_str()); return false; }
    if (m->soundAt >= 0) m->sound = m->decoder(m->soundAt);
    const AVRational r = m->in->streams[m->videoAt]->avg_frame_rate;
    if (r.num > 0 && r.den > 0) m->perFrame = av_q2d(av_inv_q(r));
    m->packet = av_packet_alloc(); m->frame = av_frame_alloc();
    m->speaking = m->sound && m->audio.filmBegin(m->sound->sample_rate);
    fprintf(stderr, "[film] %s: %dx%d, %.2f pictures/s, %s\n", file.c_str(), m->video->width, m->video->height, 1 / m->perFrame,
            m->speaking ? "with sound" : m->sound ? "sound is off" : "silent");
    m->readOn();
    return !m->ready.empty();
}

void Movie::step(double seconds)
{
    if (m->finished) return;
    if (!m->started) { m->started = true; m->origin = seconds; }
    double now = seconds - m->origin;
    if (m->speaking) {
        /* What has left the queue has been heard. Follow it, but smoothly. */
        const double left = m->audio.filmWaiting(), at = m->heard - left;
        if (left > 0.02) {
            const double off = at - now;
            m->origin -= fabs(off) > 0.25 ? off : off * 0.1;
            now = seconds - m->origin;
        }
    }
    m->now = std::max(m->now, now);
    m->readOn();
    bool fresh = false; std::vector<uint8_t> show;
    while (!m->ready.empty() && m->ready.front().at <= m->now) {
        if (fresh) m->spare.push_back(std::move(show));
        show = std::move(m->ready.front().rgba); fresh = true;
        m->ready.pop_front();
    }
    if (fresh) {
        const uint16_t w = (uint16_t)m->video->width, h = (uint16_t)m->video->height;
        if (!bgfx::isValid(m->tex)) m->tex = bgfx::createTexture2D(w, h, false, 1, bgfx::TextureFormat::RGBA8, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        bgfx::updateTexture2D(m->tex, 0, 0, 0, 0, w, h, bgfx::copy(show.data(), (uint32_t)show.size()));
        m->spare.push_back(std::move(show));
    }
    if (m->ended && m->ready.empty() && m->now >= m->read * m->perFrame) { m->finished = true; hush(); }
}

bool  Movie::over() const { return m->finished; }
double Movie::played() const { return m->now; }
void  Movie::hush() { if (m->speaking) { m->speaking = false; m->audio.filmEnd(); } }
bgfx::TextureHandle Movie::picture() const { return m->tex; }
float Movie::aspect() const
{
    const int w = m->video->width, h = m->video->height;
    return w == 720 && h >= 468 ? 4.0f / 3.0f : (float)w / h;       /* television sizes */
}

} // namespace cv4engine
