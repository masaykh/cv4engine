/* shot_capture.cpp - see shot_capture.h. bgfx's built-in callback writes TGA
 * and appends its own extension; this one writes the PNG it was asked for. */
#include "shot_capture.h"
#include <bimg/bimg.h>
#include <bx/file.h>
#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

namespace cv4engine {
namespace {

std::atomic<int> g_written{0}, g_failed{0};

struct Callback : public bgfx::CallbackI {
    void fatal(const char* file, uint16_t line, bgfx::Fatal::Enum code,
               const char* msg) override
    {
        fprintf(stderr, "[bgfx] FATAL %d at %s:%u: %s\n", (int)code, file, line, msg);
        fflush(stderr);
        if (code != bgfx::Fatal::DebugCheck) abort();
    }
    void traceVargs(const char*, uint16_t, const char*, va_list) override {}
    void profilerBegin(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerBeginLiteral(const char*, uint32_t, const char*, uint16_t) override {}
    void profilerEnd() override {}
    uint32_t cacheReadSize(uint64_t) override { return 0; }
    bool cacheRead(uint64_t, void*, uint32_t) override { return false; }
    void cacheWrite(uint64_t, const void*, uint32_t) override {}
    void captureBegin(uint32_t, uint32_t, uint32_t, bgfx::TextureFormat::Enum, bool) override {}
    void captureEnd() override {}
    void captureFrame(const void*, uint32_t) override {}

    void screenShot(const char* path, uint32_t w, uint32_t h, uint32_t pitch,
                    bgfx::TextureFormat::Enum fmt, const void* data, uint32_t,
                    bool yflip) override
    {
        const bool bgra = fmt == bgfx::TextureFormat::BGRA8;
        if (!bgra && fmt != bgfx::TextureFormat::RGBA8) {
            fprintf(stderr, "[shot] unsupported back buffer format %d\n", (int)fmt);
            ++g_failed; return;
        }
        /* The back buffer's alpha is whatever blending left behind; force it
         * opaque or image viewers show holes. */
        std::vector<uint8_t> px((size_t)w * h * 4);
        for (uint32_t y = 0; y < h; ++y) {
            uint8_t* d = &px[(size_t)y * w * 4];
            memcpy(d, (const uint8_t*)data + (size_t)y * pitch, (size_t)w * 4);
            for (uint32_t x = 0; x < w; ++x) {
                if (bgra) { uint8_t t = d[x*4]; d[x*4] = d[x*4+2]; d[x*4+2] = t; }
                d[x*4+3] = 255;
            }
        }
        bx::FileWriter wr;
        bx::Error err;
        bool ok = false;
        if (bx::open(&wr, bx::FilePath(path), false, &err)) {
            bimg::imageWritePng(&wr, w, h, w * 4, px.data(),
                                bimg::TextureFormat::RGBA8, yflip, &err);
            bx::close(&wr);
            ok = err.isOk();
        }
        fprintf(stderr, "[shot] %s %s (%ux%u)\n", ok ? "saved" : "FAILED", path, w, h);
        fflush(stderr);
        ++(ok ? g_written : g_failed);
    }
};

} // namespace

bgfx::CallbackI* shotCallback() { static Callback cb; return &cb; }
void shotRequest(const char* path) { bgfx::requestScreenShot(BGFX_INVALID_HANDLE, path); }
int  shotsWritten() { return g_written.load(); }
int  shotsFailed()  { return g_failed.load(); }

} // namespace cv4engine
