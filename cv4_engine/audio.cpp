#include "audio.h"
#include "platform.h"

#include <SDL3/SDL.h>
#include <pugixml.hpp>
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include <dr_mp3.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <random>
#include <thread>
#include <unordered_map>

namespace cv4engine {
namespace {

constexpr int   kRate = 44100;
constexpr int   kMaxVoices = 64;
constexpr int   kMaxSame = 6;                    /* voices of one script */
constexpr size_t kStreamFrom = 400 * 1024;       /* longer MP3s are decoded as they play */
constexpr size_t kCacheBytes = 96u << 20;
typedef std::chrono::steady_clock Clock;
std::atomic<float> g_rightX{1.0f}, g_rightZ{0.0f};   /* the listener's right, on the ground */

std::string lower(std::string s)
{
    for (char& c : s) c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    return s;
}

struct Clip { std::vector<int16_t> pcm; int channels = 1, rate = kRate; Clock::time_point used; };

/* An MP3 decoded piece by piece. */
struct Stream
{
    std::vector<uint8_t> file; size_t from = 0;
    drmp3 mp3; bool open = false;
    std::vector<int16_t> buf; size_t frames = 0;
    bool begin()
    {
        open = drmp3_init_memory(&mp3, file.data() + from, file.size() - from, nullptr);
        return open && mp3.channels >= 1 && mp3.channels <= 2 && mp3.sampleRate > 0;
    }
    ~Stream() { if (open) drmp3_uninit(&mp3); }
    /* Keeps the last frame, so that reading between two frames goes on. */
    bool more(double& pos, bool loop)
    {
        const size_t ch = mp3.channels, want = 4096;
        const size_t keep = frames ? 1 : 0;
        if (buf.size() < (want + 1) * ch) buf.resize((want + 1) * ch);
        if (keep) for (size_t c = 0; c < ch; ++c) buf[c] = buf[(frames - 1) * ch + c];
        size_t got = (size_t)drmp3_read_pcm_frames_s16(&mp3, want, buf.data() + keep * ch);
        if (!got && loop && drmp3_seek_to_pcm_frame(&mp3, 0))
            got = (size_t)drmp3_read_pcm_frames_s16(&mp3, want, buf.data() + keep * ch);
        if (!got) return false;
        pos -= keep ? (double)(frames - 1) : 0.0;
        if (pos < 0) pos = 0;
        frames = keep + got;
        return true;
    }
};

/* Shared by the voices of one hold(): its loudness now. */
struct Group { std::atomic<float> gain{0}; };

struct Voice
{
    int id = 0, type = Audio::Effects;
    std::string script;
    std::shared_ptr<Clip> clip;
    std::unique_ptr<Stream> stream;
    std::shared_ptr<Group> group;
    double pos = 0, step = 1;
    bool  loop = false, soundtrack = false;
    float volume = 1;                    /* from the script */
    float left = 1, right = 1;           /* from the position */
    float fade = 1, fadeTo = 1, fadeSecs = 1;
    float nowL = -1, nowR = -1;          /* what the last block ended with */
    /* 3D only */
    bool  placed = false;
    Audio::Point at; float full = 0, cutoff = 0;
};

struct Script
{
    bool is3D = false, loop = false;
    std::string sound; int type = Audio::Effects;
    int volume[2] = {100, 100}, pitch[2] = {0, 0}, delay[2] = {0, 0}, skip = 0;
    int around = 0;                      /* 0 at its place, 1 in front, 2 anywhere round the listener */
    int from[2] = {0, 0}, full[2] = {0, 0}, cutoff[2] = {0, 0};
};
struct Scape { float volume = 1; std::vector<std::string> parts; };

} // namespace

struct Audio::Impl
{
    /* What the game thread asks for. */
    struct Ask { int what; std::string script; bool placed; Point at; bool loop; };   /* 0 play, 1 music */
    struct Want { std::string script; float gain; bool placed; Point at; };
    std::mutex askMu; std::condition_variable wake;
    std::deque<Ask> asks;
    std::map<std::string, Want> wants, collecting;
    Point listener;
    std::atomic<bool> quit{false}, songs{false};          /* songs: one is asked for or playing */
    std::thread worker;

    /* The mixer. */
    std::mutex mixMu;
    std::vector<Voice> voices;
    std::vector<float> mixBuf;
    std::atomic<float> vol[Volumes];
    std::atomic<float> songLevel{1.0f};
    SDL_AudioStream* out = nullptr;
    SDL_AudioStream* film = nullptr; int filmRate = 0;
    std::atomic<bool> hush{false}; float loud = 1;       /* loud: the mixer's own */

    /* The worker's own. */
    std::unordered_map<std::string, Script> scripts;
    std::unordered_map<std::string, Scape> scapes;
    std::unordered_map<std::string, std::string> files, alias;    /* sound -> stem; LOOPSTEP_X -> script */
    std::unordered_map<std::string, std::vector<std::string>> onDisk;   /* stem, "stem|": paths */
    std::unordered_map<std::string, std::shared_ptr<Clip>> clips; size_t clipBytes = 0;
    std::unordered_map<std::string, size_t> lastPick;
    std::unordered_map<std::string, Clock::time_point> lastStart;
    std::unordered_map<std::string, bool> told;
    struct Loop { std::string script; std::shared_ptr<Group> group; int voice = 0; float want = 0;
                  bool placed = false; Point at; bool started = false; Clock::time_point next; };
    std::map<std::string, Loop> loops;
    std::vector<std::string> roots;
    std::mt19937 rng{std::random_device{}()};
    int ids = 0, song = 0;
    bool verbose = false;

    float between(int a, int b)
    {
        if (a > b) std::swap(a, b);
        return a == b ? (float)a : std::uniform_real_distribution<float>((float)a, (float)b)(rng);
    }

    /* ── rule files ── */
    bool xml(const char* rel, pugi::xml_document& d) const
    {
        for (const std::string& r : roots) if (d.load_file(std::filesystem::path(r + "/Assets/XML/" + rel).c_str())) return true;
        fprintf(stderr, "[sound] no %s\n", rel);
        return false;
    }
    static int typeOf(const char* s)
    {
        if (!strcmp(s, "GAME_MUSIC"))     return Music;
        if (!strcmp(s, "GAME_SPEECH"))    return Speech;
        if (!strcmp(s, "GAME_AMBIENCE"))  return Ambience;
        if (!strcmp(s, "GAME_INTERFACE")) return Interface;
        return Effects;
    }
    void load()
    {
        pugi::xml_document d;
        if (xml("Audio/AudioDefines.xml", d))
            for (auto n : d.child("AudioDefines").child("SoundDatas").children("SoundData")) {
                std::string f = lower(n.child_value("Filename"));
                while (!f.empty() && f.back() == ' ') f.pop_back();
                files[n.child_value("SoundID")] = f;
            }
        for (int dim = 2; dim <= 3; ++dim) {
            if (!xml(dim == 2 ? "Audio/Audio2DScripts.xml" : "Audio/Audio3DScripts.xml", d)) continue;
            for (auto n : d.child(dim == 2 ? "Script2DSounds" : "Script3DSounds").children()) {
                if (n.type() != pugi::node_element) continue;
                Script s;
                auto num = [&](const char* k) { return atoi(n.child_value(k)); };
                auto two = [&](int* v, const char* a, const char* b) { v[0] = num(a); v[1] = num(b); };
                s.is3D = dim == 3; s.loop = num("bLooping") != 0;
                s.sound = n.child_value("SoundID"); s.type = typeOf(n.child_value("SoundType"));
                two(s.volume, "iMinVolume", "iMaxVolume"); two(s.pitch, "iPitchChangeDown", "iPitchChangeUp");
                two(s.delay, "iMinTimeDelay", "iMaxTimeDelay"); s.skip = num("iNotPlayPercent");
                const char* p = n.child_value("StartPosition");
                s.around = !strcmp(p, "FRONT") ? 1 : !strcmp(p, "RANDOM") ? 2 : 0;
                two(s.from, "iMinDistanceFromListener", "iMaxDistanceFromListener");
                two(s.full, "iMinDistanceForMaxVolume", "iMaxDistanceForMaxVolume");
                two(s.cutoff, "iMinCutoffDistance", "iMaxCutoffDistance");
                scripts.emplace(n.child_value("ScriptID"), s);
            }
        }
        if (xml("Audio/AudioSoundscapeScripts.xml", d))
            for (auto n : d.child("ScriptSoundscapes").children("ScriptSoundscape")) {
                Scape s;
                s.volume = atoi(n.child_value("iMaxVolume")) / 100.0f;
                for (auto e : n.children("SoundscapeElement")) s.parts.push_back(e.child_value("ScriptID"));
                scapes.emplace(n.child_value("ScriptID"), s);
            }
        if (xml("GlobalTypes.xml", d))
            for (auto n : d.child("Civ4Types").child("FootstepAudioTags").children("FootstepAudioTag"))
                alias[n.child_value("FootstepAudioType")] = n.child_value("FootstepAudioTagString");
        size_t count = 0;
        for (const std::string& r : roots) {
            std::error_code ec;
            const std::string base = r + "/Assets/";
            std::unordered_map<std::string, std::vector<std::string>> here;
            for (std::filesystem::recursive_directory_iterator it(base + "Sounds", ec), end; !ec && it != end; it.increment(ec)) {
                if (!it->is_regular_file(ec)) continue;
                const std::string path = it->path().generic_string();
                std::string rel = lower(path.substr(base.size()));
                const size_t dot = rel.rfind('.');
                if (dot == std::string::npos || (rel.compare(dot, 4, ".wav") && rel.compare(dot, 4, ".mp3"))) continue;
                rel.resize(dot);
                here[rel].push_back(path); ++count;
                /* Name-000, Name-001... are takes of one sound. */
                const size_t dash = rel.rfind('-');
                if (dash != std::string::npos && dash + 1 < rel.size() && rel.find_first_not_of("0123456789", dash + 1) == std::string::npos)
                    here[rel.substr(0, dash) + "|"].push_back(path);
            }
            for (auto& kv : here) { std::sort(kv.second.begin(), kv.second.end()); onDisk.emplace(kv.first, std::move(kv.second)); }
        }
        fprintf(stderr, "[sound] %zu scripts, %zu soundscapes, %zu files\n", scripts.size(), scapes.size(), count);
    }
    const std::vector<std::string>* takes(const std::string& sound) const
    {
        auto f = files.find(sound);
        if (f == files.end()) return nullptr;
        auto it = onDisk.find(f->second + "|");
        if (it == onDisk.end()) it = onDisk.find(f->second);
        return it == onDisk.end() ? nullptr : &it->second;
    }
    void once(const std::string& key, const char* text)
    {
        if (!told[key]) { told[key] = true; fprintf(stderr, "[sound] %s: %s\n", key.c_str(), text); }
    }

    /* ── files ── */
    static bool readFile(const std::string& path, std::vector<uint8_t>& out)
    {
        size_t n = 0;
        void* p = SDL_LoadFile(cv4engine::nativePath(path).c_str(), &n);
        if (!p) return false;
        out.assign((uint8_t*)p, (uint8_t*)p + n);
        SDL_free(p);
        return n > 0;
    }
    /* Where MP3 data begins: at once, or inside a WAV that only wraps it. -1: neither. */
    static long mp3At(const std::string& path, const std::vector<uint8_t>& f)
    {
        if (path.size() > 4 && lower(path.substr(path.size() - 4)) == ".mp3") return 0;
        if (f.size() < 12 || memcmp(&f[0], "RIFF", 4)) return -1;
        auto u32 = [&](size_t i) { uint32_t v; memcpy(&v, &f[i], 4); return v; };
        bool mp3 = false;
        for (size_t i = 12; i + 8 <= f.size(); ) {
            const size_t n = u32(i + 4);
            if (!memcmp(&f[i], "fmt ", 4) && i + 10 <= f.size()) mp3 = f[i + 8] == 0x55 && f[i + 9] == 0;
            if (!memcmp(&f[i], "data", 4)) return mp3 ? (long)(i + 8) : -1;
            i += 8 + n + (n & 1);
        }
        return -1;
    }
    bool open(const std::string& path, Voice& v)
    {
        auto it = clips.find(path);
        if (it != clips.end()) { it->second->used = Clock::now(); v.clip = it->second; return true; }
        std::vector<uint8_t> f;
        if (!readFile(path, f)) { once(path, "cannot read"); return false; }
        const long at = mp3At(path, f);
        if (at >= 0 && f.size() > kStreamFrom) {
            auto s = std::make_unique<Stream>();
            s->file = std::move(f); s->from = (size_t)at;
            if (!s->begin()) { once(path, "not an MP3 we can decode"); return false; }
            v.stream = std::move(s);
            return true;
        }
        auto c = std::make_shared<Clip>();
        if (at >= 0) {
            drmp3_config cfg; drmp3_uint64 n = 0;
            int16_t* p = drmp3_open_memory_and_read_pcm_frames_s16(f.data() + at, f.size() - at, &cfg, &n, nullptr);
            if (!p || cfg.channels > 2) { if (p) drmp3_free(p, nullptr); once(path, "not an MP3 we can decode"); return false; }
            c->channels = (int)cfg.channels; c->rate = (int)cfg.sampleRate;
            c->pcm.assign(p, p + n * cfg.channels);
            drmp3_free(p, nullptr);
        } else {
            SDL_AudioSpec spec; Uint8* raw = nullptr; Uint32 n = 0;
            if (!SDL_LoadWAV_IO(SDL_IOFromConstMem(f.data(), f.size()), true, &spec, &raw, &n)) { once(path, SDL_GetError()); return false; }
            const SDL_AudioSpec to = { SDL_AUDIO_S16, std::min(2, spec.channels), spec.freq };
            Uint8* pcm = nullptr; int m = 0;
            const bool ok = SDL_ConvertAudioSamples(&spec, raw, (int)n, &to, &pcm, &m);
            SDL_free(raw);
            if (!ok) { once(path, SDL_GetError()); return false; }
            c->channels = to.channels; c->rate = to.freq;
            c->pcm.assign((int16_t*)pcm, (int16_t*)pcm + m / 2);
            SDL_free(pcm);
        }
        if (c->pcm.size() < (size_t)c->channels * 2) { once(path, "empty"); return false; }
        c->used = Clock::now();
        clipBytes += c->pcm.size() * 2;
        while (clipBytes > kCacheBytes) {
            auto old = clips.end();
            for (auto k = clips.begin(); k != clips.end(); ++k)
                if (k->second.use_count() == 1 && (old == clips.end() || k->second->used < old->second->used)) old = k;
            if (old == clips.end()) break;
            clipBytes -= old->second->pcm.size() * 2;
            clips.erase(old);
        }
        clips[path] = c;
        v.clip = c;
        return true;
    }

    /* ── starting and placing ── */
    void place(Voice& v, const Point& ear) const
    {
        const float dx = v.at.x - ear.x, dy = v.at.y - ear.y, dz = v.at.z - ear.z;
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        float g = d <= v.full ? 1.0f : d >= v.cutoff ? 0.0f
                : v.full / d * std::min(1.0f, 4.0f * (v.cutoff - d) / v.cutoff);
        /* To the right of the camera, which the scripts can turn (east when it faces north). */
        const float pan = d > 1 ? 0.8f * (dx * g_rightX.load() + dz * g_rightZ.load()) / std::max(d, 200.0f) : 0.0f;
        v.left = g * sqrtf(0.5f * (1 - pan)) * 1.4142f;
        v.right = g * sqrtf(0.5f * (1 + pan)) * 1.4142f;
    }
    /* The new voice's number, 0 if nothing plays. */
    int begin(std::string name, const Point* at, std::shared_ptr<Group> group, int loop /* -1: as the script says */)
    {
        auto al = alias.find(name);
        if (al != alias.end()) name = al->second;
        auto it = scripts.find(name);
        if (it == scripts.end()) { if (name.find("NOSOUND") == std::string::npos) once(name, "no such script"); return 0; }
        const Script& s = it->second;
        const auto now = Clock::now();
        if (s.skip && between(0, 100) < s.skip) return 0;
        if (!group) {                                       /* a troop's feet are one sound */
            auto& last = lastStart[name];
            if (now - last < std::chrono::milliseconds(35)) return 0;
            last = now;
        }
        Point ear; { std::lock_guard<std::mutex> lk(askMu); ear = listener; }
        Voice v;
        v.type = s.type; v.script = name; v.group = std::move(group);
        v.volume = between(s.volume[0], s.volume[1]) / 100.0f;
        v.loop = loop < 0 ? s.loop && !s.delay[0] && !s.delay[1] : loop != 0;
        if (s.is3D && (at || s.around)) {
            v.placed = true;
            v.full = between(s.full[0], s.full[1]); v.cutoff = std::max(v.full + 1, between(s.cutoff[0], s.cutoff[1]));
            if (s.around) {
                const float d = between(s.from[0], s.from[1]), a = s.around == 1 ? 0.0f : between(0, 628) / 100.0f;
                v.at = { ear.x + d * sinf(a), ear.y, ear.z + d * cosf(a) };
                v.cutoff = std::max(v.cutoff, d * 1.35f);   /* some are placed right at their cutoff */
            } else v.at = *at;
            place(v, ear);
            if (v.left + v.right <= 0.001f) return 0;
        }
        const std::vector<std::string>* t = takes(s.sound);
        if (!t) { once(name, "has no file"); return 0; }
        size_t pick = t->size() > 1 ? rng() % t->size() : 0;
        if (t->size() > 1 && pick == lastPick[name]) pick = (pick + 1) % t->size();
        lastPick[name] = pick;
        if (!open((*t)[pick], v)) return 0;
        const float rate = (float)(v.clip ? v.clip->rate : (int)v.stream->mp3.sampleRate);
        v.step = std::max(0.25f * rate, rate + between(s.pitch[0], s.pitch[1])) / kRate;
        v.id = ++ids;
        if (verbose || !told["+" + name]) {
            told["+" + name] = true;
            fprintf(stderr, "[sound] play %s %s vol %.2f%s\n", name.c_str(), (*t)[pick].substr((*t)[pick].rfind('/') + 1).c_str(),
                    v.volume * (v.placed ? 0.5f * (v.left + v.right) : 1.0f), v.loop ? " loop" : "");
        }
        std::lock_guard<std::mutex> lk(mixMu);
        int same = 0;
        for (const Voice& o : voices) same += o.script == name;
        if (voices.size() >= (size_t)kMaxVoices || (same >= kMaxSame && !v.group)) return 0;
        voices.push_back(std::move(v));
        return ids;
    }
    bool alive(int id)
    {
        if (!id) return false;
        std::lock_guard<std::mutex> lk(mixMu);
        for (const Voice& v : voices) if (v.id == id) return true;
        return false;
    }
    void fadeOut(int id, float secs)
    {
        std::lock_guard<std::mutex> lk(mixMu);
        for (Voice& v : voices) if (v.id == id) { v.fadeTo = 0; v.fadeSecs = secs; }
    }

    void work()
    {
        load();
        auto last = Clock::now();
        while (!quit) {
            std::deque<Ask> todo; std::map<std::string, Want> want; Point ear;
            {
                std::unique_lock<std::mutex> lk(askMu);
                wake.wait_for(lk, std::chrono::milliseconds(20), [&] { return quit || !asks.empty(); });
                todo.swap(asks); want = wants; ear = listener;
            }
            const auto now = Clock::now();
            const float dt = std::chrono::duration<float>(now - last).count();
            last = now;
            for (const Ask& a : todo) {
                if (a.what == 0) { begin(a.script, a.placed ? &a.at : nullptr, nullptr, 0); continue; }
                if (song) fadeOut(song, 1.5f);
                song = a.script.empty() ? 0 : begin(a.script, nullptr, std::make_shared<Group>(), a.loop);
                if (song) {
                    std::lock_guard<std::mutex> lk(mixMu);
                    for (Voice& v : voices) if (v.id == song) { v.group.reset(); v.soundtrack = true; }
                }
                songs = song != 0;
            }
            if (song && !alive(song)) { song = 0; std::lock_guard<std::mutex> lk(askMu); if (asks.empty()) songs = false; }
            /* A soundscape is one loop for each of its parts. */
            for (auto& kv : loops) kv.second.want = 0;
            auto one = [&](const std::string& key, const std::string& script, const Want& w, float gain) {
                Loop& l = loops[key];
                if (!l.group) { l.group = std::make_shared<Group>(); l.script = script; l.next = now; }
                l.want = gain; l.placed = w.placed; l.at = w.at;
            };
            for (const auto& kv : want) {
                const Want& w = kv.second;
                auto s = scapes.find(w.script);
                if (s == scapes.end()) { one(kv.first, w.script, w, w.gain); continue; }
                for (size_t i = 0; i < s->second.parts.size(); ++i)
                    one(kv.first + "#" + std::to_string(i), s->second.parts[i], w, w.gain * s->second.volume);
            }
            for (auto it = loops.begin(); it != loops.end(); ) {
                Loop& l = it->second;
                const float g = l.group->gain, stepBy = dt / 0.8f;
                const float n = g < l.want ? std::min(l.want, g + stepBy) : std::max(l.want, g - stepBy);
                l.group->gain = n;
                if (l.want <= 0 && n <= 0) { if (l.voice) fadeOut(l.voice, 0.05f); it = loops.erase(it); continue; }
                if (l.voice && !alive(l.voice)) {
                    l.voice = 0;
                    auto s = scripts.find(l.script);
                    const float wait = s == scripts.end() ? 1e6f : std::max(20.0f, between(s->second.delay[0], s->second.delay[1]));
                    l.next = now + std::chrono::milliseconds((int)wait);
                }
                if (!l.voice && l.want > 0 && now >= l.next) {
                    if (!l.started) {                       /* birds do not all sing the moment one looks */
                        l.started = true;
                        auto s = scripts.find(l.script);
                        if (s != scripts.end() && s->second.delay[1] > 0) {
                            l.next = now + std::chrono::milliseconds((int)between(0, s->second.delay[1])); ++it; continue; }
                    }
                    l.voice = begin(l.script, l.placed ? &l.at : nullptr, l.group, -1);
                    if (!l.voice) l.next = now + std::chrono::seconds(3);
                }
                if (l.voice && l.placed) {
                    std::lock_guard<std::mutex> lk(mixMu);
                    for (Voice& v : voices) if (v.id == l.voice && v.placed) v.at = l.at;
                }
                ++it;
            }
            std::lock_guard<std::mutex> lk(mixMu);
            for (Voice& v : voices) if (v.placed) place(v, ear);
        }
    }

    /* ── mixing ── */
    void mix(float* o, int frames)
    {
        memset(o, 0, sizeof(float) * 2 * (size_t)frames);
        std::lock_guard<std::mutex> lk(mixMu);
        const float secs = frames / (float)kRate, master = vol[Master];
        for (Voice& v : voices) {
            if (v.fade != v.fadeTo) {
                const float by = secs / std::max(0.01f, v.fadeSecs);
                v.fade = v.fade < v.fadeTo ? std::min(v.fadeTo, v.fade + by) : std::max(v.fadeTo, v.fade - by);
            }
            const float g = master * vol[v.type] * v.volume * v.fade * (v.group ? v.group->gain.load() : 1.0f)
                          * (v.soundtrack ? songLevel.load() : 1.0f);
            const float toL = g * v.left, toR = g * v.right;
            if (v.nowL < 0) { v.nowL = toL; v.nowR = toR; }
            const float dl = (toL - v.nowL) / frames, dr = (toR - v.nowR) / frames;
            const int ch = v.clip ? v.clip->channels : (int)v.stream->mp3.channels;
            for (int i = 0; i < frames; ++i) {
                size_t n = v.clip ? v.clip->pcm.size() / (size_t)ch : v.stream->frames;
                if ((size_t)v.pos + 1 >= n) {
                    bool on;
                    if (v.clip) { on = v.loop; if (on) v.pos = fmod(v.pos, (double)(n - 1)); }
                    else on = v.stream->more(v.pos, v.loop);
                    if (!on || (size_t)v.pos + 1 >= (v.clip ? n : v.stream->frames)) { v.id = 0; break; }
                }
                const int16_t* p = (v.clip ? v.clip->pcm.data() : v.stream->buf.data()) + (size_t)v.pos * (size_t)ch;
                const float f = (float)(v.pos - floor(v.pos));
                const float l = p[0] + (p[ch] - p[0]) * f, r = ch == 1 ? l : p[1] + (p[ch + 1] - p[1]) * f;
                v.nowL += dl; v.nowR += dr;
                o[2 * i]     += l * v.nowL * (1.0f / 32768);
                o[2 * i + 1] += r * v.nowR * (1.0f / 32768);
                v.pos += v.step;
            }
            v.nowL = toL; v.nowR = toR;
            if (v.fadeTo <= 0 && v.fade <= 0) v.id = 0;
        }
        voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return !v.id; }), voices.end());
        /* Out of the way of a film, and back. */
        const float to = hush ? 0.0f : 1.0f;
        if (loud != to || to == 0) for (int i = 0; i < frames; ++i) {
            loud = to < loud ? std::max(to, loud - 1.0f / (0.3f * kRate)) : std::min(to, loud + 1.0f / (1.0f * kRate));
            o[2 * i] *= loud; o[2 * i + 1] *= loud;
        }
        /* Many at once bend rather than crackle. */
        for (int i = 0; i < 2 * frames; ++i) {
            const float a = fabsf(o[i]);
            if (a > 0.8f) o[i] = copysignf(0.8f + 0.2f * tanhf((a - 0.8f) / 0.2f), o[i]);
        }
    }
    static void SDLCALL feed(void* self, SDL_AudioStream* s, int need, int)
    {
        Impl* me = (Impl*)self;
        const int frames = need / (int)(2 * sizeof(float));
        if (frames <= 0) return;
        if (me->mixBuf.size() < (size_t)frames * 2) me->mixBuf.resize((size_t)frames * 2);
        me->mix(me->mixBuf.data(), frames);
        SDL_PutAudioStreamData(s, me->mixBuf.data(), frames * 2 * (int)sizeof(float));
    }
};

Audio::Audio() : m(new Impl) { for (auto& v : m->vol) v = 1.0f; }
Audio::~Audio() { stop(); }

bool Audio::start(const std::vector<std::string>& assetRoots)
{
    if (m->out) return true;
    m->roots = assetRoots;
    m->verbose = SDL_getenv("CV4_SOUND_LOG") != nullptr;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { fprintf(stderr, "[sound] off: %s\n", SDL_GetError()); return false; }
    const SDL_AudioSpec spec = { SDL_AUDIO_F32, 2, kRate };
    m->out = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, Impl::feed, m.get());
    if (!m->out) { fprintf(stderr, "[sound] off: %s\n", SDL_GetError()); return false; }
    fprintf(stderr, "[sound] on: %s\n", SDL_GetCurrentAudioDriver());
    m->worker = std::thread([this] { m->work(); });
    SDL_ResumeAudioStreamDevice(m->out);
    return true;
}
void Audio::stop()
{
    if (!m->out) return;
    filmEnd();
    m->quit = true; m->wake.notify_all();
    if (m->worker.joinable()) m->worker.join();
    SDL_DestroyAudioStream(m->out);
    m->out = nullptr;
}
void Audio::volume(Volume which, int stop)
{
    const float v = std::max(0, std::min(kStops - 1, stop)) / (float)(kStops - 1);
    m->vol[which] = v * v;                  /* even steps for the ear */
}
void Audio::play(const std::string& script)
{
    if (!m->out || script.empty()) return;
    { std::lock_guard<std::mutex> lk(m->askMu); if (m->asks.size() < 200) m->asks.push_back({0, script, false, {}, false}); }
    m->wake.notify_one();
}
void Audio::play(const std::string& script, const Point& at)
{
    if (!m->out || script.empty()) return;
    { std::lock_guard<std::mutex> lk(m->askMu); if (m->asks.size() < 200) m->asks.push_back({0, script, true, at, false}); }
    m->wake.notify_one();
}
void Audio::music(const std::string& script, bool loop)
{
    if (!m->out) return;
    { std::lock_guard<std::mutex> lk(m->askMu); m->asks.push_back({1, script, false, {}, loop}); m->songs = !script.empty(); }
    m->wake.notify_one();
}
void Audio::musicLevel(float level) { m->songLevel = std::max(0.0f, std::min(1.0f, level)); }
bool Audio::musicOver() const { return !m->songs; }
void Audio::hold(const std::string& key, const std::string& script, float gain, const Point* at)
{
    if (!m->out || script.empty() || gain <= 0.001f) return;
    m->collecting[key] = { script, gain, at != nullptr, at ? *at : Point() };
}
void audioListenerRight(float x, float z) { g_rightX = x; g_rightZ = z; }

void Audio::frame(const Point& listener)
{
    if (!m->out) return;
    std::lock_guard<std::mutex> lk(m->askMu);
    m->listener = listener;
    m->wants.swap(m->collecting);
    m->collecting.clear();
}
bool Audio::filmBegin(int rate)
{
    if (!m->out) return false;
    filmEnd();
    /* An opening of its own: SDL lets nothing else be bound to the mixer's. */
    const SDL_AudioSpec from = { SDL_AUDIO_F32, 2, rate };
    m->film = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &from, nullptr, nullptr);
    if (!m->film) { fprintf(stderr, "[sound] film: %s\n", SDL_GetError()); return false; }
    SDL_ResumeAudioStreamDevice(m->film);
    m->filmRate = rate; m->hush = true;
    return true;
}
void Audio::filmSound(const float* pcm, int frames)
{
    if (!m->film) return;
    SDL_SetAudioStreamGain(m->film, m->vol[Master] * m->vol[Effects]);
    SDL_PutAudioStreamData(m->film, pcm, frames * 2 * (int)sizeof(float));
}
double Audio::filmWaiting() const
{
    return m->film ? SDL_GetAudioStreamQueued(m->film) / (2.0 * sizeof(float) * m->filmRate) : 0;
}
void Audio::filmEnd()
{
    if (m->film) SDL_DestroyAudioStream(m->film);
    m->film = nullptr; m->hush = false;
}

} // namespace cv4engine
