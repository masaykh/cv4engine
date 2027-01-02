/* cv4_engine — 64-bit cross-platform server side of the split-process
 * architecture. SDL3 (windowing+input) + bgfx (rendering) + Dear ImGui
 * (UI widgets via bgfx's example adapter). NO direct Win32 here.
 *
 * UI layout comes from `data/main_menu.xml` (parsed via pugixml). NO
 * hardcoded button strings or coordinates.
 *
 *
 * cv4_modhost starts this program and talks to it over a named pipe (cv4_ipc).
 */
#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#endif
#include <SDL3/SDL.h>
#include <bgfx/bgfx.h>
#include <bgfx/platform.h>
#include <bx/math.h>
#include <math.h>
#include <dear-imgui/imgui.h>
#include "imgui/imgui.h"   /* bgfx-examples adapter: imguiCreate/Begin/EndFrame */
#include "pugixml.hpp"
#include "cv4_ipc.h"
#include "nif_model.h"
#include "art_db.h"
#include "unit_actors.h"
#include "audio.h"
#include "movie.h"
#include "religion_scene.h"
#include "effects.h"
#include "asset_roots.h"
#include "live_hud.h"
#include "shot_capture.h"
#include "view_math.h"
#include "plot_renderer.h"
#include "map_layers.h"
#include "city_renderer.h"
#include "water_renderer.h"
#include <array>
#include <stdio.h>
#include <algorithm>
#include <filesystem>
#include <memory>
#include <map>
#include <set>
#include <stdlib.h>
#include <string>
#include <vector>
#include <thread>
#include <atomic>

/* DDS loader (shared between NifModel internally and WorldRenderer here).
 * Returns BGFX_INVALID_HANDLE on miss. */
#include <bx/allocator.h>
#include <bimg/decode.h>
bimg::ImageContainer* complete_mips(bimg::ImageContainer* ic, const void* file, size_t size);      /* texture_loader.cpp */
bgfx::TextureHandle unreadable_picture(const void* data, size_t size, const char* name, uint32_t* out_w, uint32_t* out_h);   /* texture_loader.cpp */
static bgfx::TextureHandle load_dds_file(const std::string& path)
{
    if (path.empty()) return BGFX_INVALID_HANDLE;
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return BGFX_INVALID_HANDLE;
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    std::vector<uint8_t> buf(sz);
    fread(buf.data(), 1, sz, fp);
    fclose(fp);
    static bx::DefaultAllocator alloc;
    bimg::ImageContainer* img = complete_mips(bimg::imageParse(&alloc, buf.data(), (uint32_t)sz), buf.data(), (size_t)sz);
    if (!img) return unreadable_picture(buf.data(), (size_t)sz, path.c_str(), nullptr, nullptr);
    const bgfx::Memory* mem = bgfx::makeRef(img->m_data, img->m_size,
        [](void*, void* user) { bimg::imageFree((bimg::ImageContainer*)user); }, img);
    return bgfx::createTexture2D(
        (uint16_t)img->m_width, (uint16_t)img->m_height,
        img->m_numMips > 1, (uint16_t)img->m_numLayers,
        bgfx::TextureFormat::Enum(img->m_format),
        BGFX_SAMPLER_NONE, mem);
}

/* Crop a single atlas piece out of `path`, return it as a standalone bgfx
 * texture. Atlas convention is 4 cols × `rows` rows; piece index 1..N
 * is (col=(idx-1)%4, row=(idx-1)/4). Used to extract piece-15 (the full
 * coverage tile) from PeakBlend/HillBlend so the peak/hill NIF can be
 * skinned with the same rocky-with-snow-top texture the terrain shader
 * samples for surrounding plots — that way the model reads as a bump in
 * the same surface, not a separate object on top. */
bimg::ImageContainer* picture_rgba8(bx::AllocatorI* alloc, const bimg::ImageContainer& from);      /* texture_loader.cpp */

static bgfx::TextureHandle extract_atlas_piece(const std::string& path,
                                               int rows, int pieceIdx)
{
    if (path.empty()) return BGFX_INVALID_HANDLE;
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return BGFX_INVALID_HANDLE;
    fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
    std::vector<uint8_t> buf(sz);
    fread(buf.data(), 1, sz, fp);
    fclose(fp);
    static bx::DefaultAllocator alloc;
    bimg::ImageContainer* parsed = bimg::imageParse(&alloc, buf.data(), (uint32_t)sz);
    if (!parsed) return BGFX_INVALID_HANDLE;
    bimg::ImageContainer* rgba = picture_rgba8(&alloc, *parsed);
    bimg::imageFree(parsed);
    if (!rgba) return BGFX_INVALID_HANDLE;
    const int cols   = 4;
    const int cellW  = rgba->m_width  / cols;
    const int cellH  = rgba->m_height / rows;
    const int c      = (pieceIdx - 1) % cols;
    const int r      = (pieceIdx - 1) / cols;
    /* Force alpha=255 across the cropped piece. Piece 15 already covers
     * mostly opaque pixels but corners taper off — we want a fully opaque
     * surface texture for the NIF, no alpha-test gaps. */
    std::vector<uint8_t> pixels((size_t)cellW * cellH * 4);
    const uint8_t* src = (const uint8_t*)rgba->m_data;
    for (int y = 0; y < cellH; ++y) {
        const uint8_t* s = src + ((r * cellH + y) * rgba->m_width + c * cellW) * 4;
        uint8_t* d = pixels.data() + (size_t)y * cellW * 4;
        for (int x = 0; x < cellW; ++x) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 0xff;
            s += 4; d += 4;
        }
    }
    bimg::imageFree(rgba);
    const bgfx::Memory* mem = bgfx::copy(pixels.data(), (uint32_t)pixels.size());
    return bgfx::createTexture2D((uint16_t)cellW, (uint16_t)cellH,
                                 /*hasMips=*/false, 1,
                                 bgfx::TextureFormat::RGBA8,
                                 BGFX_SAMPLER_NONE, mem);
}

/* Bilinear-resample an RGBA8 image (sw×sh → dw×dh). Used to coerce
 * size-mismatched terrain DDSes into the texture-array's uniform layer
 * dimensions — AoE's PeakBlend/HillBlend ship at 1024×1024 while
 * GrassBlend etc. are 512×1024; the atlas layout is still 4-col × 8-row,
 * just at a different per-piece resolution, so a plain rescale preserves
 * the mask shapes. */
static void resize_rgba8(const uint8_t* src, int sw, int sh,
                         uint8_t* dst, int dw, int dh)
{
    for (int y = 0; y < dh; ++y) {
        float sy = (y + 0.5f) * (float)sh / (float)dh - 0.5f;
        int y0 = (int)floorf(sy); int y1 = y0 + 1;
        float fy = sy - (float)y0;
        if (y0 < 0)   { y0 = 0;       fy = 0.0f; }
        if (y1 >= sh) { y1 = sh - 1;  fy = 1.0f; }
        for (int x = 0; x < dw; ++x) {
            float sx = (x + 0.5f) * (float)sw / (float)dw - 0.5f;
            int x0 = (int)floorf(sx); int x1 = x0 + 1;
            float fx = sx - (float)x0;
            if (x0 < 0)   { x0 = 0;       fx = 0.0f; }
            if (x1 >= sw) { x1 = sw - 1;  fx = 1.0f; }
            for (int c = 0; c < 4; ++c) {
                float v00 = (float)src[(y0*sw + x0)*4 + c];
                float v10 = (float)src[(y0*sw + x1)*4 + c];
                float v01 = (float)src[(y1*sw + x0)*4 + c];
                float v11 = (float)src[(y1*sw + x1)*4 + c];
                float v0  = v00*(1.f-fx) + v10*fx;
                float v1  = v01*(1.f-fx) + v11*fx;
                dst[(y*dw + x)*4 + c] = (uint8_t)(v0*(1.f-fy) + v1*fy + 0.5f);
            }
        }
    }
}

/* Peek (width, height) from a DDS file header without a full parse.
 * Header layout: 'DDS ' magic @0, dwSize @4, dwFlags @8, dwHeight @12, dwWidth @16.
 * Used to detect per-terrain atlas grid: 4 cols always; rows = (H * 4) / W,
 * which gives 8 for 512×1024 atlases and 4 for 1024×1024 (peak/hill). */
static bool peek_dds_dimensions(const std::string& path, uint32_t& outW, uint32_t& outH)
{
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return false;
    uint8_t hdr[20] = {0};
    size_t r = fread(hdr, 1, 20, fp);
    fclose(fp);
    if (r < 20) return false;
    if (hdr[0] != 'D' || hdr[1] != 'D' || hdr[2] != 'S' || hdr[3] != ' ') return false;
    outH = (uint32_t)hdr[12] | ((uint32_t)hdr[13] << 8) | ((uint32_t)hdr[14] << 16) | ((uint32_t)hdr[15] << 24);
    outW = (uint32_t)hdr[16] | ((uint32_t)hdr[17] << 8) | ((uint32_t)hdr[18] << 16) | ((uint32_t)hdr[19] << 24);
    return outW > 0 && outH > 0;
}

/* Build a 2D-array bgfx texture from a list of DDS paths.
 * All layers are converted to RGBA8 at (expectedW, expectedH). Layers with
 * different source dimensions are bilinear-resampled so the array is
 * homogeneous. Missing/parse-fail layers get a magenta placeholder. */
static bgfx::TextureHandle build_terrain_texture_array(const std::vector<std::string>& paths,
                                                       uint16_t expectedW, uint16_t expectedH,
                                                       const char* tag,
                                                       std::vector<float>* outPattern15Tints = nullptr,
                                                       std::vector<uint8_t>* outPixels = nullptr)
{
    if (paths.empty() || expectedW == 0 || expectedH == 0) return BGFX_INVALID_HANDLE;
    static bx::DefaultAllocator alloc;
    size_t layerBytes = (size_t)expectedW * expectedH * 4;
    std::vector<uint8_t> arrData(paths.size() * layerBytes, 0);

    auto fillMagenta = [&](size_t layer) {
        for (size_t p = 0; p < layerBytes; p += 4) {
            arrData[layer*layerBytes + p+0] = 0xff;
            arrData[layer*layerBytes + p+1] = 0x00;
            arrData[layer*layerBytes + p+2] = 0xff;
            arrData[layer*layerBytes + p+3] = 0xff;
        }
    };

    for (size_t i = 0; i < paths.size(); ++i) {
        if (paths[i].empty()) { fillMagenta(i); continue; }
        FILE* fp = fopen(paths[i].c_str(), "rb");
        if (!fp) {
            fprintf(stderr, "[engine] terrain[%s] layer %zu: open failed %s\n",
                    tag, i, paths[i].c_str());
            fillMagenta(i); continue;
        }
        fseek(fp, 0, SEEK_END); long sz = ftell(fp); fseek(fp, 0, SEEK_SET);
        std::vector<uint8_t> buf(sz);
        fread(buf.data(), 1, sz, fp);
        fclose(fp);
        bimg::ImageContainer* parsed = bimg::imageParse(&alloc, buf.data(), (uint32_t)sz);
        if (!parsed) {
            fprintf(stderr, "[engine] terrain[%s] layer %zu: parse failed %s\n",
                    tag, i, paths[i].c_str());
            fillMagenta(i); continue;
        }
        bimg::ImageContainer* rgba = picture_rgba8(&alloc, *parsed);
        bimg::imageFree(parsed);
        if (!rgba) {
            fprintf(stderr, "[engine] terrain[%s] layer %zu: convert failed (%s)\n",
                    tag, i, paths[i].c_str());
            fillMagenta(i); continue;
        }
        if (rgba->m_width == expectedW && rgba->m_height == expectedH) {
            memcpy(&arrData[i*layerBytes], rgba->m_data, layerBytes);
        } else {
            fprintf(stderr, "[engine] terrain[%s] layer %zu: resampling %ux%u -> %ux%u (%s)\n",
                    tag, i, rgba->m_width, rgba->m_height, expectedW, expectedH,
                    paths[i].c_str());
            resize_rgba8((const uint8_t*)rgba->m_data, rgba->m_width, rgba->m_height,
                         &arrData[i*layerBytes], expectedW, expectedH);
        }
        bimg::imageFree(rgba);
    }
    if (outPixels) *outPixels = arrData;
    /* Validate texture-array creation up-front. Some bgfx backends won't
     * accept odd layer counts via createTexture2D's layer-array path even
     * though caps report 2D array support; check explicitly. */
    const bgfx::Caps* caps = bgfx::getCaps();
    if (!(caps->supported & BGFX_CAPS_TEXTURE_2D_ARRAY)) {
        fprintf(stderr, "[engine] terrain[%s] FATAL: backend %s lacks TEXTURE_2D_ARRAY support\n",
                tag, bgfx::getRendererName(caps->rendererType));
        return BGFX_INVALID_HANDLE;
    }
    if ((uint32_t)paths.size() > caps->limits.maxTextureLayers) {
        fprintf(stderr, "[engine] terrain[%s] FATAL: %zu layers > caps.maxTextureLayers=%u\n",
                tag, paths.size(), caps->limits.maxTextureLayers);
        return BGFX_INVALID_HANDLE;
    }
    if (!bgfx::isTextureValid(0, false, (uint16_t)paths.size(),
                              bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE)) {
        fprintf(stderr, "[engine] terrain[%s] FATAL: isTextureValid rejected layers=%zu fmt=RGBA8\n",
                tag, paths.size());
        return BGFX_INVALID_HANDLE;
    }
    /* Optional: per-layer "tint" = average RGB of the pattern-15 piece (the
     * full-coverage 'all 4 corners are this terrain' piece). The shader uses
     * it as the base color so same-biome interiors look continuous — without
     * it, every intersection samples the same 128×128 piece and shows the
     * piece's hand-painted variation as visible tile-repetition. We only
     * compute this for the mask atlas; for detail the caller should pass
     * outPattern15Tints == nullptr. */
    if (outPattern15Tints) {
        outPattern15Tints->assign(paths.size() * 4, 0.0f);
        int pieceW = expectedW / 4;          /* 4 columns */
        int pieceH = expectedH / 8;          /* 8 rows    */
        int x0 = 2 * pieceW;                 /* piece 15 col index (15-1)%4 = 2 */
        int y0 = 3 * pieceH;                 /* piece 15 row index (15-1)/4 = 3 */
        int xs = x0 + pieceW / 4;
        int xe = x0 + 3 * pieceW / 4;
        int ys = y0 + pieceH / 4;
        int ye = y0 + 3 * pieceH / 4;
        for (size_t i = 0; i < paths.size(); ++i) {
            const uint8_t* layer = &arrData[i * layerBytes];
            double sR=0, sG=0, sB=0; int count=0;
            for (int y = ys; y < ye; ++y) {
                for (int x = xs; x < xe; ++x) {
                    int off = (y * expectedW + x) * 4;
                    if (layer[off+3] < 200) continue;     /* opaque pixels only */
                    sR += layer[off+0];
                    sG += layer[off+1];
                    sB += layer[off+2];
                    ++count;
                }
            }
            float r = 0.5f, g = 0.5f, b = 0.5f;
            if (count > 0) {
                r = (float)(sR / count) / 255.0f;
                g = (float)(sG / count) / 255.0f;
                b = (float)(sB / count) / 255.0f;
            }
            (*outPattern15Tints)[i*4 + 0] = r;
            (*outPattern15Tints)[i*4 + 1] = g;
            (*outPattern15Tints)[i*4 + 2] = b;
            (*outPattern15Tints)[i*4 + 3] = 1.0f;
            fprintf(stderr, "[engine] terrain[%s] tint[%zu]: (%.3f, %.3f, %.3f)\n",
                    tag, i, r, g, b);
        }
    }
    const bgfx::Memory* mem = bgfx::copy(arrData.data(), (uint32_t)arrData.size());
    bgfx::TextureHandle h = bgfx::createTexture2D(expectedW, expectedH, /*hasMips=*/false,
                                                  (uint16_t)paths.size(),
                                                  bgfx::TextureFormat::RGBA8,
                                                  BGFX_TEXTURE_NONE, mem);
    fprintf(stderr, "[engine] terrain[%s] array: %zu layers, %ux%u RGBA8 -> handle=%u %s\n",
            tag, paths.size(), expectedW, expectedH, h.idx,
            bgfx::isValid(h) ? "OK" : "INVALID");
    return h;
}

/* NIF shaders — same files compiled for nif_validate, embedded here. */
#define BGFX_PLATFORM_SUPPORTS_WGSL  0
#define BGFX_PLATFORM_SUPPORTS_ESSL  0
#define BGFX_PLATFORM_SUPPORTS_METAL 0
#define BGFX_PLATFORM_SUPPORTS_DXIL  0
#define BGFX_PLATFORM_SUPPORTS_PSSL  0
#define BGFX_PLATFORM_SUPPORTS_NVN   0
#include <bgfx/embedded_shader.h>
#include "shaders/build/vs_nif.bin.h"
#include "shaders/build/fs_nif.bin.h"
static const bgfx::EmbeddedShader s_nifShaders[] = {
    BGFX_EMBEDDED_SHADER(vs_nif),
    BGFX_EMBEDDED_SHADER(fs_nif),
    BGFX_EMBEDDED_SHADER_END()
};
#include "shaders/build/vs_world.bin.h"
#include "shaders/build/fs_world.bin.h"
static const bgfx::EmbeddedShader s_worldShaders[] = {
    BGFX_EMBEDDED_SHADER(vs_world),
    BGFX_EMBEDDED_SHADER(fs_world),
    BGFX_EMBEDDED_SHADER_END()
};

/* ── Native-handle helpers (SDL3 → bgfx::PlatformData) ───────────────── */

static bool on_wayland()
{
    const char* d = SDL_GetCurrentVideoDriver();
    return d && strcmp(d, "wayland") == 0;
}

static void* native_window(SDL_Window* w)
{
    SDL_PropertiesID p = SDL_GetWindowProperties(w);
#if defined(SDL_PLATFORM_WIN32)
    return SDL_GetPointerProperty(p, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#elif defined(SDL_PLATFORM_LINUX)
    /* Wayland hands out a surface; X11 a window number, which travels in the pointer. */
    if (on_wayland()) return SDL_GetPointerProperty(p, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    return (void*)(uintptr_t)SDL_GetNumberProperty(p, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
#else
    (void)p; return nullptr;
#endif
}

static void* native_display(SDL_Window* w)
{
    SDL_PropertiesID p = SDL_GetWindowProperties(w);
#if defined(SDL_PLATFORM_LINUX)
    return SDL_GetPointerProperty(p, on_wayland() ? SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER : SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
#else
    (void)p; return nullptr;
#endif
}

/* External texture loader (texture_loader.cpp). */
namespace cv4engine { void interfacePicturesAhead(); }     /* hud_renderer.cpp */
extern bgfx::TextureHandle load_texture_from_file(const char* path,
                                                  uint32_t* out_w, uint32_t* out_h);

/* ── Entry ───────────────────────────────────────────────────────────── */

/* IPC server thread — listens on per-pid named pipe, accepts ONE client
 * (cv4_modhost), serves until it disconnects or we shut down. */
static std::atomic<bool> g_ipc_running{true};
static std::atomic<int>  g_ipc_calls{0};
static std::string       g_ipc_status = "(no client yet)";

/* ── Engine→ModHost control plane ──
 * The imgui click handler fills g_actions when the user clicks a
 * button. cv4_dispatch_control hands out one per ModHost poll.
 * Mutex needed because main thread writes, IPC thread reads. */
#include <deque>
#include <mutex>
#include <vector>
#include "world_renderer.h"
#include "fog_of_war.h"
#include "setup_data.h"
#include "menu.h"
#include "settings.h"
#include "theme.h"
#include "platform.h"
#include "layer_overlay.h"
static std::mutex   g_action_mu;
static std::deque<std::string> g_actions;        /* for ModHost, oldest first */
static std::atomic<uint64_t> g_host_gone{0};     /* when the host left, 0 while it is there */
static std::string  g_engine_status_from_host;   /* ModHost notifies us */
static int          g_host_phase = -1;            /* last CV4_HOST_PHASE_* from modhost */

/* ── EngineState — populated by ModHost via NOTIFY_STATUS / NOTIFY_GAME_STARTED.
 * Read by the main-thread render path (G2.x). Mutex required because IPC thread
 * writes and render thread reads. LOADING shows a progress overlay over the menu
 * backdrop; ERROR shows the failure reason with a Back-to-menu affordance. */
enum EngineState { ENGINE_STATE_MENU, ENGINE_STATE_LOADING,
                   ENGINE_STATE_IN_GAME, ENGINE_STATE_ERROR };
static std::mutex                  g_state_mu;
static EngineState                 g_engine_state = ENGINE_STATE_MENU;
static uint16_t                    g_map_width = 0, g_map_height = 0;
static uint8_t                     g_map_wrapX = 0, g_map_wrapY = 0;
static std::vector<cv4_plot_snap>  g_plots;
static std::atomic<bool>           g_new_game{false};   /* the camera goes to the player's units */
static std::string                 g_sounds;            /* SOUND lines not yet acted on */
static std::string                 g_unit_events;       /* UNIT_EVENTS not yet played */
static uint32_t                    g_units_seq = 0;     /* counts unit snapshots */
static std::vector<cv4_unit_snap>  g_units;             /* per-unit (x,y,type,owner) */
static uint64_t                    g_snapshot_seq = 0;  /* bump every snapshot for render-dirty */
/* Bumped ONLY by SNAPSHOT_MAP. The terrain mesh depends on plot data alone,
 * so rebuilds key off this — unit snapshots (~1/s) used to trigger a full
 * mesh rebuild + buffer re-upload every second for nothing. */
static uint64_t                    g_map_seq = 0;
/* Per-slot player colours (SNAPSHOT_PLAYERS), indexed by PlayerTypes so a
 * cv4_unit_snap.owner indexes straight in. Substituted for Civ4's
 * TeamColor.bmp placeholder on unit bodies - without it every unit renders
 * as the raw 2x2 RGB(230,0,0) swatch the art ships. */
static std::vector<cv4_player_color> g_player_colors;
/* Counts the colour snapshots: what was made from an older one (flag paint) is made anew. */
static std::atomic<unsigned> g_player_colors_seq{0};
/* LogDetail = 1 in the settings: a line for every snapshot that arrives. Read by the other thread. */
static std::atomic<bool> g_log_detail{false};
/* Render thread only. */
static cv4engine::FogOfWar g_fog;
/* Art tags and type names that g_units refers to by index. */
static std::vector<std::string> g_unit_strings;
/* SNAPSHOT_CITIES, as received and as parsed. */
static std::string g_city_text;
static std::shared_ptr<const std::vector<cv4engine::CityInfo>> g_cities;
/* SNAPSHOT_PLOTS, likewise. */
static std::string g_plot_text;
static std::shared_ptr<const cv4engine::PlotList> g_plot_list;

namespace cv4engine { void audioListenerRight(float x, float z); }   /* audio.cpp: which way is right for the listener */

static void engine_post_action(const char* action)
{
    std::lock_guard<std::mutex> lk(g_action_mu);
    if (!action || !action[0]) return;
    if (g_actions.size() >= 64) g_actions.pop_front();   /* ModHost is busy or gone */
    static const bool told = (getenv("CV4_ENGINE_INPUT") != nullptr || getenv("CV4_ENGINE_CONTROL") != nullptr);       /* tests read the order of things from the log */
    if (told && strncmp(action, "ui\tmouse", 8) != 0) { std::string a = action; for (char& ch : a) if (ch == '\t') ch = ' '; fprintf(stderr, "[act] %s\n", a.c_str()); }
    /* Shift, Ctrl and Alt change what many clicks mean (queue it, repeat it). */
    static int sent = 0;
    const SDL_Keymod m = SDL_GetModState();
    const int held = (m & SDL_KMOD_SHIFT ? 1 : 0) | (m & SDL_KMOD_CTRL ? 2 : 0) | (m & SDL_KMOD_ALT ? 4 : 0);
    if (held != sent) { sent = held; g_actions.push_back("ui\tkeys\t" + std::to_string(held)); }
    g_actions.push_back(action);
}

/* The game's number for a key (FInputDevice.h of the SDK), 0 for keys it has none for. */
static int gameKey(SDL_Keycode k)
{
    if (k >= SDLK_0 && k <= SDLK_9)   return 2 + (int)(k - SDLK_0);
    if (k >= SDLK_A && k <= SDLK_Z)   return 13 + (int)(k - SDLK_A);
    if (k >= SDLK_F1 && k <= SDLK_F12) return 59 + (int)(k - SDLK_F1);
    if (k >= SDLK_KP_1 && k <= SDLK_KP_9) return 74 + (int)(k - SDLK_KP_1);
    switch (k) {
        case SDLK_MINUS: return 12;        case SDLK_EQUALS: return 39;       case SDLK_BACKSPACE: return 40;
        case SDLK_TAB: return 41;          case SDLK_LEFTBRACKET: return 42;  case SDLK_RIGHTBRACKET: return 43;
        case SDLK_RETURN: return 44;       case SDLK_SEMICOLON: return 46;    case SDLK_APOSTROPHE: return 47;
        case SDLK_GRAVE: return 48;        case SDLK_BACKSLASH: return 50;    case SDLK_COMMA: return 51;
        case SDLK_PERIOD: return 52;       case SDLK_SLASH: return 53;        case SDLK_KP_MULTIPLY: return 55;
        case SDLK_SPACE: return 57;    case SDLK_KP_0: return 73;         case SDLK_KP_MINUS: return 83;
        case SDLK_KP_PLUS: return 84;      case SDLK_KP_PERIOD: return 85;    case SDLK_KP_ENTER: return 90;
        case SDLK_KP_DIVIDE: return 95;    case SDLK_PAUSE: return 98;        case SDLK_HOME: return 99;
        case SDLK_PAGEUP: return 101;      case SDLK_END: return 104;         case SDLK_PAGEDOWN: return 106;
        case SDLK_INSERT: return 107;      case SDLK_DELETE: return 108;
        case SDLK_UP: return 100;          case SDLK_LEFT: return 102;        case SDLK_RIGHT: return 103;
        case SDLK_DOWN: return 105;
        default: return 0;
    }
}

/* Enter or Esc while a pop-up window is open. False if there is none. */
static bool popup_key(bool escape)
{
    std::string act;
    if (!cv4engine::liveHudPopupKey(escape, act)) return false;
    if (!act.empty()) for (const std::string& e : cv4engine::liveHudPopupEdits()) engine_post_action(e.c_str());
    engine_post_action(act.c_str());
    return true;
}

/* ── Minimap ── draw the real map (plot snapshot + units) into the HUD's
 * minimap panel. Called by hud_renderer for the MINIMAP widget. Holds
 * g_state_mu because the IPC thread writes g_plots/g_units. Civ4 y=0 is the
 * south edge, so rows are flipped to put north at the top. */
/* Render thread only: what the small map needs from things that live in main(),
 * which fills it in every frame (beside the city bars). */
static struct MiniLook {
    bool  ready = false;
    float ground[256][3] = {};        /* average colour of each kind of terrain's own picture */
    bool  known[256] = {};
    float peak[3] = {}, hill[3] = {};
    bool  hasPeak = false, hasHill = false;
    std::vector<uint8_t> sheet;       /* per feature: lies over its plot as a sheet (ice) */
    bool  hasView = false;
    float view[4][2] = {};            /* the ground in the window's corners, in plots from the south-west */
} g_mini;

namespace cv4engine {
void drawMinimap(ImDrawList* dl, float x0, float y0, float x1, float y1)
{
    std::lock_guard<std::mutex> lk(g_state_mu);
    int W = g_map_width, H = g_map_height;
    if (W <= 0 || H <= 0 || (int)g_plots.size() < W * H) return;
    float cw = (x1 - x0) / (float)W;
    float ch = (y1 - y0) / (float)H;
    /* The ground as the big map paints it. Water lets its floor show a little
     * through its own colour: 70 % of (16, 48, 64) gives the three shades of sea
     * in a picture of the original's small map (issue 22). Ice afloat is as light
     * as the lightest ground there is a picture for (snow). */
    static const float sea[3] = { 16 / 255.0f, 48 / 255.0f, 64 / 255.0f };
    float light[3] = {};
    bool hasLight = false;
    if (g_mini.ready) for (int t = 0; t < 256; ++t) {
        if (!g_mini.known[t]) continue;
        const float* c = g_mini.ground[t];
        if (!hasLight || c[0] + c[1] + c[2] > light[0] + light[1] + light[2]) { memcpy(light, c, sizeof light); hasLight = true; }
    }
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const cv4_plot_snap& p = g_plots[(size_t)y * W + x];
            int r, g, b;
            if (p.plotType == 3)      { r = 38;  g = 66;  b = 120; }  // ocean
            else if (p.plotType == 0) { r = 95;  g = 88;  b = 80;  }  // peak
            else if (p.plotType == 1) { r = 125; g = 112; b = 72;  }  // hills
            else                      { r = 70;  g = 115; b = 60;  }  // land
            if (g_mini.ready && g_mini.known[p.terrain]) {
                float c[3]; memcpy(c, g_mini.ground[p.terrain], sizeof c);
                auto mix = [&](const float* to, float share) { for (int k = 0; k < 3; ++k) c[k] += (to[k] - c[k]) * share; };
                if (p.plotType == 0 && g_mini.hasPeak) mix(g_mini.peak, 1.0f);
                else if (p.plotType == 1 && g_mini.hasHill) mix(g_mini.hill, 0.5f);
                else if (p.plotType == 3) mix(sea, 0.7f);
                if (p.feature != 255 && p.feature < g_mini.sheet.size() && g_mini.sheet[p.feature] && hasLight) mix(light, 1.0f);
                r = (int)(std::min(1.0f, c[0]) * 255.0f); g = (int)(std::min(1.0f, c[1]) * 255.0f); b = (int)(std::min(1.0f, c[2]) * 255.0f);
            }
            if (!g_fog.showsPlot(p)) r = g = b = 0;
            else if (!g_fog.showsUnits(p)) { r = r * 65 / 100; g = g * 65 / 100; b = b * 65 / 100; }
            uint32_t col = IM_COL32(r, g, b, 255);
            float px = x0 + x * cw;
            float py = y0 + (H - 1 - y) * ch;        // flip: north at top
            dl->AddRectFilled(ImVec2(px, py), ImVec2(px + cw + 1.0f, py + ch + 1.0f), col);
        }
    }
    /* Over the land, what the DLL's CvPlot::plotMinimapColor() gives a plot, at
     * its STANDARD_MINIMAP_ALPHA (0.6): a city white, else the colour of the
     * unit's owner, else that of the land's owner unless it is a barbarian. */
    std::vector<uint32_t> over((size_t)W * H, 0);
    auto colourOf = [&](int owner) -> uint32_t {
        if (owner < 0 || (size_t)owner >= g_player_colors.size() || !g_player_colors[(size_t)owner].valid) return 0;
        const cv4_player_color& c = g_player_colors[(size_t)owner];
        return IM_COL32(c.primaryR, c.primaryG, c.primaryB, 153);
    };
    for (size_t i = 0; i < over.size(); ++i)
        if (g_fog.showsPlot(g_plots[i]) && !cityBarbarian(g_plots[i].ownerPlayer)) over[i] = colourOf(g_plots[i].ownerPlayer);
    for (const cv4_unit_snap& u : g_units) {
        if (u.x < 0 || u.y < 0 || u.x >= W || u.y >= H) continue;
        const size_t i = (size_t)u.y * W + u.x;
        if (!g_fog.showsUnits(g_plots[i])) continue;
        if (const uint32_t c = colourOf(u.owner)) over[i] = c;
    }
    if (g_cities) for (const cv4engine::CityInfo& c : *g_cities) {
        if (c.x < 0 || c.y < 0 || c.x >= W || c.y >= H) continue;
        if (g_fog.showsPlot(g_plots[(size_t)c.y * W + c.x])) over[(size_t)c.y * W + c.x] = IM_COL32(255, 255, 255, 255);
    }
    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
        const uint32_t c = over[(size_t)y * W + x];
        if (!c) continue;
        /* On whole pixels: see-through squares must not overlap. */
        dl->AddRectFilled(ImVec2(floorf(x0 + x * cw), floorf(y0 + (H - 1 - y) * ch)),
                          ImVec2(floorf(x0 + (x + 1) * cw), floorf(y0 + (H - y) * ch)), c);
    }
    /* The white frame round what the window shows; on a map that goes round, its
     * other end too. */
    if (g_mini.hasView) {
        dl->PushClipRect(ImVec2(x0, y0), ImVec2(x1, y1), true);
        for (int sx = g_map_wrapX ? -1 : 0; sx <= (g_map_wrapX ? 1 : 0); ++sx)
            for (int sy = g_map_wrapY ? -1 : 0; sy <= (g_map_wrapY ? 1 : 0); ++sy) {
                ImVec2 q[4];
                for (int k = 0; k < 4; ++k)
                    q[k] = ImVec2(floorf(x0 + (g_mini.view[k][0] + sx * W) * cw) + 0.5f,
                                  floorf(y0 + (H - g_mini.view[k][1] - sy * H) * ch) + 0.5f);
                dl->AddPolyline(q, 4, IM_COL32(255, 255, 255, 255), ImDrawFlags_Closed, 1.0f);
            }
        dl->PopClipRect();
    }
}
} // namespace cv4engine

extern "C" int cv4_dispatch_control(uint16_t method_id,
                                    const void* req, uint32_t req_len,
                                    void* resp, uint32_t resp_cap)
{
    switch (method_id) {
    case CV4_CTRL_METHOD_POLL_MENU_ACTION: {
        std::lock_guard<std::mutex> lk(g_action_mu);
        std::string s;
        if (!g_actions.empty()) { s = std::move(g_actions.front()); g_actions.pop_front(); }
        size_t n = s.size();
        if (n + 1 > resp_cap) n = resp_cap - 1;
        if (n) memcpy(resp, s.data(), n);
        ((char*)resp)[n] = 0;
        int rc = (int)(n + 1);
        if (!s.empty()) fprintf(stderr, "[ctrl] poll -> '%s'\n", s.c_str());
        return rc;
    }
    case CV4_CTRL_METHOD_NOTIFY_STATUS: {
        /* Wire: [int32 phase][UTF-8 message]. Drives the engine state machine so
         * we can show Loading / Generating / Error instead of rendering blind. */
        int phase = CV4_HOST_PHASE_BOOTING;
        const char* msg = (const char*)req;
        uint32_t mlen = req_len;
        if (req_len >= 4) {
            const unsigned char* b = (const unsigned char*)req;
            int p = (int)(b[0] | (b[1] << 8) | (b[2] << 16) | (b[3] << 24));
            if (p >= CV4_HOST_PHASE_BOOTING && p <= CV4_HOST_PHASE_ERROR) {
                phase = p; msg = (const char*)req + 4; mlen = req_len - 4;
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_action_mu);
            g_engine_status_from_host.assign(msg, mlen);
            if (!g_engine_status_from_host.empty() && g_engine_status_from_host.back() == 0)
                g_engine_status_from_host.pop_back();
            g_host_phase = phase;
            if (phase == CV4_HOST_PHASE_BOOTING) g_actions.clear();     /* meant for the last game */
        }
        {
            std::lock_guard<std::mutex> lk(g_state_mu);
            switch (phase) {
            case CV4_HOST_PHASE_PREMENU:
                g_engine_state = ENGINE_STATE_MENU;
                break;
            case CV4_HOST_PHASE_BOOTING:
                /* A new host, perhaps after another game in this window. */
                g_units.clear(); g_unit_strings.clear(); g_unit_events.clear(); ++g_units_seq;
                g_city_text.clear(); g_cities.reset();
                g_plot_text.clear(); g_plot_list.reset();
                g_new_game = true;
                cv4engine::liveHudReset();
                g_engine_state = ENGINE_STATE_LOADING;
                break;
            case CV4_HOST_PHASE_STARTING:
            case CV4_HOST_PHASE_GENMAP:  g_engine_state = ENGINE_STATE_LOADING; break;
            case CV4_HOST_PHASE_IN_GAME: g_engine_state = ENGINE_STATE_IN_GAME; break;
            case CV4_HOST_PHASE_ENDING:  g_engine_state = ENGINE_STATE_MENU;    break;
            case CV4_HOST_PHASE_ERROR:   g_engine_state = ENGINE_STATE_ERROR;   break;
            }
        }
        fprintf(stderr, "[ctrl] NOTIFY_STATUS phase=%d '%s'\n", phase,
                g_engine_status_from_host.c_str());
        return 0;
    }
    case CV4_CTRL_METHOD_SNAPSHOT_PLAYERS: {
        if (req_len < sizeof(cv4_player_colors_header)) return -1;
        const cv4_player_colors_header* ph =
            (const cv4_player_colors_header*)req;
        uint32_t need = (uint32_t)sizeof(*ph) +
                        ph->numSlots * (uint32_t)sizeof(cv4_player_color);
        if (req_len != need) {
            fprintf(stderr, "[ctrl] SNAPSHOT_PLAYERS: size mismatch "
                            "slots=%u expected=%u got=%u\n",
                    ph->numSlots, need, req_len);
            return -1;
        }
        const cv4_player_color* pc =
            (const cv4_player_color*)((const uint8_t*)req + sizeof(*ph));
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_player_colors.assign(pc, pc + ph->numSlots);
        ++g_player_colors_seq;
        unsigned valid = 0;
        for (const cv4_player_color& e : g_player_colors) if (e.valid) ++valid;
        fprintf(stderr, "[ctrl] SNAPSHOT_PLAYERS: %u slots, %u valid\n",
                ph->numSlots, valid);
        return 0;
    }

    case CV4_CTRL_METHOD_SETUP_DATA:
        /* Every choice the setup screen can offer, enumerated by ModHost
         * from the mod's own loaded XML. Arrives once, when ModHost reaches
         * PREMENU, so the screen is ready before the player can click. */
        cv4engine::setupIngestData(req, req_len);
        return 0;

    case CV4_CTRL_METHOD_MAPSCRIPT_INFO:
        /* The selected map script's description and its user-defined
         * options, which exist only inside the script's Python. */
        cv4engine::setupIngestMapScript(req, req_len);
        return 0;

    case CV4_CTRL_METHOD_SNAPSHOT_MAP: {
        if (req_len < sizeof(cv4_map_snapshot_header)) {
            fprintf(stderr, "[ctrl] SNAPSHOT_MAP: payload too small (%u)\n", req_len);
            return -1;
        }
        const cv4_map_snapshot_header* hdr =
            (const cv4_map_snapshot_header*)req;
        uint32_t expectedSize = (uint32_t)sizeof(*hdr) +
                                hdr->numPlots * (uint32_t)sizeof(cv4_plot_snap);
        if (req_len != expectedSize) {
            fprintf(stderr, "[ctrl] SNAPSHOT_MAP: size mismatch hdr=%ux%u plots=%u "
                            "expected=%u got=%u\n",
                    hdr->gridWidth, hdr->gridHeight, hdr->numPlots,
                    expectedSize, req_len);
            return -1;
        }
        const cv4_plot_snap* snaps =
            (const cv4_plot_snap*)((const uint8_t*)req + sizeof(*hdr));
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_map_width  = hdr->gridWidth;
        g_map_height = hdr->gridHeight;
        g_map_wrapX  = hdr->wrapX;
        g_map_wrapY  = hdr->wrapY;
        g_plots.assign(snaps, snaps + hdr->numPlots);
        g_snapshot_seq++;
        g_map_seq++;
        /* Sanity-summarize the first few plots so we can prove the wire format works. */
        if (g_log_detail.load()) fprintf(stderr,
                "[ctrl] SNAPSHOT_MAP: %ux%u (%u plots), wrap=%u/%u, seq=%llu; "
                "plot[0] terrain=%u plotType=%u feature=%u owner=%d\n",
                g_map_width, g_map_height, (unsigned)g_plots.size(),
                g_map_wrapX, g_map_wrapY,
                (unsigned long long)g_snapshot_seq,
                g_plots[0].terrain, g_plots[0].plotType,
                g_plots[0].feature, g_plots[0].ownerPlayer);
        return 0;
    }
    case CV4_CTRL_METHOD_SNAPSHOT_UNITS: {
        if (req_len < sizeof(cv4_unit_snapshot_header)) {
            fprintf(stderr, "[ctrl] SNAPSHOT_UNITS: payload too small (%u)\n", req_len);
            return -1;
        }
        const cv4_unit_snapshot_header* uh =
            (const cv4_unit_snapshot_header*)req;
        const uint64_t unitBytes = (uint64_t)uh->numUnits * sizeof(cv4_unit_snap);
        const uint64_t want = sizeof(*uh) + unitBytes + uh->stringBytes;
        const uint32_t expected = (uint32_t)want;
        if (req_len != want) {
            fprintf(stderr, "[ctrl] SNAPSHOT_UNITS: size mismatch units=%u expected=%u got=%u\n",
                    uh->numUnits, expected, req_len);
            return -1;
        }
        const cv4_unit_snap* us =
            (const cv4_unit_snap*)((const uint8_t*)req + sizeof(*uh));
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_units.assign(us, us + uh->numUnits);
        ++g_units_seq;
        g_unit_strings.clear();
        const char* sp = (const char*)req + sizeof(*uh) + unitBytes;
        const char* se = sp + uh->stringBytes;
        while (sp < se) {
            const size_t n = strnlen(sp, (size_t)(se - sp));
            g_unit_strings.emplace_back(sp, n);
            sp += n + 1;
        }
        g_snapshot_seq++;
        if (g_log_detail.load()) fprintf(stderr, "[ctrl] SNAPSHOT_UNITS: %u units, seq=%llu%s\n",
                uh->numUnits, (unsigned long long)g_snapshot_seq,
                uh->numUnits ? "" : " (none)");
        if (uh->numUnits && g_log_detail.load())
            fprintf(stderr, "[ctrl]   unit[0] (%d,%d) type=%d owner=%d\n",
                    g_units[0].x, g_units[0].y, g_units[0].unitType, g_units[0].owner);
        return 0;
    }
    case CV4_CTRL_METHOD_SNAPSHOT_CITIES: {
        auto list = std::make_shared<std::vector<cv4engine::CityInfo>>(
            cv4engine::parseCities((const char*)req, req_len));
        std::lock_guard<std::mutex> lk(g_state_mu);
        if (!g_cities || g_cities->size() != list->size())
            fprintf(stderr, "[ctrl] SNAPSHOT_CITIES: %zu cities\n", list->size());
        g_city_text.assign((const char*)req, req_len);
        g_cities = list;
        return 0;
    }
    case CV4_CTRL_METHOD_SNAPSHOT_PLOTS: {
        {
            std::lock_guard<std::mutex> lk(g_state_mu);
            if (g_plot_text.size() == req_len && !memcmp(g_plot_text.data(), req, req_len)) return 0;
        }
        auto list = std::make_shared<cv4engine::PlotList>(cv4engine::parsePlots((const char*)req, req_len));
        std::lock_guard<std::mutex> lk(g_state_mu);
        if (!g_plot_list)
            fprintf(stderr, "[ctrl] SNAPSHOT_PLOTS: %zu plots\n", list->plots.size());
        g_plot_text.assign((const char*)req, req_len);
        g_plot_list = list;
        return 0;
    }
    case CV4_CTRL_METHOD_UNIT_EVENTS: {
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_unit_events.append((const char*)req, req_len);
        return 0;
    }
    case CV4_CTRL_METHOD_SOUND: {
        std::lock_guard<std::mutex> lk(g_state_mu);
        g_sounds.append((const char*)req, req_len);
        return 0;
    }
    case CV4_CTRL_METHOD_SNAPSHOT_HUD:
        cv4engine::liveHudIngest((const char*)req, req_len);
        return 0;
    case CV4_CTRL_METHOD_NOTIFY_GAME_STARTED:
        /* The map is here, the mod's interface is not: its scripts take some seconds
         * more. The loading screen stays until the host says "in game" (NOTIFY_STATUS),
         * so the map does not stand there bare before the opening film and the first
         * screens come. */
        fprintf(stderr, "[ctrl] NOTIFY_GAME_STARTED: map received, waiting for the interface\n");
        return 0;
    case CV4_CTRL_METHOD_GAME_EVENT: {
        /* DLL→Python iface call forwarded by modhost's Cv4PythonFacade.
         * Wire: UTF-8 "<module>\t<function>\t<decoded args>[\t(xN)]".
         * No per-event handlers exist yet: log every event and skip it —
         * the point is visibility (which events fire, with what payloads)
         * so handlers can be added per event type later. */
        std::string ev((const char*)req, req_len);
        for (char& ch : ev) if (ch == '\t') ch = ' ';   /* readable log line */
        static uint32_t s_evSeq = 0;
        fprintf(stderr, "[event] #%u %s -> skipped (no handler)\n",
                ++s_evSeq, ev.c_str());
        return 0;
    }
    default:
        return -1;
    }
}

/* Everything between the two programs goes over the control channel. */
static int on_message(uint16_t iface_id, uint16_t method_id, const void* req, uint32_t req_len,
                      void* resp, uint32_t resp_cap, void* /*user*/)
{
    return iface_id == CV4_IFACE_CONTROL ? cv4_dispatch_control(method_id, req, req_len, resp, resp_cap) : -1;
}

/* Where the host finds us. Given by the host (--ipc tcp:127.0.0.1:PORT) when the two
 * talk over a socket: under Wine, with a Linux engine, or with CV4_IPC=tcp in the
 * host's environment. Without it: the pipe named after this process, as ever. */
static std::string g_ipc_endpoint;

static void ipc_thread_main()
{
    char endpoint[64];
    cv4_ipc_default_endpoint(endpoint, sizeof endpoint, (uint32_t)cv4engine::processId());
    if (!g_ipc_endpoint.empty()) snprintf(endpoint, sizeof endpoint, "%s", g_ipc_endpoint.c_str());
    fprintf(stderr, "[ipc] listening on %s\n", endpoint);

    cv4_ipc_set_handler(on_message, nullptr);

    while (g_ipc_running.load()) {
        cv4_ipc_conn* c = cv4_ipc_listen_accept(endpoint);
        if (!c) {
            fprintf(stderr, "[ipc] accept failed; ipc thread exiting\n");
            break;
        }
        fprintf(stderr, "[ipc] client connected\n");
        g_host_gone.store(0);
        /* g_ipc_status is a std::string read by the render thread — writes
         * must hold g_action_mu (unsynchronized string assign vs. c_str()
         * read is a data race). */
        { std::lock_guard<std::mutex> lk(g_action_mu); g_ipc_status = "client connected"; }
        int n = 0;
        while (cv4_ipc_serve_one(c) == 0 && g_ipc_running.load()) {
            ++n;
            g_ipc_calls.store(n);
        }
        fprintf(stderr, "[ipc] client disconnected after %d calls\n", n);
        { std::lock_guard<std::mutex> lk(g_action_mu); g_ipc_status = "client disconnected"; }
        cv4_ipc_close(c);
        g_host_gone.store(SDL_GetTicks());
    }
}

/* Start the host anew with the mod the player began with; it opens its own window. */
static bool startHost(const std::string& host, const std::string& home, const std::string& options)
{
    if (host.empty() || home.empty()) return false;
    std::error_code ec;
    std::string dll = home + "/Assets/CvGameCoreDLL.dll";
    if (!std::filesystem::exists(dll, ec)) dll = cv4engine::assetFolders().bts + "/Assets/CvGameCoreDLL.dll";
    /* The host is a Windows program: on Linux Wine runs it, and it gets its paths in Windows form. */
    const std::string wine = cv4engine::windowsRunner(), dllH = cv4engine::hostPath(dll), homeH = cv4engine::hostPath(home), optionsH = cv4engine::hostPath(options);
    const char* all[] = { wine.c_str(), host.c_str(), dllH.c_str(), "--root", homeH.c_str(), "--options", optionsH.c_str(), nullptr };
    const char* const* args = all + (wine.empty() ? 1 : 0);
    SDL_Process* p = SDL_CreateProcess(args, false);
    fprintf(stderr, "[engine] host started again with %s: %s\n", home.c_str(), p ? "ok" : SDL_GetError());
    if (p) SDL_DestroyProcess(p);
    return p != nullptr;
}


/* ── Scene files ──
 * A frozen copy of everything the world view draws, so one scene can be
 * re-rendered without a game running and compared between engine builds.
 * Layout: "CV4SCN1\0", then records of [u16 method][u16 0][u32 len][payload].
 * The snapshot payloads are the exact IPC messages, replayed through the same
 * handler; kSceneCamera is ours: float[3] target x, target z, distance. */
static const char     kSceneMagic[8] = "CV4SCN1";
static const uint16_t kSceneCamera   = 0xffff;

static bool scene_save(const char* path, const float cam[3])
{
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fwrite(kSceneMagic, sizeof kSceneMagic, 1, f) == 1;
    auto rec = [&](uint16_t method, const void* hdr, size_t hn,
                   const void* body, size_t bn) {
        uint16_t ids[2] = { method, 0 };
        uint32_t len = (uint32_t)(hn + bn);
        ok = ok && fwrite(ids, sizeof ids, 1, f) == 1
                && fwrite(&len, sizeof len, 1, f) == 1
                && (!hn || fwrite(hdr, hn, 1, f) == 1)
                && (!bn || fwrite(body, bn, 1, f) == 1);
    };
    {
        std::lock_guard<std::mutex> lk(g_state_mu);
        cv4_player_colors_header ph = {};
        ph.numSlots = (decltype(ph.numSlots))g_player_colors.size();
        rec(CV4_CTRL_METHOD_SNAPSHOT_PLAYERS, &ph, sizeof ph, g_player_colors.data(),
            g_player_colors.size() * sizeof(cv4_player_color));
        cv4_map_snapshot_header mh = {};
        mh.gridWidth = g_map_width;  mh.gridHeight = g_map_height;
        mh.wrapX     = g_map_wrapX;  mh.wrapY      = g_map_wrapY;
        mh.numPlots  = (decltype(mh.numPlots))g_plots.size();
        rec(CV4_CTRL_METHOD_SNAPSHOT_MAP, &mh, sizeof mh, g_plots.data(),
            g_plots.size() * sizeof(cv4_plot_snap));
        cv4_unit_snapshot_header uh = {};
        uh.numUnits = (decltype(uh.numUnits))g_units.size();
        std::vector<uint8_t> ub(g_units.size() * sizeof(cv4_unit_snap));
        if (!ub.empty()) memcpy(ub.data(), g_units.data(), ub.size());
        for (const std::string& t : g_unit_strings)
            ub.insert(ub.end(), t.c_str(), t.c_str() + t.size() + 1);
        uh.stringBytes = (uint32_t)(ub.size() - g_units.size() * sizeof(cv4_unit_snap));
        rec(CV4_CTRL_METHOD_SNAPSHOT_UNITS, &uh, sizeof uh, ub.data(), ub.size());
        if (!g_city_text.empty())
            rec(CV4_CTRL_METHOD_SNAPSHOT_CITIES, nullptr, 0, g_city_text.data(), g_city_text.size());
        if (!g_plot_text.empty())
            rec(CV4_CTRL_METHOD_SNAPSHOT_PLOTS, nullptr, 0, g_plot_text.data(), g_plot_text.size());
        const std::string hud = cv4engine::liveHudText();
        if (!hud.empty()) rec(CV4_CTRL_METHOD_SNAPSHOT_HUD, nullptr, 0, hud.data(), hud.size());
    }
    rec(kSceneCamera, cam, 3 * sizeof(float), nullptr, 0);
    return fclose(f) == 0 && ok;
}

/* Fills cam[] and sets hasCam when the file carries a camera. */
static bool scene_load(const char* path, float cam[3], bool& hasCam)
{
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    char magic[8];
    bool ok = fread(magic, sizeof magic, 1, f) == 1
           && memcmp(magic, kSceneMagic, sizeof magic) == 0;
    bool haveMap = false;
    uint16_t ids[2];
    uint32_t len;
    while (ok && fread(ids, sizeof ids, 1, f) == 1) {
        ok = fread(&len, sizeof len, 1, f) == 1 && len < (64u << 20);
        if (!ok) break;
        std::vector<uint8_t> body(len);
        ok = !len || fread(body.data(), len, 1, f) == 1;
        if (!ok) break;
        if (ids[0] == kSceneCamera) {
            if (len == 3 * sizeof(float)) { memcpy(cam, body.data(), len); hasCam = true; }
        } else {
            char resp[16];
            ok = cv4_dispatch_control(ids[0], body.data(), len, resp, sizeof resp) >= 0;
            haveMap |= ids[0] == CV4_CTRL_METHOD_SNAPSHOT_MAP;
        }
    }
    fclose(f);
    if (!ok || !haveMap) return false;
    std::lock_guard<std::mutex> lk(g_state_mu);
    g_engine_state = ENGINE_STATE_IN_GAME;
    return true;
}

/* For tests: CV4_ENGINE_INPUT names a file of "wait ms", "left x y",
 * "right x y", "middle x y", "press|release x y" (left), "rpress|rrelease x y" (right),
 * "move x y", "key name" and "hud" (waits for the interface) lines, played once a game is on
 * screen. Negative positions count from the right and bottom edges. The real
 * mouse is ignored meanwhile, so nobody's pointer has to be moved. */
struct TestInput {
    static constexpr SDL_MouseID kMouse = 0xC4C4;
    bool on = false, begun = false;
    std::deque<std::string> lines;
    uint64_t next = 0;
    int lookX = -1, lookY = -1;     /* "look x y": plot to centre on */
    /* "hold KEY ms": the key counts as held down for that long (what reads the keyboard's state:
     * moving the map with the arrows). */
    std::map<int, uint64_t> heldUntil;
    bool keyHeld(SDL_Scancode c) const { auto it = heldUntil.find((int)c); return it != heldUntil.end() && SDL_GetTicks() < it->second; }
    /* "fx TYPE dx dy": play an effect, in plots from the middle of the view. */
    struct Fx { std::string type; float dx, dy; };
    std::deque<Fx> fx;
    void open() {
        if (const char* c = getenv("CV4_ENGINE_CONTROL")) { control = c; on = live = !control.empty(); }
        const char* f = getenv("CV4_ENGINE_INPUT");
        FILE* h = f && *f ? fopen(f, "r") : nullptr;
        if (!h) return;
        char b[200];
        while (fgets(b, sizeof b, h)) lines.push_back(b);
        fclose(h);
        on = true;
    }
    /* Live control (tools/cv4test.py): CV4_ENGINE_CONTROL names a folder. Lines put into
     * its cmd.txt are taken as they come, at any moment; the verbs are those of
     * CV4_ENGINE_INPUT plus "shot path", "state path", "hits path", "record folder count
     * every", "quit" and "ack n" (writes n to ack.txt: all before it is done). */
    std::string control;
    bool live = false, wantQuit = false;
    std::string shotTo, stateTo, hitsTo, recordTo;
    int recordLeft = 0, recordEvery = 100, recordAt = 0;
    uint64_t recordNext = 0;
    uint64_t polled = 0;
    static std::string rest(const std::string& l)     /* what follows the verb, as it stands */
    {
        size_t a = l.find_first_of(" \t"); if (a == std::string::npos) return "";
        a = l.find_first_not_of(" \t", a); if (a == std::string::npos) return "";
        return l.substr(a, l.find_last_not_of("\r\n ") + 1 - a);
    }
    void poll() {
        if (control.empty() || SDL_GetTicks() < polled) return;
        polled = SDL_GetTicks() + 40;
        const std::string from = control + "/cmd.txt", mine = control + "/cmd.taken";
        if (rename(from.c_str(), mine.c_str()) != 0) return;       /* none, or still being written */
        if (FILE* h = fopen(mine.c_str(), "r")) {
            char b[1200];
            while (fgets(b, sizeof b, h)) if (b[0] != '\n' && b[0] != '\r') lines.push_back(b);
            fclose(h);
        }
        remove(mine.c_str());
        on = live = true;
    }
    void pump(int W, int H) {
        poll();
        if (!on || SDL_GetTicks() < next) return;
        if (holding) { holding = false; next = SDL_GetTicks() + 60; SDL_PushEvent(&held); return; }
        if (lines.empty()) return;
        if (!live) {   /* From the first game on, also in the menu. */
            std::lock_guard<std::mutex> lk(g_state_mu);
            if (g_engine_state == ENGINE_STATE_IN_GAME) begun = true;
            static const bool fromMenu = getenv("CV4_ENGINE_INPUT_MENU") != nullptr;
            if (!begun && !fromMenu) return;
        }
        if (lines.front().compare(0, 3, "hud") == 0 && !cv4engine::liveHudReady()) { next = SDL_GetTicks() + 200; return; }
        const std::string l = lines.front(); lines.pop_front();
        char verb[16] = "", arg[32] = ""; float x = 0, y = 0;
        sscanf(l.c_str(), "%15s %31s", verb, arg);
        const std::string v = verb;
        next = SDL_GetTicks() + 120;
        if (v == "hud") return;                    /* waited for the interface */
        if (v == "wait") { next = SDL_GetTicks() + (uint64_t)atoi(arg); return; }
        fprintf(stderr, "[test] %s", l.c_str());
        SDL_Event e; SDL_zero(e);
        if (v == "wheel") { e.type = SDL_EVENT_MOUSE_WHEEL; e.wheel.y = (float)atof(arg); SDL_PushEvent(&e); return; }
        if (v == "shot")  { shotTo = rest(l); return; }
        if (v == "state") { stateTo = rest(l); return; }
        if (v == "hits")  { hitsTo = rest(l); return; }
        if (v == "quit")  { wantQuit = true; return; }
        if (v == "ack")   {
            const std::string to = control + "/ack.tmp", fin = control + "/ack.txt";
            if (FILE* h = fopen(to.c_str(), "w")) { fputs(arg, h); fclose(h); remove(fin.c_str()); rename(to.c_str(), fin.c_str()); }
            next = SDL_GetTicks();
            return;
        }
        if (v == "record") {                      /* record <pictures> <milliseconds between> <folder> */
            char dir[1000] = ""; int n = 0, ev = 100;
            if (sscanf(l.c_str(), "%*s %d %d %999[^\r\n]", &n, &ev, dir) == 3) { recordTo = dir; recordLeft = n; recordEvery = ev < 1 ? 1 : ev; recordAt = 0; recordNext = 0; }
            return;
        }
        if (v == "type") {                        /* the pointer must outlive the event */
            static std::deque<std::string> typed;
            typed.push_back(l.size() > 5 ? l.substr(5, l.find_last_not_of("\r\n") - 4) : "");   /* with its spaces */
            e.type = SDL_EVENT_TEXT_INPUT; e.text.text = typed.back().c_str(); SDL_PushEvent(&e);
            return;
        }
        if (v == "mods") {                        /* 1 Shift, 2 Ctrl, 4 Alt, added up */
            const int n = atoi(arg);
            SDL_SetModState((SDL_Keymod)((n & 1 ? SDL_KMOD_LSHIFT : 0) | (n & 2 ? SDL_KMOD_LCTRL : 0) | (n & 4 ? SDL_KMOD_LALT : 0)));
            return;
        }
        if (v == "key") {
            e.type = SDL_EVENT_KEY_DOWN; e.key.key = SDL_GetKeyFromName(arg); e.key.down = true; e.key.mod = SDL_GetModState();
            SDL_PushEvent(&e);
            e.type = SDL_EVENT_KEY_UP; e.key.down = false; SDL_PushEvent(&e);
            return;
        }
        if (v == "hold") {
            char name[40] = ""; int ms = 0;
            if (sscanf(l.c_str(), "%*s %39s %d", name, &ms) == 2)
                heldUntil[(int)SDL_GetScancodeFromName(name)] = SDL_GetTicks() + (uint64_t)std::max(0, ms);
            return;
        }
        if (v == "fx") {
            char type[80] = "";
            if (sscanf(l.c_str(), "%*s %79s %f %f", type, &x, &y) == 3) fx.push_back({ type, x, y });
            return;
        }
        if (sscanf(l.c_str(), "%*s %f %f", &x, &y) != 2) return;
        if (v == "look") { lookX = (int)x; lookY = (int)y; return; }
        if (x < 0) x += (float)W;
        if (y < 0) y += (float)H;
        e.type = SDL_EVENT_MOUSE_MOTION; e.motion.which = kMouse; e.motion.x = x; e.motion.y = y;
        SDL_PushEvent(&e);
        if (v != "left" && v != "right" && v != "double" && v != "press" && v != "release"
            && v != "middle" && v != "rpress" && v != "rrelease") return;
        SDL_zero(e);
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN; e.button.which = kMouse; e.button.x = x; e.button.y = y;
        e.button.button = v == "right" || v == "rpress" || v == "rrelease" ? SDL_BUTTON_RIGHT : v == "middle" ? SDL_BUTTON_MIDDLE : SDL_BUTTON_LEFT; e.button.down = true;
        e.button.clicks = v == "double" ? 2 : 1;
        if (v == "release" || v == "rrelease") { e.type = SDL_EVENT_MOUSE_BUTTON_UP; e.button.down = false; }
        SDL_PushEvent(&e);
        if (v == "press" || v == "release" || v == "rpress" || v == "rrelease") return;
        /* Released a little later: the menus look at the button once a frame. */
        e.type = SDL_EVENT_MOUSE_BUTTON_UP; e.button.down = false; held = e; holding = true;
    }
    SDL_Event held; bool holding = false;
};

int main(int argc, char** argv)
{
    /* Log routing — default: <exe_dir>/cv4_engine.log, truncated each
     * run. Override with `--log stdout` or `--log <path>`. Done before
     * any fprintf so all startup output lands in the right destination.
     * modhost forwards its `--log` choice via the spawn command line, so
     * engine and modhost stay in lockstep (per-process files vs. shared
     * stdout). */
    const char* log_target = nullptr;
    bool nif_verbose = false;
    /* Measuring mode: draw a saved scene without a game, and optionally write
     * one PNG and exit.
     *   --scene F.scene [--shot out.png] [--size WxH] [--cam X,Y[,DIST]] [--hud]
     * X,Y is a plot; DIST is the retail camera distance (default 2200).
     * Time stands still while --shot is given, so output is repeatable. */
    TestInput testInput;
    testInput.open();
    const char* scenePath = nullptr;
    const char* shotPath  = nullptr;
    int   W = 1280, H = 720;
    bool  shotHud = false, camGiven = false, sizeGiven = false;
    std::string optionsFile, hostExe, homeMod, rendererArg;
    auto slashes = [](std::string p) { for (char& c : p) if (c == '\\') c = '/'; while (!p.empty() && p.back() == '/') p.pop_back(); return p; };
    float camArgX = 0, camArgY = 0, camArgDist = 2200.0f;
    /* First of all: how the drives of the host's Windows map to this system (Linux). */
    for (int i = 1; i + 1 < argc; ++i) if (strcmp(argv[i], "--drives") == 0) cv4engine::setDrives(argv[i + 1]);
    using cv4engine::nativePath;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--hud") == 0) { shotHud = true; continue; }
        if (i + 1 < argc && strcmp(argv[i], "--drives") == 0) { ++i; continue; }
        if (i + 1 < argc && strcmp(argv[i], "--ipc") == 0) { g_ipc_endpoint = argv[++i]; continue; }
        if (strcmp(argv[i], "--nofog") == 0) { g_fog.enabled = false; continue; }
        if (i + 1 < argc) {
            if (strcmp(argv[i], "--scene") == 0) { scenePath = argv[++i]; continue; }
            if (strcmp(argv[i], "--shot")  == 0) { shotPath  = argv[++i]; continue; }
            /* From modhost: the folders of the mod and the games, the settings file. */
            if (strcmp(argv[i], "--quirks") == 0) { const std::string q = slashes(nativePath(argv[++i])); cv4engine::modFolderGiven() = q.empty() ? "-" : q; continue; }
            if (strcmp(argv[i], "--root") == 0) { cv4engine::assetFolders().mod  = slashes(nativePath(argv[++i])); continue; }
            if (strcmp(argv[i], "--bts")  == 0) { cv4engine::assetFolders().bts  = slashes(nativePath(argv[++i])); continue; }
            if (strcmp(argv[i], "--base") == 0) { cv4engine::assetFolders().base = slashes(nativePath(argv[++i])); continue; }
            if (strcmp(argv[i], "--options") == 0) { optionsFile = nativePath(argv[++i]); continue; }
            if (strcmp(argv[i], "--saves") == 0) { cv4engine::menuSaveFolder() = slashes(nativePath(argv[++i])); continue; }
            if (strcmp(argv[i], "--renderer") == 0) { rendererArg = argv[++i]; continue; }
            if (strcmp(argv[i], "--host") == 0) { hostExe = nativePath(argv[++i]); continue; }
            if (strcmp(argv[i], "--home") == 0) { homeMod = slashes(nativePath(argv[++i])); continue; }
            if (strcmp(argv[i], "--size")  == 0) {
                int w = 0, h = 0;
                if (sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64
                    && w <= 8192 && h <= 8192) { W = w; H = h; sizeGiven = true; }
                continue;
            }
            if (strcmp(argv[i], "--cam") == 0) {
                camGiven = sscanf(argv[++i], "%f,%f,%f",
                                  &camArgX, &camArgY, &camArgDist) >= 2;
                continue;
            }
        }
        if (i + 1 < argc && strcmp(argv[i], "--log") == 0) {
            log_target = argv[i + 1]; ++i; continue;
        }
        if (strcmp(argv[i], "--nif-verbose") == 0) { nif_verbose = true; continue; }
        /* Which reading of Civ4's TeamColor.bmp placeholder to start in;
         * F6 flips it live so the two can be compared on the same scene.
         * See NifModel::TeamColorMode for the trace evidence. */
        if (strcmp(argv[i], "--teamcolor-skip") == 0) {
            cv4engine::NifModel::setTeamColorMode(
                cv4engine::NifModel::TeamColorMode::Skip);
            continue;
        }
    }
    /* Same switch via the environment. modhost spawns us with its own
     * command line (it forwards only --log/--nif-verbose) but hands down its
     * whole environment, so this is the only way to set the mode for a
     * modhost-launched engine without teaching modhost a new flag. */
    if (const char* tcEnv = getenv("CV4_TEAMCOLOR")) {
        bool skip = (strcmp(tcEnv, "skip") == 0);
        cv4engine::NifModel::setTeamColorMode(
            skip ? cv4engine::NifModel::TeamColorMode::Skip
                 : cv4engine::NifModel::TeamColorMode::Paint);
    }
    cv4engine::NifModel::setVerboseLogging(nif_verbose);
    if (!log_target || strcmp(log_target, "stdout") != 0) {
        char log_path[1024];
        if (log_target) {
            strncpy(log_path, nativePath(log_target).c_str(), sizeof log_path - 1);
            log_path[sizeof log_path - 1] = 0;
        } else {
            const char* base = SDL_GetBasePath();   /* incl. trailing slash */
            snprintf(log_path, sizeof log_path,
                     "%scv4_engine.log", base ? base : "");
        }
        /* A file named by --log may be the host's own log: written at its end, never emptied. */
        FILE* lf = freopen(log_path, log_target ? "a" : "w", stderr);
        (void)lf;  /* freopen fail → fall back to original stderr */
    }

#if defined(_WIN32)
    /* A fault ended the program without a word (issue #57): say what and where before Windows takes it away.
     * The address is given against the program's own start, so it can be looked up in any copy of this build. */
    SetUnhandledExceptionFilter([](EXCEPTION_POINTERS* e) -> LONG {
        HMODULE mod = nullptr; char name[MAX_PATH] = "?";
        const void* at = e->ExceptionRecord->ExceptionAddress;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &mod) && mod)
            GetModuleFileNameA(mod, name, sizeof name);
        const char* base = strrchr(name, '\\');
        fprintf(stderr, "[engine] CRASH: exception 0x%08lx at %s+0x%llx\n", (unsigned long)e->ExceptionRecord->ExceptionCode,
                base ? base + 1 : name, (unsigned long long)((const char*)at - (const char*)mod));
        void* frames[24]; const USHORT n = CaptureStackBackTrace(0, 24, frames, nullptr);
        for (USHORT i = 0; i < n; ++i) {
            HMODULE m = nullptr; char mn[MAX_PATH] = "?";
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)frames[i], &m) && m)
                GetModuleFileNameA(m, mn, sizeof mn);
            const char* b = strrchr(mn, '\\');
            fprintf(stderr, "[engine]   from %s+0x%llx\n", b ? b + 1 : mn, (unsigned long long)((const char*)frames[i] - (const char*)m));
        }
        fflush(stderr);
        return EXCEPTION_CONTINUE_SEARCH;
    });
#endif
    fprintf(stderr, "[engine] startup build=" __DATE__ " " __TIME__
            " (terrain-resample+nif-alphablend)\n");
    fprintf(stderr, "[engine] TeamColor geometry: %s\n",
            cv4engine::NifModel::teamColorMode()
                == cv4engine::NifModel::TeamColorMode::Skip
            ? "SKIPPED (not drawn)" : "PAINTED in player colour");
    if (!cv4engine::wineVersion().empty()) fprintf(stderr, "[engine] running under Wine %s\n", cv4engine::wineVersion().c_str());
    if (!cv4engine::drives().empty()) fprintf(stderr, "[engine] drives: %s\n", cv4engine::drives().c_str());
    fflush(stderr);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "[engine] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    if (shotPath && !scenePath) {
        fprintf(stderr, "[shot] --shot needs --scene\n");
        SDL_Quit();
        return 2;
    }
    float sceneCam[3] = { 0, 0, 0 };
    bool  sceneHasCam = false;
    if (scenePath) {
        if (!scene_load(scenePath, sceneCam, sceneHasCam)) {
            fprintf(stderr, "[scene] cannot load %s\n", scenePath);
            SDL_Quit();
            return 2;
        }
    } else {
        /* Spawn the IPC server thread immediately so cv4_modhost can connect
         * as soon as it spawns us. Renderer comes up in parallel. Detached at
         * once: accept() blocks, so it can never be joined, and a joinable
         * std::thread aborts the process on every early return below. */
        std::thread(ipc_thread_main).detach();
    }

    {
        const char* base = SDL_GetBasePath();   /* incl. trailing slash */
        const std::string here = base ? base : "";
        {
            std::string mod = cv4engine::assetFolders().mod;
            while (!mod.empty() && (mod.back() == '/' || mod.back() == '\\')) mod.pop_back();
            cv4engine::settingsMod(mod.substr(mod.find_last_of("/\\") + 1));
        }
        cv4engine::settingsOpen(optionsFile.empty() ? here + "../cv4_modhost/cv4_settings.json" : optionsFile);
        if (!cv4engine::menuLoad(here + "data/main_menu.xml")) {
            fprintf(stderr, "[engine] no menu definition — exiting\n");
            SDL_Quit();
            return 2;
        }
        cv4engine::theme().load();
    }
    /* What the player chose in Settings > Graphics. */
    if (!shotPath && !sizeGiven) {
        int w = 0, h = 0;
        if (sscanf(cv4engine::settingText("VIDEO_SIZE", "").c_str(), "%dx%d", &w, &h) == 2 && w >= 800 && h >= 600) { W = w; H = h; }
    }
    auto resetFlags = [&]() -> uint32_t {
        if (shotPath) return BGFX_RESET_NONE;
        const int n = cv4engine::setting("VIDEO_SAMPLES", 0);
        return BGFX_RESET_VSYNC | (n >= 16 ? BGFX_RESET_MSAA_X16 : n >= 8 ? BGFX_RESET_MSAA_X8 : n >= 4 ? BGFX_RESET_MSAA_X4 : n >= 2 ? BGFX_RESET_MSAA_X2 : 0u);
    };
    const bool fullScreen = !shotPath && !sizeGiven && cv4engine::setting("VIDEO_FULLSCREEN", 0) != 0;

    SDL_Window* window = SDL_CreateWindow("cv4engine", W, H,
        shotPath ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE | (fullScreen ? SDL_WINDOW_FULLSCREEN : 0));
    if (!window) {
        fprintf(stderr, "[engine] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    if (fullScreen) { SDL_SyncWindow(window); SDL_GetWindowSize(window, &W, &H); }

    bgfx::Init init;
    init.type                  = bgfx::RendererType::Count;
#if defined(SDL_PLATFORM_LINUX)
    /* bgfx would take Vulkan first. OpenGL is the one this program was proven with on
     * Linux through a whole game; Vulkan draws our scenes too and can be asked for. */
    init.type                  = bgfx::RendererType::OpenGL;
#endif
    /* One drawing interface by name (opengl, vulkan, d3d11): --renderer, else the
     * environment's CV4_RENDERER (it passes through the host), else VIDEO_RENDERER in
     * the settings file. */
    {
        std::string r = rendererArg;
        if (r.empty()) if (const char* e = getenv("CV4_RENDERER")) r = e;
        if (r.empty()) r = cv4engine::settingText("VIDEO_RENDERER", "");
        if (!r.empty()) {
            const bgfx::RendererType::Enum t = r == "opengl" || r == "gl" ? bgfx::RendererType::OpenGL : r == "vulkan" ? bgfx::RendererType::Vulkan
                                             : r == "d3d11" ? bgfx::RendererType::Direct3D11 : bgfx::RendererType::Count;
            if (t == bgfx::RendererType::Count) fprintf(stderr, "[engine] renderer \"%s\" is not a name I know (opengl, vulkan, d3d11)\n", r.c_str());
            else init.type = t;
        }
    }
    init.resolution.width      = (uint32_t)W;
    init.resolution.height     = (uint32_t)H;
    init.resolution.reset      = resetFlags();
    init.callback              = cv4engine::shotCallback();
    init.platformData.nwh      = native_window(window);
    init.platformData.ndt      = native_display(window);
    if (on_wayland()) init.platformData.type = bgfx::NativeWindowHandleType::Wayland;
    bgfx::renderFrame();
    /* Draped overlays (rivers, shadows) are finer than the defaults allow for. */
    init.limits.maxTransientVbSize = 24u << 20;
    init.limits.maxTransientIbSize = 8u << 20;
    if (!bgfx::init(init)) {
        fprintf(stderr, "[engine] bgfx::init failed\n");
        SDL_DestroyWindow(window); SDL_Quit(); return 1;
    }
    bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x103060ff, 1.0f, 0);
    bgfx::setViewRect(0, 0, 0, (uint16_t)W, (uint16_t)H);

    imguiCreate();

    /* World renderer for IN_GAME state. Init returns false if shaders fail —
     * we still render the menu so the user can exit. */
    cv4engine::WorldRenderer worldRenderer;
    cv4engine::ArtDb artDb;
    bool worldReady = worldRenderer.init();
    std::unique_ptr<cv4engine::ReligionScene> menuScene;      /* what the mod shows behind its menu */
    std::string menuSceneOf; float menuSceneTime = 0;
    uint64_t quitAt = 0;                   /* another mod takes over in a new window */
    uint64_t lastSnapshotSeq = 0;

    cv4engine::NifModel::initVertexLayout();
    bgfx::ShaderHandle vsNif = bgfx::createEmbeddedShader(s_nifShaders,
        bgfx::getRendererType(), "vs_nif");
    bgfx::ShaderHandle fsNif = bgfx::createEmbeddedShader(s_nifShaders,
        bgfx::getRendererType(), "fs_nif");
    bgfx::ProgramHandle nifProg = bgfx::createProgram(vsNif, fsNif, true);
    bgfx::UniformHandle nifTexSampler = bgfx::createUniform(
        "s_texColor", bgfx::UniformType::Sampler);
    cv4engine::NifModel::initGround();
    auto bindHeightMap = [&]() {
        const cv4engine::TerrainHeight& h = worldRenderer.height();
        cv4engine::NifModel::setGroundMap(worldRenderer.heightTexture(), h.originX(), h.originZ(),
                                          (float)h.sub(), h.nodesX(), h.nodesZ());
    };
    /* Terrain, heights and fog from the current plot snapshot. */
    /* Which kind of ground each layer of the texture arrays shows. Every kind has one
     * where they fit; of more (Caveman2Cosmos has 102), those on the map have. */
    std::vector<int> groundLayers;
    auto terrainLayers = [&]() {
        std::vector<int> out;
        const int n = (int)artDb.terrainCount();
        if (n <= cv4engine::kMaxTerrains) { for (int i = 0; i < n; ++i) out.push_back(i); }
        else {
            std::vector<bool> used((size_t)n);
            for (int i = 0; i < n; ++i) {
                const std::string& t = artDb.terrain(i)->typeName;
                used[i] = t == "ART_DEF_TERRAIN_PEAK" || t == "ART_DEF_TERRAIN_HILL";
            }
            { std::lock_guard<std::mutex> lk(g_state_mu); for (const cv4_plot_snap& p : g_plots) if (p.terrain < n) used[p.terrain] = true; }
            for (int i = 0; i < n && (int)out.size() < cv4engine::kMaxTerrains; ++i) if (used[i]) out.push_back(i);
        }
        std::vector<uint8_t> of(256, 0);
        for (size_t l = 0; l < out.size(); ++l) if (out[l] < 256) of[(size_t)out[l]] = (uint8_t)l;
        worldRenderer.setTerrainLayers(of);
        return groundLayers = out;
    };
    auto buildTerrain = [&]() {
        /* Build two terrain texture arrays — the mask atlas (4 cols
         * × 8 rows × 128px corner-mask pieces, 512×1024) and the
         * tiled detail (512×512). Cap terrain count to the shader's
         * MAX_TERRAINS so out-of-range indices fold safely. */
        const std::vector<int> layers = terrainLayers();
        const size_t nT = layers.size();
        fprintf(stderr, "[engine] terrain: artDb.terrainCount=%zu, using %zu (kMaxTerrains=%d)\n",
                artDb.terrainCount(), nT, (int)cv4engine::kMaxTerrains);
        std::vector<std::string> maskPaths(nT), detailPaths(nT);
        std::vector<cv4engine::TerrainMeta> metas(nT);
        for (size_t i = 0; i < nT; ++i) {
            const cv4engine::ArtInfo* a = artDb.terrain(layers[i]);
            if (!a) continue;
            maskPaths[i]   = a->nif;
            detailPaths[i] = a->detail;
            metas[i].layerOrder = a->layerOrder;
            memcpy(metas[i].blend, a->blend, sizeof metas[i].blend);
            for (int k = 0; k < 16; ++k) metas[i].variants[k] = a->variants[k];
            /* Detect atlas grid from source DDS dimensions.
             * 512×1024 → 4×8 of 128×128, 1024×1024 → 4×4 of 256×256. */
            uint32_t ddsW = 0, ddsH = 0;
            int rows = 8;
            if (peek_dds_dimensions(a->nif, ddsW, ddsH) && ddsW > 0) {
                rows = (int)((ddsH * 4 + ddsW / 2) / ddsW);
                if (rows != 4 && rows != 8) rows = 8;
            }
            metas[i].atlasRows = rows;
            fprintf(stderr, "[engine] terrain[%zu] %s lo=%d atlas=%ux%u rows=%d mask='%s'\n",
                    i, a->typeName.c_str(), a->layerOrder,
                    ddsW, ddsH, rows, a->nif.c_str());
        }
        /* Graceful fallback for terrains whose blend texture is absent
         * from the install. AoE's "hell"/blighted terrains (Broken
         * Lands, Fields of Perdition, Burning Sands, Marsh, blighted
         * water...) reference blend DDS that ship in NO FPK and NO loose
         * dir, so art_db.resolve() returns empty and they'd render as
         * the magenta missing-texture placeholder — and the Armageddon
         * mechanic converts terrain to them over time, so they spread
         * as the game advances. Substitute a visually similar EXISTING
         * terrain's blend so blighted land reads as plausible terrain
         * (dry hell → Desert, Marsh → Grass, blighted water → Coast/
         * Ocean) instead of magenta. */
        {
            std::map<std::string, size_t> byType;
            for (size_t i = 0; i < nT; ++i) {
                const cv4engine::ArtInfo* a = artDb.terrain(layers[i]);
                if (a) byType[a->typeName] = i;
            }
            struct { const char* missing; const char* fallback; } fb[] = {
                { "ART_DEF_TERRAIN_BROKEN_LANDS",        "ART_DEF_TERRAIN_DESERT" },
                { "ART_DEF_TERRAIN_FIELDS_OF_PERDITION", "ART_DEF_TERRAIN_DESERT" },
                { "ART_DEF_TERRAIN_BURNING_SANDS",       "ART_DEF_TERRAIN_DESERT" },
                { "ART_DEF_TERRAIN_MARSH",               "ART_DEF_TERRAIN_GRASS"  },
                { "ART_DEF_TERRAIN_SHALLOWS",            "ART_DEF_TERRAIN_COAST"  },
                { "ART_DEF_TERRAIN_BLIGHTED_COAST",      "ART_DEF_TERRAIN_COAST"  },
                { "ART_DEF_TERRAIN_BLACKWATER",          "ART_DEF_TERRAIN_OCEAN"  },
                { "ART_DEF_TERRAIN_OCEAN_DEEP",          "ART_DEF_TERRAIN_OCEAN"  },
            };
            for (size_t i = 0; i < nT; ++i) {
                if (!maskPaths[i].empty()) continue;   /* has a real blend */
                const cv4engine::ArtInfo* a = artDb.terrain(layers[i]);
                const char* fbType = "ART_DEF_TERRAIN_GRASS"; /* generic land default */
                if (a) for (auto& m : fb) if (a->typeName == m.missing) { fbType = m.fallback; break; }
                auto it = byType.find(fbType);
                bool ok = false;
                if (it != byType.end() && !maskPaths[it->second].empty()) {
                    size_t j = it->second;
                    maskPaths[i]       = maskPaths[j];
                    detailPaths[i]     = detailPaths[j];
                    metas[i].atlasRows = metas[j].atlasRows;
                    ok = true;
                }
                fprintf(stderr, "[engine] terrain[%zu] %s: blend MISSING -> fallback %s (%s)\n",
                        i, a ? a->typeName.c_str() : "?", fbType, ok ? "applied" : "unavailable");
            }
        }
        std::vector<float> terrainTints;
        std::vector<uint8_t> maskPixels;
        bgfx::TextureHandle maskArr   = build_terrain_texture_array(maskPaths,   1024, 1024, "mask",
                                                                    &terrainTints, &maskPixels);
        bgfx::TextureHandle detailArr = build_terrain_texture_array(detailPaths, 512, 512,  "detail");
        if (bgfx::isValid(maskArr))   worldRenderer.setTerrainMaskArray(maskArr);
        if (bgfx::isValid(detailArr)) worldRenderer.setTerrainDetailArray(detailArr);
        worldRenderer.setTerrainMetadata(metas);
        worldRenderer.setTerrainMaskPixels(maskPixels, 1024, 1024);
        worldRenderer.setTerrainTints(terrainTints);
        /* Resolve peak/hill indices in the terrain layer array so the
         * world mesh can override per-corner terrain index for plots
         * with plotType=peak/hill. */
        {
            int peakIdx = -1, hillIdx = -1;
            for (size_t i = 0; i < nT; ++i) {
                const cv4engine::ArtInfo* a = artDb.terrain(layers[i]);
                if (!a) continue;
                if (a->typeName == "ART_DEF_TERRAIN_PEAK") peakIdx = (int)i;
                if (a->typeName == "ART_DEF_TERRAIN_HILL") hillIdx = (int)i;
            }
            fprintf(stderr, "[engine] raised-terrain indices: peak=%d hill=%d\n",
                    peakIdx, hillIdx);
            worldRenderer.setRaisedTerrainIndices(peakIdx, hillIdx);
        }
    };
    auto rebuildWorld = [&]() {
        std::lock_guard<std::mutex> lk(g_state_mu);
        const int w = g_map_width, h = g_map_height;
        if (w <= 0 || h <= 0 || g_plots.size() < (size_t)w * h) return;
        g_fog.setMap(w, h, g_plots.data(), g_plots.size());
        /* Unexplored hills and mountains lie flat, or they would stand out as
         * black shapes in front of land that is explored. */
        std::vector<cv4_plot_snap> known = g_plots;
        for (cv4_plot_snap& p : known)
            if (p.plotType < 2 && !g_fog.showsPlot(p)) p.plotType = 2;
        const uint64_t t0 = SDL_GetTicks();
        worldRenderer.buildMesh((uint16_t)w, (uint16_t)h, known.data(), (uint32_t)known.size());
        const uint64_t ms = SDL_GetTicks() - t0;
        if (ms > 15) fprintf(stderr, "[wr] terrain rebuild took %u ms\n", (unsigned)ms);
        bindHeightMap();
        cv4engine::NifModel::setFog(g_fog.texture(), -0.5f * w, -0.5f * h, (float)w, (float)h);
    };

    /* River rendering — uses the simple vs_world/fs_world shaders (position
     * + color + normal, Lambert). Each frame we walk the plot snapshot and
     * emit thin blue quads along plot edges marked with NOfRiver/WOfRiver
     * (cv4_plot_snap.flags bit2/bit3). Transient buffers — small mesh,
     * trivial to rebuild each frame. */
    bgfx::ShaderHandle vsWorld = bgfx::createEmbeddedShader(s_worldShaders,
        bgfx::getRendererType(), "vs_world");
    bgfx::ShaderHandle fsWorld = bgfx::createEmbeddedShader(s_worldShaders,
        bgfx::getRendererType(), "fs_world");
    bgfx::ProgramHandle riverProg = bgfx::createProgram(vsWorld, fsWorld, true);
    bgfx::VertexLayout riverLayout;
    riverLayout.begin()
        .add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color0,   4, bgfx::AttribType::Uint8, /*norm*/true)
        .add(bgfx::Attrib::Normal,   3, bgfx::AttribType::Float)
        .end();

    /* Art-define database (XML driver): loaded once on first IN_GAME entry.
     * Uses the same search-root chain as modhost. Hardcoded paths until
     * we wire --mod-root through cv4_modhost spawn args. */
    for (const std::string& r : cv4engine::defaultAssetRoots()) artDb.addSearchRoot(r);
    cv4engine::interfacePicturesAhead();        /* the walk through the art folders, out of the first screen's way */
    auto fxTexture = [&artDb](const std::string& file, const std::string& nif) -> bgfx::TextureHandle {
        static std::map<std::string, bgfx::TextureHandle> had;
        /* Beside the model first, unpacked or in an archive: the menu has no index of all pictures yet. */
        std::string path = nif.substr(0, nif.find_last_of("/\\") + 1) + file.substr(file.find_last_of("/\\") + 1);
        const size_t art = path.rfind("/Art/");
        if (FILE* f = fopen(path.c_str(), "rb")) fclose(f);
        else if (art != std::string::npos && !(path = artDb.resolve(path.substr(art + 1))).empty()) {}
        else if ((path = artDb.findTexture(file, nif)).empty()) path = artDb.resolve("Art/Shared/" + file.substr(file.find_last_of("/\\") + 1));
        if (path.empty()) { fprintf(stderr, "[fx] no texture %s for %s\n", file.c_str(), nif.c_str()); return BGFX_INVALID_HANDLE; }
        auto it = had.find(path);
        if (it == had.end()) { uint32_t tw = 0, th = 0; it = had.emplace(path, load_texture_from_file(path.c_str(), &tw, &th)).first; }
        return it->second;
    };
    cv4engine::Audio audio;
    struct {
        std::string menu;                       /* the main menu's music */
        bool menuOn = false, asked = false, waiting = false, screen = false, over = false;
        double next = 0;                        /* when the next song may start or be asked for */
        std::string song, city = "-";
        int landW = 0, landH = 0; std::vector<std::string> landNames; std::string land;
        std::string landNow, landNext; double landSince = 0, told = 0; float level = 1;
        struct Place { int x, y; std::string scape, song; };
        std::vector<Place> towns, flyers;       /* flyers: scape is their patrol sound */
        std::vector<std::pair<int, int>> huts;
        /* STEPS: which sound a step makes on which plot. */
        int stepW = 0, stepH = 0; std::string stepCells;
        std::map<std::string, size_t> stepIndex; std::vector<std::vector<std::string>> stepClasses;
        std::string step(const std::string& script, float x, float z) const     /* world, in plots */
        {
            auto it = stepIndex.find(script);
            if (it == stepIndex.end() || stepCells.empty()) return script;
            const int gx = (((int)floorf(x + 0.5f * stepW)) % stepW + stepW) % stepW, gy = (int)floorf(z + 0.5f * stepH);
            if (gy < 0 || gy >= stepH) return script;
            const size_t c = (size_t)(stepCells[(size_t)gy * stepW + gx] - '0');
            if (c >= stepClasses.size() || it->second >= stepClasses[c].size() || stepClasses[c][it->second] == "-") return script;
            return stepClasses[c][it->second];
        }
    } snd;
    if (!shotPath && audio.start(cv4engine::defaultAssetRoots())) {
        if (const cv4engine::MenuBack* b = cv4engine::menuBack()) snd.menu = b->song;
    }
    /* Settings that act at once. cv4_options.py reads the same file. */
    struct { bool single, bars, noZoom, frozen, noEffects; } gfx{};
    auto applySettings = [&] {
        using cv4engine::setting;
        static const char* const names[] = { "VOLUME_MASTER", "VOLUME_MUSIC", "VOLUME_EFFECTS", "VOLUME_SPEECH", "VOLUME_AMBIENCE", "VOLUME_INTERFACE" };
        for (int i = 0; i < 6; ++i)
            audio.volume((cv4engine::Audio::Volume)i, setting(std::string(names[i]) + "_OFF", 0) ? 0 : setting(names[i], i == 0 ? 16 : 19));
        gfx.single = setting("GRAPHICOPTION_SINGLE_UNIT_GRAPHICS", 0); gfx.bars = setting("GRAPHICOPTION_HEALTH_BARS", 1);
        gfx.noZoom = setting("GRAPHICOPTION_NO_COMBAT_ZOOM", 0); gfx.frozen = setting("GRAPHICOPTION_FROZEN_ANIMATIONS", 0);
        gfx.noEffects = setting("GRAPHICOPTION_EFFECTS_DISABLED", 0);
    };
    applySettings();
    cv4engine::Audio::Point ear;
    bool artDbLoaded = false;
    bool artDbRead = false;         /* the art definitions alone: a screen over the main menu needs them too */
    cv4engine::CityRenderer cityRenderer;
    cv4engine::PlotRenderer plotRenderer;
    cv4engine::WaterRenderer waterRenderer;
    int floodPlain = -1;                  /* the feature drawn with the rivers */

    /* NifModel cache, keyed by absolute NIF path. Many plots share the
     * same model — load each NIF once, render N times with per-plot
     * world transforms. */
    std::map<std::string, std::unique_ptr<cv4engine::NifModel>> nifCache;
    /* Units in motion, and the poses their figures hold. */
    cv4engine::UnitActors unitActors;
    std::map<std::string, std::string> underWay;  /* units whose wheels or wake can be heard */
    struct FigurePose {
        cv4engine::NifModel::Pose pose; uint32_t frame = 0;
        /* The clip's effects: which are due, and where their nodes are. */
        struct Due { std::string node, effect; float pos[3], axis[3][3]; bool now; int chance = -1; };
        std::vector<Due> due;
        int clip = -2; float time = 0;
        std::vector<cv4engine::NifModel::Place> nodes;     /* of ModelFx */
    };
    cv4engine::Effects effects;
    /* Models shown in boxes of the interface, each drawn into its own picture. */
    struct ModelPicture {
    float wide = 0, top = 0;                     /* a flag: its crossbar, the tip of its pole */
        bgfx::FrameBufferHandle fb = BGFX_INVALID_HANDLE;
        std::unique_ptr<cv4engine::ReligionScene> scene;     /* outlives fx */
        std::unique_ptr<cv4engine::Effects> fx; float time = 0;
        float mid[3] = {0, 0, 0}, radius = 0;
        int frames = 0; uint64_t seen = 0;
        bool sunk = false; float floor = 0;     /* parts of it are under the ground, which is at `floor` */
        ~ModelPicture() { if (bgfx::isValid(fb)) bgfx::destroy(fb); }
    };
    std::map<std::string, std::unique_ptr<ModelPicture>> modelPictures;
    /* Views of a place on the map inside a full-window screen. The map itself
     * is hidden then, so each frame draws one of them instead of it. */
    bool filmOn = false;
    bool camLent = false, lentUnits = true;
    unsigned lentTurn = 0;
    uint64_t modelPictureFrame = 0;
    bool effectsReady = false;
    std::map<std::string, std::unique_ptr<FigurePose>> figurePoses;
    /* Standing figures stretch or shift their weight now and then. Each time its
     * idle animation ends a figure has a chance of 2 % (ANIMATIONPATH_IDLE in
     * Civ4AnimationPathInfos.xml). CV4_FIDGET=<percent> for tests. */
    struct Fidget { int clip = -1; float t = 0; uint32_t frame = 0; };
    std::map<std::string, Fidget> fidgets;
    const char* fidgetEnv = getenv("CV4_FIDGET");
    const float fidgetChance = fidgetEnv ? (float)atof(fidgetEnv) / 100.0f : 0.02f;
    /* What a unit's model shows all the time: its own particle systems, and
     * attachables hung on its nodes. */
    struct ModelFx {
        struct Item { cv4engine::EffectArt art; std::vector<int> nodes; bool damage = false; };
        std::vector<std::unique_ptr<Item>> items;
    };
    std::map<const cv4engine::NifModel*, ModelFx> modelFx;
    uint32_t unitsSeen = 0, unitFrame = 0;
    float unitClock = 0.0f;
    /* Some FEATUREs are ground decals, not 3D models: their <ModelFile> is a
     * DDS (e.g. ART_DEF_FEATURE_FLOOD_PLAINS → FloodPlain_baseALL.dds, a
     * bRiverArt flat texture painted over the river-bank tile). The original
     * engine renders these as a flat textured quad on the plot, NOT a NIF —
     * feeding the DDS to NifModel.load() fails (LOAD_FAILED). Cache the
     * loaded texture per absolute DDS path; BGFX_INVALID_HANDLE = load
     * failed (negative cache so we don't retry every frame). */
    std::map<std::string, bgfx::TextureHandle> featureDecalCache;
    /* Per-plot 3D models for peak/hill — resolved once after artDb.load().
     * Retail BTS uses MiscArtInfo ART_PEAK_DECAL/ART_HILL_DECAL for the
     * flat ground texture and a NIF model (peak_mountaina/hills_grassa)
     * for the 3D silhouette. We render both. */
    std::string peakModelPath;
    std::string hillModelPath;
    /* Retail Civ4 paints these "decal" DDS on the ground for peak/hill
     * plots — they carry the snow-cap-on-top, rocky-edge-on-bottom look.
     * We bind them onto the peak/hill NIF as the diffuse texture (replacing
     * the NIF's default rocky-tile Mountain.dds) so the model's top reads
     * as a snowy summit. */
    bgfx::TextureHandle peakDecalTex = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle hillDecalTex = BGFX_INVALID_HANDLE;

    fprintf(stderr, "[engine] window up; bgfx=%s; imgui ready; world=%s\n",
            bgfx::getRendererName(bgfx::getRendererType()),
            worldReady ? "ok" : "FAILED");
    fprintf(stderr, "[engine] window system: %s\n", SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");

    int  mouse_x = 0, mouse_y = 0;
    uint8_t mouse_buttons = 0;
    float wheelTold = 0;                        /* turned, not yet passed on to a script */
    int  scroll = 0;
    int  wheel_delta = 0;          /* per-frame wheel delta, consumed by camera */
    int  input_char = -1;
    /* A click on the map, queued by the event loop for the in-game branch, which
     * has the camera. Left selects, or picks the target when a command waits for
     * one; right sends the selected units there. ModHost owns the selection and
     * sends it back with the interface (live_hud.h). */
    int  pendingPickX = -1, pendingPickY = -1;
    bool pendingPickRight = false;
    int  hudW = 0, hudH = 0;           /* interface size ModHost was last told */

    /* The retail camera (view_math.h): pan + zoom, and a pitch that follows the
     * zoom. Target is clamped to the map so the focus can't wander off it. */
    struct Camera {
        float targetX = 0.0f;
        float targetZ = 0.0f;
        float zoom    = cv4engine::kCameraDefault;  /* eye distance, in plots */
        bool  initialized = false;
    } cam;
    /* The farther the original's camera is, the more steeply it looks down (its code at
     * 0x42fae0): t = (distance - CAMERA_MIN_DISTANCE) / (first key of DF_GLOBE_TERRAIN -
     * CAMERA_MIN_DISTANCE), kept within 0..1, and the pitch is CAMERA_LOWER_PITCH +
     * (CAMERA_UPPER_PITCH - CAMERA_LOWER_PITCH) * t * t. With the game's 700, 6000, 28 and 90
     * that is the trace's 32.97 degrees at the start distance of 2200, and straight down
     * from 6000 on. */
    auto pitchAt = [](float zoomPlots) {
        const float t = std::max(0.0f, std::min(1.0f, (zoomPlots * cv4engine::kUnitsPerPlot - 700.0f) / (6000.0f - 700.0f)));
        return 28.0f + (90.0f - 28.0f) * t * t;
    };
    float camPitchDeg = cv4engine::kCameraPitchDeg;     /* of the picture being drawn */
    /* The far view (the original's globe view) begins where DF_GLOBE_TERRAIN is complete. */
    const float kFarView = 6400.0f / cv4engine::kUnitsPerPlot;
    /* Farther than that a world that goes round rolls up into a globe (view_math.h, Globe). */
    cv4engine::Globe globe;
    const bool globeAlways = getenv("CV4_ROUND") != nullptr;    /* for tests: any map rolls up, east to west */
    int farViewTold = -1;                               /* what ModHost was last told: 0, 1 */
    /* The scripts turn the view about the point looked at (CyCamera().SetBaseTurn, live_hud.h):
     * degrees, clockwise seen from above, 0 = looking north. The game's XML names no speed for
     * it, so the view follows within about 0.3 s. */
    float camTurn = 0.0f;                               /* as shown */
    const bool kCamTurnOn = true;                       /* false: the view always looks north */
    float camHeadSin = 0.0f, camHeadCos = 1.0f;         /* of the picture being drawn: 0, 1 looks north */
    /* The city screen looks at its city, and gives the view back when it closes. */
    Camera camBeforeCity, camOwn;
    /* The camera comes close to the player's own attacks, and goes back after. */
    enum { BattleNone, BattleIn, BattleOut, BattleLeft } battleCam = BattleNone;
    Camera camBeforeBattle;
    int battleHow = 0;
    float battleY = 0;                          /* raises the view to the fighters' ground */
    int cityViewX = -1, cityViewY = -1;
    float cityVp[16] = {};                      /* view * projection of this frame */
    struct BarHit { int owner, id; float x0, y0, x1, y1; };
    std::vector<BarHit> barHits;                /* name bars as last drawn */
    bool pendingPickTwice = false;
    bool camCenteredOnUnits = false;   /* one-time auto-center on the human's units */
    if (sceneHasCam) {
        cam.targetX = sceneCam[0]; cam.targetZ = sceneCam[1]; cam.zoom = sceneCam[2];
        camCenteredOnUnits = true;
    }
    if (camGiven && scenePath) {
        std::lock_guard<std::mutex> lk(g_state_mu);
        cam.targetX = -0.5f * g_map_width  + (camArgX + 0.5f);
        cam.targetZ = -0.5f * g_map_height + (camArgY + 0.5f);
        cam.zoom    = camArgDist / cv4engine::kUnitsPerPlot;
        camCenteredOnUnits = true;
    }
    int shotFrame = 0;                 /* frames drawn so far in --shot mode */
    int exitCode  = 0;

    /* Measured frame time. Everything time-based (animation, camera pan,
     * pulse/flow phases) previously assumed a fixed 1/60 s frame, which tied
     * game-speed to the display refresh rate (2.4x too fast on 144 Hz).
     * Clamped to 100 ms so hitches (first-frame asset loads) don't cause
     * catch-up jumps. */
    const uint64_t perfFreq   = SDL_GetPerformanceFrequency();
    uint64_t       perfLast   = SDL_GetPerformanceCounter();
    float          frameDt    = 1.0f / 60.0f;

    bool running = true;
    const char* leaving = "";                     /* why the loop ends, for the log */
    uint8_t mapHeld = 0;                /* buttons held since a press on the map, beside a screen */
    struct { bool on = false, ui = false; uint8_t button = 0; float x = 0, y = 0; } press;   /* a button that is down */
    /* More ways to move the view, as the original has them. Both buttons held on the
     * map drag it; the middle button and a click on a plot turn the view there. */
    bool  mapDrag = false, mouseSeen = false;
    float dragDX = 0, dragDY = 0;               /* pixels dragged, not yet applied */
    struct { bool on = false; float x = 0, y = 0; } middle;
    bool  centreOnSelection = false;
    struct { bool on = false; float x = 0, z = 0; } camGo;      /* where the view is gliding to */
    while (running) {
        {
            uint64_t now = SDL_GetPerformanceCounter();
            frameDt = (float)((double)(now - perfLast) / (double)perfFreq);
            perfLast = now;
            /* Every ten seconds: how smooth it is, and what the effects add. */
            {
                static float sum = 0, worst = 0; static int n = 0;
                sum += frameDt; worst = std::max(worst, frameDt); ++n;
                if (sum > 10.0f) {
                    const bgfx::Stats* st = bgfx::getStats();
                    const bgfx::Caps* caps = bgfx::getCaps();
                    fprintf(stderr, "[perf] %.0f frames/s, slowest %.0f ms, %u draws, %zu effects, %zu particles, %u of %u textures, %u + %u of %u meshes, %u of %u pictures drawn into\n",
                            n / sum, worst * 1000, st ? st->numDraw : 0u, effects.playing(), effects.particles(), st ? (unsigned)st->numTextures : 0u, caps->limits.maxTextures,
                            st ? (unsigned)st->numVertexBuffers : 0u, st ? (unsigned)st->numDynamicVertexBuffers : 0u, caps->limits.maxVertexBuffers,
                            st ? (unsigned)st->numFrameBuffers : 0u, caps->limits.maxFrameBuffers);
                    /* Past a limit new art is silently not drawn: say so once, it is not the art's fault. */
                    static bool warned = false;
                    if (st && !warned && (st->numTextures + 64 >= caps->limits.maxTextures || st->numVertexBuffers + 64 >= caps->limits.maxVertexBuffers
                                          || st->numFrameBuffers + 8 >= caps->limits.maxFrameBuffers)) {
                        warned = true;
                        fprintf(stderr, "[perf] WARNING: the renderer is almost out of room for art (see the counts above); new pictures and models may be missing\n");
                    }
                    sum = worst = 0; n = 0;
                }
            }
            if (frameDt > 0.1f) frameDt = 0.1f;
            if (frameDt < 0.0f || shotPath) frameDt = 0.0f;
        }
        SDL_Event e;
        input_char = -1;
        testInput.pump(W, H);
        if (testInput.wantQuit) { running = false; leaving = "the test asked for it"; }
        if (!testInput.shotTo.empty()) { cv4engine::shotRequest(testInput.shotTo.c_str()); testInput.shotTo.clear(); }
        if (testInput.recordLeft > 0 && SDL_GetTicks() >= testInput.recordNext) {
            char name[1100];
            snprintf(name, sizeof name, "%s/f%05d.png", testInput.recordTo.c_str(), testInput.recordAt++);
            cv4engine::shotRequest(name);
            testInput.recordNext = SDL_GetTicks() + (uint64_t)testInput.recordEvery;
            --testInput.recordLeft;
        }
        if (!testInput.hitsTo.empty()) {
            const std::string tmp = testInput.hitsTo + ".tmp";
            if (FILE* h = fopen(tmp.c_str(), "w")) {
                fputs(cv4engine::liveHudHitsText().c_str(), h);
                for (const BarHit& b : barHits) fprintf(h, "citybar\t%d:%d\t%.0f\t%.0f\t%.0f\t%.0f\t\n", b.owner, b.id, (double)b.x0, (double)b.y0, (double)b.x1, (double)b.y1);
                fclose(h); remove(testInput.hitsTo.c_str()); rename(tmp.c_str(), testInput.hitsTo.c_str());
            }
            testInput.hitsTo.clear();
        }
        if (!testInput.stateTo.empty()) {
            EngineState st; std::string status; int phase; int mw, mh;
            { std::lock_guard<std::mutex> lk(g_state_mu); st = g_engine_state; mw = g_map_width; mh = g_map_height; }
            { std::lock_guard<std::mutex> lk(g_action_mu); status = g_engine_status_from_host; phase = g_host_phase; }
            for (char& ch : status) if (ch == '"' || ch == '\\' || (unsigned char)ch < 32) ch = ' ';
            int cx = -1, cy = -1; const bool city = cv4engine::liveHudCity(cx, cy);
            const std::string tmp = testInput.stateTo + ".tmp";
            if (FILE* h = fopen(tmp.c_str(), "w")) {
                fprintf(h, "{\"state\": \"%s\", \"host_phase\": %d, \"host_status\": \"%s\", \"window\": [%d, %d], "
                           "\"map\": [%d, %d], \"camera\": {\"x\": %.3f, \"z\": %.3f, \"zoom\": %.3f}, "
                           "\"hud_ready\": %s, \"screen\": %s, \"popup\": %s, \"typing\": %s, \"mode\": %d, "
                           "\"selection\": %s, \"city\": %s, \"mouse\": [%d, %d], \"ticks\": %llu, \"pending\": %d}\n",
                        st == ENGINE_STATE_MENU ? "menu" : st == ENGINE_STATE_LOADING ? "loading" : st == ENGINE_STATE_IN_GAME ? "game" : "error",
                        phase, status.c_str(), W, H, mw, mh, cam.targetX, cam.targetZ, cam.zoom,
                        cv4engine::liveHudReady() ? "true" : "false", cv4engine::liveHudScreen() ? "true" : "false",
                        cv4engine::liveHudPopup() ? "true" : "false", cv4engine::liveHudTyping() ? "true" : "false",
                        cv4engine::liveHudMode(), cv4engine::liveHudHasSelection() ? "true" : "false", city ? "true" : "false",
                        mouse_x, mouse_y, (unsigned long long)SDL_GetTicks(), (int)testInput.lines.size());
                fclose(h); remove(testInput.stateTo.c_str()); rename(tmp.c_str(), testInput.stateTo.c_str());
            }
            testInput.stateTo.clear();
        }
        while (SDL_PollEvent(&e)) {
            if (testInput.on && (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                                 || e.type == SDL_EVENT_MOUSE_BUTTON_UP) && e.motion.which != TestInput::kMouse)
                continue;
            switch (e.type) {
            case SDL_EVENT_QUIT:
                running = false; leaving = "the window was closed"; break;
            case SDL_EVENT_WINDOW_RESIZED:
                W = e.window.data1; H = e.window.data2;
                bgfx::reset((uint32_t)W, (uint32_t)H, resetFlags());
                bgfx::setViewRect(0, 0, 0, (uint16_t)W, (uint16_t)H);
                break;
            case SDL_EVENT_KEY_DOWN:
                /* F6 produced no log line at all on its first trial, which
                 * cannot distinguish "SDL never delivered it" from "the
                 * window wasn't focused" from "something upstream grabbed
                 * the key". Log every key-down so the next trial answers
                 * that outright. Volume is negligible - we have no
                 * text-entry path on this window. */
                fprintf(stderr, "[engine] keydown key=0x%08x scancode=%d '%s'\n",
                        (unsigned)e.key.key, (int)e.key.scancode,
                        SDL_GetKeyName(e.key.key));
                if (cv4engine::liveHudTyping() && cv4engine::liveHudEditKey((unsigned)e.key.key, (e.key.mod & SDL_KMOD_CTRL) != 0)) {}
                else if (std::string act; (e.key.key == SDLK_ESCAPE || e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER)
                         && cv4engine::liveHudBoxKey(e.key.key != SDLK_ESCAPE, act)) {
                    if (!act.empty()) engine_post_action(act.c_str());
                }
                else if ((e.key.key == SDLK_ESCAPE || e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER)
                    && !cv4engine::liveHudScreen() && popup_key(e.key.key == SDLK_ESCAPE)) {
                }
                else if (cv4engine::FilmBox f; (e.key.key == SDLK_SPACE || e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER)
                         && cv4engine::liveHudScreen() && cv4engine::liveHudFilm(f) && f.full) {
                    const std::string act = cv4engine::liveHudFilmOver(f.serial);
                    if (!act.empty()) engine_post_action(act.c_str());
                }
                else if (e.key.key == SDLK_ESCAPE) {
                    if (cv4engine::liveHudScreen()) {
                        std::string act;
                        cv4engine::liveHudScreenClose(act);
                        if (!act.empty()) engine_post_action(act.c_str());
                    }
                    else if (cv4engine::liveHudMode() != 0)  engine_post_action("ui\tmode\t0");
                    else if (int cx, cy; cv4engine::liveHudCity(cx, cy)) engine_post_action("ui\tcity\t-1\t-1");
                    else if (cv4engine::liveHudHasSelection()) engine_post_action("ui\tselect\t-1\t-1");
                    else {
                        bool inGame;
                        { std::lock_guard<std::mutex> lk(g_state_mu); inGame = g_engine_state == ENGINE_STATE_IN_GAME; }
                        if (inGame) engine_post_action("ui\tmenu"); else if (cv4engine::menuEscape()) audio.play("AS2D_IF_SCREENBACK");
                    }
                }
                else if (int cx, cy; (e.key.key == SDLK_LEFT || e.key.key == SDLK_RIGHT)
                         && !cv4engine::liveHudScreen() && !cv4engine::liveHudPopup() && cv4engine::liveHudCity(cx, cy)) {
                    std::string act;
                    if (cv4engine::liveHudCityStep(e.key.key == SDLK_RIGHT ? 1 : -1, act)) engine_post_action(act.c_str());
                }
                else if (e.key.key == SDLK_O && (e.key.mod & SDL_KMOD_CTRL) && !cv4engine::liveHudScreen()
                         && !cv4engine::liveHudPopup())
                    engine_post_action("ui\toptions");
                else if (e.key.key == SDLK_W && (e.key.mod & SDL_KMOD_CTRL) && !e.key.repeat && !cv4engine::liveHudScreen()
                         && !cv4engine::liveHudPopup() && !cv4engine::liveHudTyping()) {
                    bool inGame;
                    { std::lock_guard<std::mutex> lk(g_state_mu); inGame = g_engine_state == ENGINE_STATE_IN_GAME; }
                    if (inGame) engine_post_action("ui\tworldbuilder");
                }
                /* The original's keys for saving and loading. */
                else if (((e.key.mod & SDL_KMOD_CTRL) && (e.key.key == SDLK_S || e.key.key == SDLK_L))
                         || ((e.key.mod & SDL_KMOD_SHIFT) && (e.key.key == SDLK_F5 || e.key.key == SDLK_F8))) {
                    bool inGame;
                    { std::lock_guard<std::mutex> lk(g_state_mu); inGame = g_engine_state == ENGINE_STATE_IN_GAME; }
                    if (inGame && !cv4engine::liveHudScreen() && !cv4engine::liveHudTyping())
                        engine_post_action(e.key.key == SDLK_S ? "ui\tsave" : e.key.key == SDLK_L ? "ui\tload"
                                         : e.key.key == SDLK_F5 ? "ui\tquicksave" : "ui\tquickload");
                }
                /* F12: save what is on screen, plus a .scene file that can
                 * redraw the same view later without the game. */
                else if (e.key.key == SDLK_F12) {
                    const char* base = SDL_GetBasePath();
                    std::string dir = std::string(base ? base : "") + "shots";
                    SDL_CreateDirectory(dir.c_str());
                    SDL_Time now = 0; SDL_DateTime dt = {};
                    SDL_GetCurrentTime(&now); SDL_TimeToDateTime(now, &dt, true);
                    char stem[64];
                    snprintf(stem, sizeof stem, "/%04d%02d%02d_%02d%02d%02d_%03d",
                             dt.year, dt.month, dt.day, dt.hour, dt.minute,
                             dt.second, dt.nanosecond / 1000000);
                    cv4engine::shotRequest((dir + stem + ".png").c_str());
                    if (testInput.on) fprintf(stderr, "[test] shot %s: view at %.2f %.2f, %.2f away\n", stem + 1, cam.targetX, cam.targetZ, cam.zoom);
                    bool haveMap;
                    { std::lock_guard<std::mutex> lk(g_state_mu); haveMap = !g_plots.empty(); }
                    if (haveMap) {
                        const float c[3] = { cam.targetX, cam.targetZ, cam.zoom };
                        std::string sp = dir + stem + ".scene";
                        fprintf(stderr, "[scene] %s %s\n",
                                scene_save(sp.c_str(), c) ? "saved" : "FAILED", sp.c_str());
                    }
                }
                /* For testing. Ctrl+Shift+F7: show the whole map, or only what the player knows. */
                else if (e.key.key == SDLK_F7 && (e.key.mod & SDL_KMOD_CTRL) && (e.key.mod & SDL_KMOD_SHIFT)) {
                    g_fog.enabled = !g_fog.enabled;
                    lastSnapshotSeq = 0;
                    fprintf(stderr, "[fog] %s\n", g_fog.enabled ? "on" : "off");
                }
                /* Ctrl+Shift+F6: flip TeamColor.bmp geometry between "paint it in the
                 * owner's colour" and "don't draw it", on the live scene.
                 * The apitrace evidence points at Skip, but only the screen
                 * can say whether units then lose parts they need. */
                else if (e.key.key == SDLK_F6 && (e.key.mod & SDL_KMOD_CTRL) && (e.key.mod & SDL_KMOD_SHIFT)) {
                    bool skip = cv4engine::NifModel::teamColorMode()
                                == cv4engine::NifModel::TeamColorMode::Skip;
                    cv4engine::NifModel::setTeamColorMode(
                        skip ? cv4engine::NifModel::TeamColorMode::Paint
                             : cv4engine::NifModel::TeamColorMode::Skip);
                    fprintf(stderr, "[nif] TeamColor geometry: %s\n",
                            skip ? "PAINTED in player colour" : "SKIPPED (not drawn)");
                }
                /* Every other key is the game's: orders, controls, the mod's own. */
                else if (!cv4engine::liveHudScreen() && !cv4engine::liveHudPopup() && !cv4engine::liveHudTyping()) {
                    const int key = gameKey(e.key.key);
                    bool inGame;
                    { std::lock_guard<std::mutex> lk(g_state_mu); inGame = g_engine_state == ENGINE_STATE_IN_GAME; }
                    /* The arrows move the map; with Ctrl or Shift they are the game's (the mod turns the view). */
                    const bool arrow = key == 100 || key == 102 || key == 103 || key == 105;
                    if (key && inGame && !e.key.repeat && (!arrow || (kCamTurnOn && (e.key.mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT)))))
                        engine_post_action(("ui\tkey\t" + std::to_string(key) + "\t" + std::to_string(mouse_x) + "\t"
                                            + std::to_string(mouse_y)).c_str());
                }
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (mapDrag && mouseSeen) { dragDX += e.motion.x - (float)mouse_x; dragDY += e.motion.y - (float)mouse_y; }
                mouse_x = (int)e.motion.x; mouse_y = (int)e.motion.y; mouseSeen = true;
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP: {
                uint8_t bit = (e.button.button == SDL_BUTTON_LEFT)   ? 0x01 :
                              (e.button.button == SDL_BUTTON_RIGHT)  ? 0x02 :
                              (e.button.button == SDL_BUTTON_MIDDLE) ? 0x04 : 0;
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) mouse_buttons |= bit;
                else                                     { mouse_buttons &= ~bit; mapHeld &= ~bit; }
                bool inGame;
                { std::lock_guard<std::mutex> lk(g_state_mu); inGame = g_engine_state == ENGINE_STATE_IN_GAME
                    || (g_engine_state == ENGINE_STATE_MENU && cv4engine::liveHudScreen()); }
                if ((mouse_buttons & 3) != 3) mapDrag = false;
                if (!inGame) { press.on = false; middle.on = false; break; }
                const bool left = e.button.button == SDL_BUTTON_LEFT;
                /* The middle button leaves the city screen, or turns the view to the
                 * selected unit (the original's own hints say so). */
                if (e.button.button == SDL_BUTTON_MIDDLE) {
                    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) { middle.on = true; middle.x = e.button.x; middle.y = e.button.y; break; }
                    const float mx = e.button.x - middle.x, my = e.button.y - middle.y;
                    if (!middle.on || mx * mx + my * my > 64.0f) { middle.on = false; break; }
                    middle.on = false;
                    if (cv4engine::liveHudScreen() || cv4engine::liveHudPopup() || cv4engine::liveHudBeside()) break;
                    if (int cx, cy; cv4engine::liveHudCity(cx, cy)) engine_post_action("ui\tcity\t-1\t-1");
                    else if (cv4engine::liveHudHasSelection()) centreOnSelection = true;
                    break;
                }
                if (!left && e.button.button != SDL_BUTTON_RIGHT) break;
                /* The second button goes down while the first is held on the map: the map
                 * is dragged, and neither button clicks. */
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && (mouse_buttons & 3) == 3 && press.on && !press.ui
                    && press.button != e.button.button && !cv4engine::liveHudScreen() && !cv4engine::liveHudPopup()) {
                    std::string t;
                    if (!cv4engine::liveHudClick(e.button.x, e.button.y, t)) { mapDrag = true; press.on = false; break; }
                }
                /* As in the original, a click counts when the button comes up again: a press
                 * that slides away does nothing, and units go where the right button is let go. */
                if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    std::string t;
                    press.on = true; press.button = e.button.button; press.x = e.button.x; press.y = e.button.y;
                    const bool popup  = cv4engine::liveHudPopup();
                    const bool screen = cv4engine::liveHudScreenPress(e.button.x, e.button.y, left);
                    const bool hud    = !screen && !popup && cv4engine::liveHudClick(e.button.x, e.button.y, t);
                    press.ui = screen || popup || hud;
                    /* What is held starts at once: painting beside a screen, the small map. */
                    if (!((!press.ui && cv4engine::liveHudBeside()) || (hud && left && t.compare(0, 8, "minimap\t") == 0))) break;
                    press.on = false;
                } else {
                    if (!press.on || press.button != e.button.button) break;
                    press.on = false;
                    const float dx = e.button.x - press.x, dy = e.button.y - press.y;
                    if (dx * dx + dy * dy > 64.0f) {
                        std::string t;
                        if (left || press.ui || cv4engine::liveHudScreen() || cv4engine::liveHudPopup()
                            || cv4engine::liveHudClick(e.button.x, e.button.y, t)) break;
                    }
                }
                if (std::string act; cv4engine::liveHudScreenClick(e.button.x, e.button.y, left, act)) {
                    if (!act.empty()) { engine_post_action(act.c_str()); audio.play("AS2D_IF_SELECT"); }
                    break;
                }
                std::string act;
                if (cv4engine::liveHudPopupClick(e.button.x, e.button.y, left, act)) {
                    if (!act.empty()) for (const std::string& t : cv4engine::liveHudPopupEdits()) engine_post_action(t.c_str());
                    if (!act.empty()) {
                        engine_post_action(act.c_str());
                        audio.play(cv4engine::liveHudPopupKept() ? "AS2D_IF_CHECKBOX" : "AS2D_IF_POPUPOK");
                    }
                    break;
                }
                if (cv4engine::liveHudClick(e.button.x, e.button.y, act)) {
                    float u = 0, v = 0;
                    if (!left) {
                        if (cv4engine::liveHudScripted() && act.compare(0, 4, "hud\t") == 0)
                            engine_post_action(("screen\trclick" + act.substr(3)).c_str());
                        break;
                    }
                    if (sscanf(act.c_str(), "minimap\t%f\t%f", &u, &v) == 2) {
                        int mw, mh;
                        { std::lock_guard<std::mutex> lk(g_state_mu); mw = g_map_width; mh = g_map_height; }
                        cam.targetX = -0.5f * mw + u * mw;
                        cam.targetZ = -0.5f * mh + (1.0f - v) * mh;   /* top = north */
                        audio.play("AS2D_IF_MINIMAPCLICK");
                    } else if (!act.empty()) { engine_post_action(act.c_str()); audio.play("AS2D_IF_SELECT"); }
                    break;
                }
                if (cv4engine::liveHudBeside()) {
                    pendingPickX = (int)e.button.x; pendingPickY = (int)e.button.y;
                    pendingPickTwice = false; pendingPickRight = !left;
                    mapHeld = left ? 1 : 2;
                    break;
                }
                if (!left && cv4engine::liveHudMode() != 0) { engine_post_action("ui\tmode\t0"); break; }
                if (int cx, cy; left && cv4engine::liveHudMode() == 0 && !cv4engine::liveHudCity(cx, cy)) {
                    /* The last bar drawn is the one on top. */
                    bool hit = false;
                    for (size_t i = barHits.size(); i-- > 0 && !hit; ) {
                        const BarHit& b = barHits[i];
                        hit = e.button.x >= b.x0 && e.button.x < b.x1 && e.button.y >= b.y0 && e.button.y < b.y1;
                        if (hit) {
                            const std::string open = "ui\tcity\t" + std::to_string(b.owner) + "\t" + std::to_string(b.id);
                            engine_post_action(open.c_str());
                        }
                    }
                    if (hit) break;
                }
                pendingPickX = (int)e.button.x; pendingPickY = (int)e.button.y;
                pendingPickTwice = left && e.button.clicks >= 2;
                pendingPickRight = !left;
                break;
            }
            case SDL_EVENT_TEXT_INPUT:
                cv4engine::liveHudType(e.text.text);
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                wheelTold += e.wheel.y;
                if (std::string act; cv4engine::liveHudWheel(e.wheel.y, (float)mouse_x, (float)mouse_y, act)) {
                    if (!act.empty()) engine_post_action(act.c_str());
                    break;
                }
                scroll += (int)e.wheel.y;
                wheel_delta += (int)e.wheel.y;
                break;
            default: break;
            }
        }

        /* Pull engine state snapshot under the IPC lock — drives renderer choice. */
        EngineState state;
        uint64_t mapSeq;
        uint16_t mapW, mapH;
        {
            std::lock_guard<std::mutex> lk(g_state_mu);
            state   = g_engine_state;
            mapSeq  = g_map_seq;
            mapW    = g_map_width;
            mapH    = g_map_height;
        }

        /* If we entered IN_GAME and a new MAP snapshot arrived, rebuild the world
         * mesh. Keyed off g_map_seq (not g_snapshot_seq): unit snapshots don't
         * change plot data and shouldn't trigger a rebuild. */
        if (worldReady && state == ENGINE_STATE_IN_GAME && mapSeq != lastSnapshotSeq) {
            if (artDbLoaded && (int)artDb.terrainCount() > cv4engine::kMaxTerrains) {
                const std::vector<int> had = groundLayers;      /* another map, or ground of a new kind */
                if (terrainLayers() != had) buildTerrain();
            }
            rebuildWorld();
            lastSnapshotSeq = mapSeq;
        }
        g_fog.update(frameDt);
        if (quitAt && SDL_GetTicks() > quitAt) { running = false; leaving = "the time given on the command line is up"; }
        if (camLent) { cam = camOwn; camLent = false; }

        bgfx::setViewClear(0, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH,
                           0x000000ff,
                           1.0f, 0);

        /* ── What draws a model, for the map and for the boxes of a screen ── Here, before the
         * states part: a mod's screen over the main menu (its Civilopedia) shows models too. */
        /* Texture search fallback paths used for every NIF load.
         * Many Civ4 NIFs reference bare filenames (e.g. "Trees_1024.dds",
         * "Mountain.dds") whose actual files live in a sibling dir,
         * Art/shared/, or Warlords' equivalent. Adding these as fallbacks
         * lets NifModel's loader resolve textures it would otherwise
         * silently drop (rendering geometry as untextured white blobs).
         *
         * Resolved once via artDb so each candidate path is verified
         * against the asset-root search chain. */
        static std::vector<std::string> nifTextureSearchDirs;
        if (nifTextureSearchDirs.empty()) {
            /* Common shared-asset dirs across mod / BTS / Warlords. The
             * loader walks these in order looking for any bare-filename
             * texture the NIF references but doesn't ship next to it. */
            const char* candidates[] = {
                "Art/shared", "Art/Shared",
                "Art/Terrain/Features/Peak", "Art/Terrain/Features/Hills",
                "Art/Terrain/Features/TreeLeafy", "Art/Terrain/Features/TreeSnowy",
                "Art/Terrain/Features/TreeJungle",
                "Art/Terrain/Features/new forest", "Art/Terrain/Features/liz jungle",
                "Art/Terrain/Features/Oasis", "Art/Terrain/Features/FloodPlain",
                "Art/Terrain/commontextures", "Art/commontextures",
            };
            for (const std::string& root : cv4engine::defaultAssetRoots()) {
                for (const char* sub : candidates) {
                    nifTextureSearchDirs.push_back(root + "/Assets/" + sub);
                }
            }
            fprintf(stderr, "[engine] nif texture search dirs: %zu paths\n",
                    nifTextureSearchDirs.size());
        }
        auto ensureModelByPath = [&](const std::string& path, float fScale,
                                     bgfx::TextureHandle overrideTex = BGFX_INVALID_HANDLE,
                                     const std::string& cacheKey = std::string(), bool unit = false)
            -> cv4engine::NifModel* {
            if (path.empty()) return nullptr;
            const std::string& key = cacheKey.empty() ? path : cacheKey;
            /* Cache check first — also serves as a negative cache for
             * paths we've already determined aren't loadable (entry
             * value = nullptr). Without this we'd retry every failing
             * path on every frame of the per-plot dispatch. */
            auto it = nifCache.find(key);
            if (it != nifCache.end()) return it->second.get();

            /* Civ4 sometimes puts a DDS in <ModelFile> for features
             * that render as a flat texture overlay rather than a 3D
             * mesh (Floodplain, certain ice/oasis variants). Skip NIF
             * loading silently for those — the engine will need a
             * dedicated overlay path eventually, but for now just
             * cache the negative result. */
            auto endsWith = [](const std::string& s, const char* suf) {
                size_t n = strlen(suf), m = s.size();
                if (m < n) return false;
                for (size_t i = 0; i < n; ++i) {
                    char a = s[m - n + i]; if (a >= 'A' && a <= 'Z') a += 32;
                    char b = suf[i];        if (b >= 'A' && b <= 'Z') b += 32;
                    if (a != b) return false;
                }
                return true;
            };
            if (endsWith(path, ".dds")) {
                nifCache.emplace(key, nullptr);
                return nullptr;
            }

            auto m = std::make_unique<cv4engine::NifModel>();
            m->setUpAxis(true);
            m->setKeepAnimated(key.compare(0, 5, "land:") == 0);
            m->setEffectsApart(unit);     /* its glows: by the effect player, see fxOf() */
            {   /* Forests and the like: single trees can be cut. */
                std::string low = path;
                for (char& ch : low) { if (ch >= 'A' && ch <= 'Z') ch += 32; if (ch == '\\') ch = '/'; }
                m->setTrees(low.find("terrain/features/") != std::string::npos);
            }
            /* Map NIF-space (180 units per plot) into world-space (1.0 per
             * plot). fScale comes from the art-def XML. */
            m->setScale(fScale / cv4engine::kUnitsPerPlot);
            /* Common fallback dirs (Art/shared, Features/* subdirs).
             * Lets the NIF loader resolve "Trees_1024.dds" / "Mountain.dds"
             * etc. whose files live outside the NIF's own directory. */
            for (const std::string& d : nifTextureSearchDirs)
                m->addTextureSearchDir(d);
            /* Final fallback: global filename index across all asset roots
             * + FPK archives. Matches retail Civ4's texture lookup behaviour. */
            m->setTextureFinder([&artDb, path](const std::string& name) {
                return artDb.findTexture(name, path);
            });
            try {
                if (!m->load(path.c_str())) {
                    fprintf(stderr, "[engine] NIF load failed: %s\n", path.c_str());
                    nifCache.emplace(key, nullptr);  /* negative cache */
                    return nullptr;
                }
            } catch (...) {
                fprintf(stderr, "[engine] NIF load threw on %s\n", path.c_str());
                nifCache.emplace(key, nullptr);  /* negative cache */
                return nullptr;
            }
            fprintf(stderr, "[engine] cached NIF: %s (%.2f plots across, fScale %.3f)\n",
                    path.c_str(), m->extent(), fScale);
            /* Apply diffuse texture override AFTER load, so the model's
             * submeshes are bound to the snow-capped decal instead of
             * Mountain.dds. Only the texture binding changes; the NIF's
             * own loaded textures stay in m->leafTexture and get freed
             * with the model. */
            if (bgfx::isValid(overrideTex)) m->overrideDiffuseTexture(overrideTex);
            cv4engine::NifModel* raw = m.get();
            nifCache.emplace(key, std::move(m));
            return raw;
        };
        /* Something on the land in the state its tile is in: a mine's cart runs
         * and its chimney smokes only while a city works it. Two copies half a
         * step apart, so that neighbours do not move as one. */
        auto ensureLandModel = [&](const std::string& path, const std::string& kfm, float fScale,
                                   const std::string& name, int state, int plot) -> cv4engine::NifModel* {
            if (path.empty()) return nullptr;
            const int phase = (int)((uint32_t)plot * 2654435761u >> 31);
            const std::string key = "land:" + name + "#" + std::to_string(state) + "#" + std::to_string(phase);
            auto cached = nifCache.find(key);
            if (cached != nifCache.end()) return cached->second.get();
            cv4engine::NifModel* m = ensureModelByPath(path, fScale, BGFX_INVALID_HANDLE, key);
            if (!m) return nullptr;
            const std::string kf = artDb.landClip(kfm, state);
            if (kf.empty()) { m->playSurfaces(""); return m; }
            const bool ok = m->loadAnimation(kf.c_str(), /*isRest=*/false);
            fprintf(stderr, "[land] %s: %s, %.1f s\n", kf.c_str(), ok ? "loaded" : "no movement", m->clipLength(-1));
            m->playSurfaces(kf.c_str());
            m->update(0.37f * m->clipLength(-1) * phase);
            return m;
        };
        /* Resolve a unit's looping idle .kf from its .kfm path. The KFM
         * (e.g. .../Warrior_Asian/warrior.kfm) lists KF files co-located in
         * the same dir; the standing idle is "<stem>_md_idle.kf" (FfH/BTS
         * naming) or "<stem>_idle.kf". niflib's KFM parser is broken on
         * Civ4 KFM 2.0.0.0b so we resolve by convention rather than parsing the manifest.
         * Searched in the KFM dir AND the NIF dir (variant layouts). */
        auto resolveUnitKf = [&](const std::string& kfmPath,
                                 const std::string& nifPath,
                                 const std::vector<const char*>& suffixes) -> std::string {
            auto lower = [](std::string s) {
                for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
                return s;
            };
            /* Reduce an absolute resolved path back to its asset-relative
             * form ("Art/Units/.../X.kfm") so artDb.resolve() can re-resolve
             * sibling KFs through the SAME loose-file + FPK chain. This is
             * essential for FPK-packed units: only the NIF/KFM were
             * extracted to _fpk_cache, so the idle KF must be pulled from
             * the archive (on-disk checks next to the KFM would miss). FPK
             * keys are matched case-insensitively, so lowercasing is safe. */
            auto toRel = [](const std::string& a) { return cv4engine::assetRelative(a); };
            /* Collect (dir, stem) pairs in asset-relative form. */
            std::vector<std::pair<std::string, std::string>> ds;
            const std::string srcs[2] = { kfmPath, nifPath };
            for (const std::string& abs : srcs) {
                if (abs.empty()) continue;
                std::string rel = toRel(abs);
                if (rel.empty()) continue;
                size_t s = rel.find_last_of('/');
                std::string dir  = (s == std::string::npos) ? std::string() : rel.substr(0, s);
                std::string base = (s == std::string::npos) ? rel : rel.substr(s + 1);
                size_t d = base.find_last_of('.');
                std::string stem = (d == std::string::npos) ? base : base.substr(0, d);
                if (!stem.empty()) ds.push_back(std::make_pair(dir, stem));
            }
            for (const char* sfx : suffixes)
                for (auto& p : ds) {
                    std::string cand = p.first + "/" + lower(p.second) + sfx;
                    std::string abs = artDb.resolve(cand);
                    if (!abs.empty()) return abs;
                }
            return std::string();
        };
        /* Load a unit's NIF and, on first load, its idle animation so it
         * stands in the proper pose and animates (the render loop ticks
         * update() on every cached model). Units of the same type share one
         * cached model — KF loads once. */
        /* `phase`: figures that share a model but must not move in step. */
        auto ensureUnitModel = [&](const cv4engine::ArtInfo* ai, int phase = 0)
            -> cv4engine::NifModel* {
            if (!ai) return nullptr;
            /* Units render from <SHADERNIF> when present.
             *
             * Civ4 ships each unit twice. Same .dds skins in both, but:
             *   Warrior.nif     -> warrior_128.dds + TeamColor.bmp
             *   Warrior_fx.nif  -> warrior_128.dds only
             * The base NIF is the fixed-function path, where the BODY
             * submesh's only texture is the TeamColor placeholder and the
             * hardware paints it in the player colour. The _FX variant is
             * the shader path and carries the real skin on the body with
             * no placeholder at all. Verified across every unit shipping
             * both: base has TeamColor, _FX never does.
             *
             * So _FX is what we want - it is the one that looks like the
             * unit. Rendering the base NIF instead is what made every unit
             * a flat silhouette in its team colour.
             *
             * (The frozen effect that _FX was blamed for earlier was
             * actually the Sheaim Engineer's GE_plans billboard, authored
             * at material alpha 0 and drawn opaque because we forced
             * vertex alpha to 255. That is fixed independently in
             * nif_model, so _FX is safe to use.) */
            const std::string& path = !ai->shaderNif.empty() ? ai->shaderNif : ai->nif;
            if (path.empty()) return nullptr;
            const std::string key = ai->typeName + "#" + std::to_string(phase);
            auto cached = nifCache.find(key);
            if (cached != nifCache.end()) return cached->second.get();
            cv4engine::NifModel* m = ensureModelByPath(path, ai->fScale, BGFX_INVALID_HANDLE, key, true);
            if (m && !ai->kfm.empty()) {
                std::string idle = resolveUnitKf(ai->kfm, path, {"_md_idle.kf", "_idle.kf"});
                if (idle.empty()) idle = artDb.unitClip(ai->kfm, cv4engine::ClipIdle, 0);
                if (!idle.empty()) {
                    bool ok = m->loadAnimation(idle.c_str(), /*isRest=*/false);
                    fprintf(stderr, "[unit] idle KF %s for %s: %s\n",
                            ok ? "loaded" : "FAILED",
                            ai->typeName.c_str(), idle.c_str());
                    /* Rest base — fills bones the (often sparse) idle leaves
                     * at T-pose, notably arms. Layered UNDER the idle at
                     * t=0, so it only affects bones the idle doesn't animate.
                     * Prefer
                     * an arms-down full-body clip: FoundCity (settlers/
                     * workers), else a standing Fidget / Fortify-idle. */
                    if (ok) {
                        std::vector<const char*> restSfx = {
                            "_md_foundcity.kf", "_md_fidget.kf",
                            "_md_fortify_idle.kf", "_md_fortifyb_idle.kf",
                            "_md_fortifya_idle.kf",
                        };
                        std::string rest = resolveUnitKf(ai->kfm, path, restSfx);
                        if (!rest.empty() && rest != idle) {
                            bool rok = m->loadAnimation(rest.c_str(), /*isRest=*/true);
                            fprintf(stderr, "[unit]   rest base %s for %s: %s\n",
                                    rok ? "loaded" : "FAILED",
                                    ai->typeName.c_str(), rest.c_str());
                        }
                    }
                } else {
                    fprintf(stderr, "[unit] no idle KF resolved for %s (kfm=%s)\n",
                            ai->typeName.c_str(), ai->kfm.c_str());
                }
                m->update(1.37f * phase);
            }
            return m;
        };
        struct GV { float x, y, z; float nx, ny, nz; uint32_t abgr; float u, v; };
        auto fxOf = [&](cv4engine::NifModel* m, const std::string& nif, bool fixture) -> ModelFx& {
            auto it = modelFx.find(m);
            if (it != modelFx.end()) return it->second;
            ModelFx& fx = modelFx[m];
            std::vector<std::string> names;
            auto index = [&](const std::string& n) {
                for (size_t i = 0; i < names.size(); ++i) if (names[i] == n) return (int)i;
                names.push_back(n); return (int)names.size() - 1; };
            auto own = std::make_unique<ModelFx::Item>();
            own->art.nif = nif;
            own->art.own = true; own->art.particles = fixture;
            if (fixture) own->art.gate = m->surfaceClip();
            if (const auto* nodes = effects.nodesOf(own->art)) {
                for (const auto& n : *nodes) own->nodes.push_back(index(n));
                fx.items.push_back(std::move(own));
            }
            for (const auto& a : m->attached()) {
                const cv4engine::EffectArt* art = artDb.attachable(a.type);
                if (!art) { fprintf(stderr, "[fx] %s carries %s, which the mod lacks\n", nif.c_str(), a.type.c_str()); continue; }
                auto it2 = std::make_unique<ModelFx::Item>();
                it2->art = *art;
                it2->nodes.push_back(index(a.node));
                it2->damage = a.type.find("DAMAGE") != std::string::npos;
                fx.items.push_back(std::move(it2));
            }
            m->watch(names);
            return fx;
        };
        /* Fires, smoke and steam of something that stands on the map. `w` is the
         * matrix it is drawn with; `ground`: the shader lifts it onto the land. */
        auto heard = [&](const std::string& script, int chance, float x, float z) {
            if (cv4engine::liveHudScreen() || (chance < 100 && rand() % 100 >= chance)) return;
            const float K = cv4engine::kUnitsPerPlot;
            audio.play(snd.step(script, x, z), cv4engine::Audio::Point{ x * K, worldRenderer.height().at(x, z) * K, z * K });
        };
        auto holdFixture = [&](cv4engine::NifModel* m, const std::string& nif, const std::string& key,
                               const float* w, bool ground, cv4engine::Effects* into = nullptr, bool unit = false) {
            cv4engine::Effects& fxTo = into ? *into : effects;
            if (nif.empty()) return;
            for (const auto& n : m->due()) {
                float p[3], ax[3][3];
                if (n.sound()) { if (!into) heard(n.effect, n.chance, w[12], w[14]); continue; }
                if (!m->nodePlace(n.node, p, ax)) continue;
                cv4engine::EffectPlace e;
                e.x = p[0]*w[0] + p[1]*w[4] + p[2]*w[8]  + w[12];
                e.y = p[0]*w[1] + p[1]*w[5] + p[2]*w[9]  + w[13];
                e.z = p[0]*w[2] + p[1]*w[6] + p[2]*w[10] + w[14];
                if (ground) e.y += worldRenderer.height().at(e.x, e.z);
                fxTo.play(n.effect, e);
            }
            const ModelFx& fx = fxOf(m, nif, !unit);
            if (fx.items.empty()) return;
            const auto& nodes = m->watched();
            const float K = cv4engine::kUnitsPerPlot;
            for (size_t i = 0; i < fx.items.size(); ++i) {
                const ModelFx::Item& it = *fx.items[i];
                if (unit && it.damage) continue;
                std::vector<cv4engine::EffectPlace> at(it.nodes.size());
                std::vector<const cv4engine::EffectPlace*> to(it.nodes.size(), nullptr);
                for (size_t k = 0; k < it.nodes.size(); ++k) {
                    const size_t n = (size_t)it.nodes[k];
                    if (n >= nodes.size() || !nodes[n].ok) continue;
                    const float* q = nodes[n].pos;
                    cv4engine::EffectPlace& e = at[k];
                    e.x = q[0]*w[0] + q[1]*w[4] + q[2]*w[8]  + w[12];
                    e.y = q[0]*w[1] + q[1]*w[5] + q[2]*w[9]  + w[13];
                    e.z = q[0]*w[2] + q[1]*w[6] + q[2]*w[10] + w[14];
                    if (ground) e.y += worldRenderer.height().at(e.x, e.z);
                    for (int r = 0; r < 3; ++r) {
                        const float* a = nodes[n].axis[r];           /* east, north, up */
                        e.axis[r][0] = (a[0]*w[0] + a[2]*w[4] + a[1]*w[8])  * K;
                        e.axis[r][2] = (a[0]*w[1] + a[2]*w[5] + a[1]*w[9])  * K;
                        e.axis[r][1] = (a[0]*w[2] + a[2]*w[6] + a[1]*w[10]) * K;
                    }
                    to[k] = &e;
                }
                if (it.art.own) {
                    /* Where the model's own origin is, with its size and turn: what is not
                     * placed by a node of its own hangs there (art define's fScale included). */
                    cv4engine::EffectPlace root; root.x = w[12]; root.z = w[14];
                    root.y = w[13] + m->yShift() * w[5] + (ground ? worldRenderer.height().at(root.x, root.z) : 0.0f);
                    const float ms = m->scale() * K;
                    for (int r = 0; r < 3; ++r) {                    /* east, north, up */
                        const int c = r == 0 ? 0 : r == 1 ? 8 : 4;
                        root.axis[r][0] = w[c] * ms; root.axis[r][2] = w[c + 1] * ms; root.axis[r][1] = w[c + 2] * ms;
                    }
                    fxTo.hold(key + "#" + std::to_string(i), it.art, root, &to);
                } else if (!to.empty() && to[0]) fxTo.hold(key + "#" + std::to_string(i), it.art, *to[0]);
            }
        };
        using cv4engine::NifModel;
        /* Owner paint: a 1x1 colour for skins, colours + emblem for flags. */
        struct Paint {
            bgfx::TextureHandle team = BGFX_INVALID_HANDLE;
            NifModel::Ground ground;
        };
        static std::map<int, Paint> paints;
        /* A new game in the same session, or a colour changed in the game: the
         * paint of the snapshot before belongs to other players. */
        static unsigned paintsSeq = 0;
        if (paintsSeq != g_player_colors_seq.load()) {
            paintsSeq = g_player_colors_seq.load();
            for (auto& kv : paints) {
                if (bgfx::isValid(kv.second.team)) bgfx::destroy(kv.second.team);
                if (bgfx::isValid(kv.second.ground.emblem)) bgfx::destroy(kv.second.ground.emblem);
            }
            paints.clear();
        }
        auto paintFor = [&](int owner) -> const Paint& {
            static const Paint plain = [] { Paint p; p.ground.light = NifModel::LightUnit; p.ground.fog = false; return p; }();
            if (owner < 0 || (size_t)owner >= g_player_colors.size()) return plain;
            const cv4_player_color& pc = g_player_colors[(size_t)owner];
            if (!pc.valid) return plain;
            auto it = paints.find(owner);
            if (it != paints.end()) return it->second;
            Paint p = plain;
            const bgfx::Memory* mem = bgfx::alloc(4);
            mem->data[0] = pc.primaryB; mem->data[1] = pc.primaryG;   /* BGRA8 */
            mem->data[2] = pc.primaryR; mem->data[3] = 255;
            p.team = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::BGRA8,
                BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP, mem);
            const uint8_t c[6] = { pc.primaryR, pc.primaryG, pc.primaryB,
                                   pc.secondaryR, pc.secondaryG, pc.secondaryB };
            for (int k = 0; k < 3; ++k) {
                p.ground.primary[k]   = c[k] / 255.0f;
                p.ground.secondary[k] = c[3 + k] / 255.0f;
            }
            const std::string rel(pc.flagDecal, strnlen(pc.flagDecal, sizeof pc.flagDecal));
            std::string path = artDb.resolve(rel);
            uint32_t tw = 0, th = 0;
            if (!path.empty()) p.ground.emblem = load_texture_from_file(path.c_str(), &tw, &th);
            fprintf(stderr, "[team] owner %d colours (%u,%u,%u)/(%u,%u,%u) emblem '%s' %s\n",
                    owner, c[0], c[1], c[2], c[3], c[4], c[5], rel.c_str(),
                    bgfx::isValid(p.ground.emblem) ? "loaded" : "MISSING");
            return paints.emplace(owner, p).first->second;
        };

        static cv4engine::ArtInfo flagArt;
        if (flagArt.typeName.empty()) {
            flagArt.typeName = "ART_UNITGROUP_FLAG_ANCIENT";
            flagArt.nif = artDb.resolve("Art/Units/Flags/Ancient_Flag.nif");
            flagArt.kfm = artDb.resolve("Art/Units/Flags/Ancient_Flag.kfm");
            flagArt.fScale = 1.0f;
        }
        auto unitNif = [](const cv4engine::ArtInfo* ai) -> const std::string& { return !ai->shaderNif.empty() ? ai->shaderNif : ai->nif; };
        /* ── Models in the interface ── One figure or building seen from the
         * front and slightly above, sized so that the ball round it fills the
         * box (measured on retail screenshots: a warrior is 103 of 132 px). */
        auto drawModelBoxes = [&](const std::vector<cv4_unit_snap>& units, const std::vector<std::string>& unitStrings) {
            auto stringAt = [&](int i) -> const std::string& {
                static const std::string none;
                return i >= 0 && (size_t)i < unitStrings.size() ? unitStrings[(size_t)i] : none;
            };
            ++modelPictureFrame;
            cv4engine::liveHudModelProgram(nifProg, nifTexSampler);
            uint16_t viewId = 0;
            if (!scenePath || shotHud) for (const cv4engine::ModelBox& b : cv4engine::liveHudModelBoxes(W, H)) {
                if (b.kind == "plot") continue;
                if (++viewId > 12) break;
                if (b.kind == "scene") {            /* a religion is founded */
                    auto& pic = modelPictures[b.key];
                    if (!pic) {
                        pic = std::make_unique<ModelPicture>();
                        const std::string file = artDb.resolve(b.type);
                        pic->scene = std::make_unique<cv4engine::ReligionScene>();
                        if (file.empty() || !pic->scene->load(file, fxTexture)) {
                            fprintf(stderr, "[scene] cannot show %s\n", b.type.c_str());
                            pic->scene.reset();
                        }
                    } else pic->time += std::min(frameDt, 0.1f);
                    pic->seen = modelPictureFrame;
                    if (!pic->scene) continue;
                    if (!bgfx::isValid(pic->fb)) {
                        const uint64_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
                        bgfx::TextureHandle t[2] = {
                            bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT_MSAA_X4 | clamp),
                            bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT_MSAA_X4 | BGFX_TEXTURE_RT_WRITE_ONLY) };
                        pic->fb = bgfx::createFrameBuffer(2, t, true);
                        pic->fx = std::make_unique<cv4engine::Effects>();
                        pic->fx->init([&](const std::string& type) { return artDb.effect(type); }, fxTexture);
                        cv4engine::liveHudModelPicture(b.key, bgfx::getTexture(pic->fb, 0));
                    }
                    float sv[16], sp[16];
                    pic->scene->camera(pic->time, (float)b.w / b.h, sv, sp);
                    bgfx::setViewFrameBuffer(viewId, pic->fb);
                    bgfx::setViewRect(viewId, 0, 0, (uint16_t)b.w, (uint16_t)b.h);
                    bgfx::setViewClear(viewId, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
                    bgfx::setViewTransform(viewId, sv, sp);
                    bgfx::touch(viewId);
                    bgfx::setViewMode(viewId, bgfx::ViewMode::Sequential);       /* the flame after the wall */
                    pic->scene->draw(viewId);
                    /* The candle's flame: the file's own particles. */
                    NifModel::setView(viewId, true);
                    pic->scene->flame(*pic->fx);
                    pic->fx->update(frameDt);
                    pic->fx->draw(nifProg, nifTexSampler, sv);
                    NifModel::setView(0, false);
                    continue;
                }
                NifModel* m = nullptr; std::string nif; int owner = 0; bool isUnit = false;
                const cv4engine::ArtInfo* ai = nullptr;
                if (b.kind == "flag") { owner = b.index; ai = &flagArt; isUnit = true; }
                else if (b.kind == "sel") {
                    int o = -1, id = -1; sscanf(b.type.c_str(), "%d:%d", &o, &id);
                    for (const cv4_unit_snap& u : units)
                        if (u.owner == o && u.unitId == id && u.numFigures > 0) { ai = artDb.unitArt(stringAt(u.figure[0])); owner = o; break; }
                    isUnit = true;
                } else if (b.kind == "unit") { ai = artDb.unitOfType(b.type); isUnit = true; }
                else if (b.kind == "improvement") ai = artDb.improvement(b.index);
                else if (b.kind == "bonus")       ai = artDb.bonus(b.index);
                else if (b.kind == "leader") {
                    /* The version for plain drawing, and its calm clip. */
                    static std::map<std::string, std::pair<std::string, cv4engine::NifModel*>> heads;
                    auto at = heads.find(b.type);
                    if (at == heads.end()) {
                        std::string base = b.type.substr(0, b.type.size() - 4);
                        const size_t ns = base.size() > 9 ? base.size() - 9 : 0;
                        if (base.compare(ns, 9, "_noshader") == 0) base.resize(ns);
                        std::string file = artDb.resolve(base + "_noshader.nif");
                        if (file.empty()) file = artDb.resolve(b.type);
                        NifModel* head = file.empty() ? nullptr : ensureModelByPath(file, 1.0f, BGFX_INVALID_HANDLE, "head:" + b.type);
                        const std::string kf = artDb.resolve(base + "_idle_02_pleased.kf");
                        if (head) head->bodiesHide();
                        if (head && !kf.empty()) { head->loadAnimation(kf.c_str(), false); head->playSurfaces(kf.c_str()); }
                        at = heads.emplace(b.type, std::make_pair(file, head)).first;
                    }
                    nif = at->second.first; m = at->second.second;
                }
                else if (b.kind == "building") {
                    if (const auto* a = artDb.building(b.type)) { nif = a->nif; m = ensureModelByPath(a->nif, a->fScale); }
                }
                else if (b.kind == "model") {       /* a file a script names (addModelGraphicGFC) */
                    nif = artDb.resolve(b.type); if (!nif.empty()) m = ensureModelByPath(nif, 1.0f);
                }
                if (ai && isUnit) { m = ensureUnitModel(ai); nif = unitNif(ai); }
                else if (ai) {
                    nif = !ai->shaderNif.empty() ? ai->shaderNif : ai->nif;
                    m = ensureLandModel(nif, ai->kfm, ai->fScale, "box:" + ai->typeName,
                                        b.kind == "bonus" ? cv4engine::ArtDb::LandWild : cv4engine::ArtDb::LandWorked, 0);
                }
                auto& pic = modelPictures[b.key];
                if (!pic) {
                    pic = std::make_unique<ModelPicture>();
                    fprintf(stderr, "[box] %s: %s\n", b.key.c_str(), m && m->hasGeom() ? nif.c_str() : "NO MODEL");
                }
                pic->seen = modelPictureFrame;
                if (!m || !m->hasGeom()) continue;
                if (!bgfx::isValid(pic->fb)) {
                    const uint64_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
                    bgfx::TextureHandle t[2] = {
                        bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT_MSAA_X4 | clamp),
                        bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT_MSAA_X4 | BGFX_TEXTURE_RT_WRITE_ONLY) };
                    pic->fb = bgfx::createFrameBuffer(2, t, true);
                    pic->fx = std::make_unique<cv4engine::Effects>();
                    pic->fx->init([&](const std::string& type) { return artDb.effect(type); }, fxTexture);
                    cv4engine::liveHudModelPicture(b.key, bgfx::getTexture(pic->fb, 0));
                }
                /* Its pose is right from the second frame on; then the size stays. */
                if (pic->frames++ < 3) {
                    float lo[3], hi[3];
                    if (m->bounds(lo, hi, !isUnit, b.kind != "bonus" && b.kind != "improvement")) {
                        if (getenv("CV4_LAND_AUDIT")) fprintf(stderr, "[box] %s from %.3f %.3f %.3f to %.3f %.3f %.3f\n", b.key.c_str(), lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]);
                        /* Posts and foundations stand in the ground, as on the map. */
                        pic->sunk = b.kind == "improvement" && lo[1] < m->yShift() - 0.02f * (hi[0] - lo[0]) && hi[1] > m->yShift();
                        pic->floor = m->yShift();
                        if (pic->sunk) lo[1] = pic->floor;
                        /* A whale has shapes on the sea floor, far below it. */
                        if (b.kind == "bonus" && lo[1] > 0.1f) { pic->sunk = true; pic->floor = lo[1] - 0.1f; }
                        float d = 0;
                        for (int k = 0; k < 3; ++k) { pic->mid[k] = 0.5f * (lo[k] + hi[k]); d += (hi[k] - lo[k]) * (hi[k] - lo[k]); }
                        pic->radius = 0.5f * sqrtf(d);
                        pic->wide = hi[0] - lo[0]; pic->top = hi[1];
                        if (b.kind == "leader") {     /* head and shoulders */
                            pic->mid[1] = hi[1] - 0.27f * (hi[1] - lo[1]);
                            pic->radius = 0.30f * (hi[1] - lo[1]);
                        }
                    }
                }
                if (pic->radius < 1e-5f) continue;
                const float D2R = cv4engine::kPi / 180.0f, fov = 30.0f * D2R;
                const float size = b.scale / pic->radius;                       /* the ball's radius becomes `scale` */
                const float c = cosf(-b.turn * D2R) * size, s = sinf(-b.turn * D2R) * size;
                float w[16] = { c, 0, -s, 0,  0, size, 0, 0,  s, 0, c, 0,  0, 0, 0, 1 };
                for (int k = 0; k < 3; ++k)
                    w[12 + k] = -(pic->mid[0] * w[k] + pic->mid[1] * w[4 + k] + pic->mid[2] * w[8 + k]);
                const float narrow = std::min(1.0f, (float)b.w / b.h);
                const float far1 = 1.0f / sinf(atanf(tanf(0.5f * fov) * narrow)), tilt = -b.tilt * D2R;
                float bv[16], bp[16];
                bx::mtxLookAt(bv, bx::Vec3(0.0f, far1 * sinf(tilt), -far1 * cosf(tilt)), bx::Vec3(0.0f, 0.0f, 0.0f), bx::Vec3(0.0f, 1.0f, 0.0f));
                bx::mtxProj(bp, 30.0f, (float)b.w / b.h, 0.1f, far1 + 20.0f, bgfx::getCaps()->homogeneousDepth);
                if (b.kind == "leader" && m->eye().ok) {
                    /* As the artist framed it. */
                    const NifModel::Eye& e = m->eye();
                    bx::mtxIdentity(w);
                    bx::mtxLookAt(bv, bx::Vec3(e.at[0], e.at[1], e.at[2]), bx::Vec3(e.to[0], e.to[1], e.to[2]), bx::Vec3(e.up[0], e.up[1], e.up[2]));
                    bx::mtxProj(bp, 2 * atanf(e.half) / D2R, (float)b.w / b.h, 0.01f, 50.0f, bgfx::getCaps()->homogeneousDepth);
                }
                if (b.kind == "flag") {
                    /* Seen flat from the front. In the original the crossbar is 61.7
                     * of the box's 68 wide and the pole's tip 14 below its top. */
                    bx::mtxIdentity(w);
                    const float across = pic->wide * 68.0f / 61.7f, down = across * b.h / b.w;
                    const float up = pic->top + across * 14.0f / 68.0f;
                    bx::mtxLookAt(bv, bx::Vec3(pic->mid[0], 0.0f, pic->mid[2] - 10.0f), bx::Vec3(pic->mid[0], 0.0f, pic->mid[2]), bx::Vec3(0.0f, 1.0f, 0.0f));
                    bx::mtxOrtho(bp, -0.5f * across, 0.5f * across, up - down, up, 0.1f, 20.0f, 0.0f, bgfx::getCaps()->homogeneousDepth);
                }
                bgfx::setViewMode(viewId, bgfx::ViewMode::Default);
                bgfx::setViewFrameBuffer(viewId, pic->fb);
                bgfx::setViewRect(viewId, 0, 0, (uint16_t)b.w, (uint16_t)b.h);
                bgfx::setViewClear(viewId, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x00000000, 1.0f, 0);
                bgfx::setViewTransform(viewId, bv, bp);
                bgfx::touch(viewId);
                NifModel::setView(viewId, true);
                NifModel::Ground sun; sun.fog = false;
                Paint paint = paintFor(owner);
                if (b.kind == "flag") paint.ground.light = NifModel::LightNone;      /* as on the map */
                if (pic->sunk) {        /* unseen ground, drawn before everything else */
                    const bgfx::VertexLayout& nl = NifModel::vertexLayout();
                    if (bgfx::getAvailTransientVertexBuffer(6, nl) == 6) {
                        bgfx::TransientVertexBuffer tvb; bgfx::allocTransientVertexBuffer(&tvb, 6, nl);
                        const float e = 20 * pic->radius, y = pic->floor - 0.02f * pic->radius;
                        const float q[6][2] = { {-e,-e}, {e,-e}, {e,e}, {-e,-e}, {e,e}, {-e,e} };
                        for (int k = 0; k < 6; ++k) ((GV*)tvb.data)[k] = { q[k][0], y, q[k][1], 0, 1, 0, 0xffffffffu, 0, 0 };
                        static bgfx::TextureHandle white = [] { const uint32_t c = 0xffffffffu;
                            return bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(&c, 4)); }();
                        bgfx::setTransform(w);
                        bgfx::setVertexBuffer(0, &tvb);
                        bgfx::setTexture(0, nifTexSampler, white);
                        bgfx::setState(BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA);
                        NifModel::bindGround(sun);
                        bgfx::submit(viewId, nifProg);
                    }
                }
                m->render(w, nifProg, nifTexSampler, isUnit ? paint.team : bgfx::TextureHandle(BGFX_INVALID_HANDLE), isUnit ? &paint.ground : &sun);
                holdFixture(m, nif, "box", w, false, pic->fx.get(), isUnit);
                pic->fx->update(frameDt);
                pic->fx->draw(nifProg, nifTexSampler, bv);
                NifModel::setView(0, false);
            }
            for (auto it = modelPictures.begin(); it != modelPictures.end(); )
                if (modelPictureFrame - it->second->seen > 240) {
                    cv4engine::liveHudModelPicture(it->first, BGFX_INVALID_HANDLE);
                    it = modelPictures.erase(it);
                } else ++it;
        };
        /* A mod's screen may be open over the menu: the Civilopedia, its Hall of Fame. */
        if (state == ENGINE_STATE_MENU) cv4engine::liveHudAdopt();
        if (state == ENGINE_STATE_IN_GAME) cv4engine::menuHome();
        const bool menuScreen = state == ENGINE_STATE_MENU && cv4engine::liveHudScreen();
        cv4engine::NifModel::setGlobe(nullptr);            /* the world's view sets its own, below */
        if (state != ENGINE_STATE_IN_GAME && !scenePath) {
            const cv4engine::MenuBack* b = cv4engine::menuBack();
            if (b && menuSceneOf != b->type) {
                menuSceneOf = b->type; menuSceneTime = 0; menuScene.reset();
                const std::string file = artDb.resolve(b->scene);
                menuScene = std::make_unique<cv4engine::ReligionScene>();
                if (file.empty() || !menuScene->load(file, fxTexture)) { fprintf(stderr, "[menu] can't show %s\n", b->scene.c_str()); menuScene.reset(); }
                if (snd.menu != b->song) { snd.menu = b->song; if (snd.menuOn) { snd.menuOn = false; audio.music("", false); } }
            }
            if (menuScene) {
                float mv[16], mp[16];
                menuSceneTime += frameDt;
                menuScene->cover((float)W / H); menuScene->camera(menuSceneTime, (float)W / H, mv, mp);
                bgfx::setViewFrameBuffer(200, BGFX_INVALID_HANDLE);
                bgfx::setViewRect(200, 0, 0, (uint16_t)W, (uint16_t)H);
                bgfx::setViewClear(200, BGFX_CLEAR_COLOR | BGFX_CLEAR_DEPTH, 0x000000ff, 1.0f, 0);
                bgfx::setViewTransform(200, mv, mp);
                bgfx::setViewMode(200, bgfx::ViewMode::Sequential);
                bgfx::touch(200);
                menuScene->draw(200, menuSceneTime);
            }
        } else if (menuScene) { menuScene.reset(); menuSceneOf.clear(); }

        imguiBeginFrame(mouse_x, mouse_y, mouse_buttons, scroll,
                        (uint16_t)W, (uint16_t)H, input_char, 255);

        /* The host stopped by itself (a new one for the next game connects within a moment). */
        const uint64_t goneAt = g_host_gone.load();
        if (goneAt && SDL_GetTicks() > goneAt + 6000 && !scenePath && !quitAt) {
            const std::string home = homeMod.substr(homeMod.find_last_of('/') + 1);
            std::string folder = cv4engine::assetFolders().mod; folder = folder.substr(folder.find_last_of('/') + 1);
            std::string sound;
            if (cv4engine::menuStatus((float)W, (float)H, true, folder == home
                    ? "The game rules program has stopped. Your last automatic save is in the Load Game list."
                    : folder + " could not be loaded: its files do not fit the game rules it runs on.",
                    sound, folder == home ? "Start Again" : "Go Back to " + home)) {
                startHost(hostExe, homeMod, optionsFile);
                quitAt = SDL_GetTicks() + 500;
            }
            if (!sound.empty()) audio.play(sound.c_str());
        } else if (state == ENGINE_STATE_MENU && !menuScreen) {
            std::string st, sound; int phase;
            { std::lock_guard<std::mutex> lk(g_action_mu); st = g_engine_status_from_host; phase = g_host_phase; }
            std::string act = cv4engine::menuRender((float)W, (float)H, (float)wheel_delta, phase == CV4_HOST_PHASE_PREMENU || phase == CV4_HOST_PHASE_ERROR, st, sound);
            wheel_delta = 0;
            if (!sound.empty()) audio.play(sound.c_str());
            if (act == "settings") {
                applySettings();
                const bool full = cv4engine::setting("VIDEO_FULLSCREEN", 0) != 0;
                if (full != ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0)) SDL_SetWindowFullscreen(window, full);
                int w = 0, h = 0; static std::string size = cv4engine::settingText("VIDEO_SIZE", "");
                const std::string want = cv4engine::settingText("VIDEO_SIZE", "");
                if (want != size && sscanf(want.c_str(), "%dx%d", &w, &h) == 2 && !full) { SDL_SetWindowSize(window, w, h); SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED); }
                size = want;
                bgfx::reset((uint32_t)W, (uint32_t)H, resetFlags());
            } else if (!act.empty()) {
                if (act.compare(0, 7, "screen ") == 0) {
                    int lw, lh; cv4engine::liveHudLayoutSize(W, H, lw, lh);
                    act += "\t" + std::to_string(lw) + "\t" + std::to_string(lh);
                }
                /* Files the menu found on this system, named the way the host (Windows) knows them. */
                if (act.compare(0, 9, "loadgame ") == 0) act = "loadgame " + cv4engine::hostPath(act.substr(9));
                else if (act.compare(0, 4, "mod ") == 0) act = "mod " + cv4engine::hostPath(act.substr(4));
                engine_post_action(act.c_str());
                if (act == "exit") { running = false; leaving = "Exit in the main menu"; }
                if (act.compare(0, 4, "mod ") == 0) quitAt = SDL_GetTicks() + 1500;      /* the new modhost opens its own window */
                const bool load = act.compare(0, 9, "loadgame ") == 0;
                if (load || act.compare(0, 9, "startgame") == 0 || quitAt) {
                    { std::lock_guard<std::mutex> lk(g_action_mu); g_engine_status_from_host = quitAt ? "Starting the other mod..." : load ? "Loading the saved game..." : "Starting game..."; }
                    std::lock_guard<std::mutex> lk(g_state_mu);
                    g_engine_state = ENGINE_STATE_LOADING;
                }
            }
        } else if (state == ENGINE_STATE_LOADING || state == ENGINE_STATE_ERROR) {
            /* modhost is booting a game (or failed) — show progress/error, not the
             * world (no snapshot yet). Status text comes from NOTIFY_STATUS. */
            std::string st, sound;
            { std::lock_guard<std::mutex> lk(g_action_mu); st = g_engine_status_from_host; }
            const bool back = cv4engine::menuStatus((float)W, (float)H, state == ENGINE_STATE_ERROR, st, sound);
            if (!sound.empty()) audio.play(sound.c_str());
            if (back) {
                std::lock_guard<std::mutex> lk(g_state_mu);
                g_engine_state = ENGINE_STATE_MENU;
            }
        } else if (state == ENGINE_STATE_IN_GAME) {
            /* Camera: pan with WASD/arrows, zoom with wheel, clamp target to
             * the map. +X is east (screen right), +Z is north (away). */
            float mapWf = (float)mapW;
            float mapHf = (float)mapH;
            if (mapW > 0 && mapH > 0) cam.initialized = true;

            const bool* keys = SDL_GetKeyboardState(nullptr);
            /* The keys are letters while a pop-up asks for text. */
            const bool typing = cv4engine::liveHudTyping();
            if (typing != SDL_TextInputActive(window)) typing ? SDL_StartTextInput(window) : SDL_StopTextInput(window);
            const bool screenOpen = cv4engine::liveHudScreen();
            if (screenOpen) {
                const float s = 1200 * frameDt;
                cv4engine::liveHudScreenScroll((keys[SDL_SCANCODE_RIGHT] ? s : 0) - (keys[SDL_SCANCODE_LEFT] ? s : 0), 0);
                cv4engine::liveHudScreenScroll(0, (keys[SDL_SCANCODE_DOWN] ? s : 0) - (keys[SDL_SCANCODE_UP] ? s : 0));
            }
            const Camera camUntouched = cam;
            float panSpeed = typing || screenOpen || (SDL_GetModState() & SDL_KMOD_CTRL) ? 0.0f : cam.zoom * 0.6f * frameDt;
            /* The turn the scripts asked for, and what "right" and "ahead" on screen are on the map. */
            {
                const float want = scenePath || !kCamTurnOn ? 0.0f : cv4engine::liveHudBaseTurn();
                camTurn += (want - camTurn) * (1.0f - expf(-frameDt / 0.08f));
                if (fabsf(want - camTurn) < 0.05f) camTurn = want;
            }
            const float panRad = (cityViewX >= 0 ? 0.0f : camTurn) * cv4engine::kPi / 180.0f;
            auto pan = [&cam, s = sinf(panRad), c = cosf(panRad)](float right, float ahead) {
                cam.targetX += right * c + ahead * s;
                cam.targetZ += ahead * c - right * s;
            };
            /* With Shift the arrows are the game's too. */
            const float keyPan = kCamTurnOn && (SDL_GetModState() & SDL_KMOD_SHIFT) ? 0.0f : panSpeed;
            if (keys[SDL_SCANCODE_UP]    || testInput.keyHeld(SDL_SCANCODE_UP))    pan(0.0f, keyPan);
            if (keys[SDL_SCANCODE_DOWN]  || testInput.keyHeld(SDL_SCANCODE_DOWN))  pan(0.0f, -keyPan);
            if (keys[SDL_SCANCODE_LEFT]  || testInput.keyHeld(SDL_SCANCODE_LEFT))  pan(-keyPan, 0.0f);
            if (keys[SDL_SCANCODE_RIGHT] || testInput.keyHeld(SDL_SCANCODE_RIGHT)) pan(keyPan, 0.0f);
            /* The player's options: the host writes them while the game runs. */
            {
                static float since = 0;
                since += frameDt;
                if (since > 2.0f) { since = 0; cv4engine::settingsReload(); }
                /* Standing figures: 30 poses a second by default (VIDEO_ANIMATION_RATE; 0 = each frame). */
                cv4engine::NifModel::setPoseRate((float)cv4engine::setting("VIDEO_ANIMATION_RATE", 30));
                g_log_detail = cv4engine::setting("LogDetail", 0) != 0;
                /* Quick Moves: QUICK_MOVES_SPEED times as fast (0: there at once). */
                unitActors.quickMoves(cv4engine::setting("PLAYEROPTION_QUICK_MOVES", 0) != 0
                                      ? std::max(0, cv4engine::setting("QUICK_MOVES_SPEED", 3)) : 1);
            }
            /* The mouse at the edge of the screen scrolls. In a window only if asked for,
             * as with MouseScrolling in the original's CivilizationIV.ini. */
            if (panSpeed > 0.0f && mouseSeen && !mapDrag && (testInput.on || SDL_GetMouseFocus() == window)
                && ((SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) || cv4engine::setting("MOUSE_SCROLLING", 0))) {
                if (mouse_x <= 1)     pan(-panSpeed, 0.0f);
                if (mouse_x >= W - 2) pan(panSpeed, 0.0f);
                if (mouse_y <= 1)     pan(0.0f, panSpeed);
                if (mouse_y >= H - 2) pan(0.0f, -panSpeed);
            }
            /* Both buttons held: the ground under the mouse goes with it. */
            if (dragDX != 0.0f || dragDY != 0.0f) {
                if (!typing && !screenOpen && H > 0) {
                    float pr[16];
                    cv4engine::retailProjection(pr, (float)W / (float)H, 50.0f, false);
                    const float perPlot = pr[5] * 0.5f * H / cam.zoom;      /* pixels */
                    pan(-dragDX / perPlot, dragDY / (perPlot * sinf(camPitchDeg * cv4engine::kPi / 180.0f)));
                    if (testInput.on) fprintf(stderr, "[test] dragged %.0f %.0f: view at %.2f %.2f\n", dragDX, dragDY, cam.targetX, cam.targetZ);
                }
                dragDX = dragDY = 0.0f;
            }
            if (wheel_delta != 0) {
                cam.zoom *= powf(0.85f, (float)wheel_delta);   /* wheel up → zoom in */
                wheel_delta = 0;
            }
            /* The globe button beside the minimap: to the far view and back (FARVIEW in cv4_ipc.h). */
            if (!scenePath && cityViewX < 0) cv4engine::liveHudFarView(cam.zoom, kFarView, cv4engine::kCameraDefault);
            if (!scenePath) {
                auto testLook = [&](int& x, int& y) {
                    if (testInput.lookX < 0) return false;
                    x = testInput.lookX; y = testInput.lookY; testInput.lookX = -1;
                    return true;
                };
                int lx, ly;
                /* Scrolling or zooming takes the camera out of the battle. */
                const bool taken = cam.targetX != camUntouched.targetX || cam.targetZ != camUntouched.targetZ || cam.zoom != camUntouched.zoom;
                if (taken && battleCam == BattleIn) battleCam = BattleLeft;
                if (taken && battleCam == BattleOut) battleCam = BattleNone;
                if (testLook(lx, ly) || cv4engine::liveHudLook(lx, ly)) {
                    Camera& c = battleCam == BattleIn || battleCam == BattleOut ? camBeforeBattle : cam;
                    c.targetX = -0.5f * mapWf + (lx + 0.5f);
                    c.targetZ = -0.5f * mapHf + (ly + 0.5f);
                    camGo.on = false;
                }
                /* Gliding to where the player asked to look; scrolling ends it. */
                if (cam.targetX != camUntouched.targetX || cam.targetZ != camUntouched.targetZ || cityViewX >= 0) camGo.on = false;
                if (camGo.on) {
                    Camera& c = battleCam == BattleIn || battleCam == BattleOut ? camBeforeBattle : cam;
                    const float gx = camGo.x - c.targetX, gz = camGo.z - c.targetZ, far_ = hypotf(gx, gz);
                    const float step = far_ > cv4engine::kCameraTravel ? 1.0f : 1.0f - expf(-8.0f * frameDt);
                    c.targetX += gx * step; c.targetZ += gz * step;
                    if (far_ * (1.0f - step) < 0.01f) { c.targetX = camGo.x; c.targetZ = camGo.z; camGo.on = false; }
                }
                float bx = 0, bz = 0;
                const int how = cityViewX >= 0 || screenOpen || gfx.noZoom ? 0 : unitActors.battleView(bx, bz);
                const float ease = 1.0f - expf(-4.0f * frameDt);
                battleY += ((how == 2 && battleCam != BattleLeft ? worldRenderer.height().at(bx, bz) : 0.0f) - battleY) * ease;
                if (how) {
                    if (battleCam == BattleNone) camBeforeBattle = cam;
                    if (battleCam != BattleLeft) {
                        battleCam = BattleIn; battleHow = how;
                        if (hypotf(bx - cam.targetX, bz - cam.targetZ) > cv4engine::kCameraTravel) { cam.targetX = bx; cam.targetZ = bz; }
                        cam.targetX += (bx - cam.targetX) * ease;
                        cam.targetZ += (bz - cam.targetZ) * ease;
                        const float near_ = std::min(camBeforeBattle.zoom, cv4engine::kCameraBattle);
                        if (how == 2) cam.zoom += (near_ - cam.zoom) * ease;
                    }
                } else if (battleCam == BattleLeft || (battleCam == BattleIn && battleHow != 2)) {
                    battleCam = BattleNone;
                } else if (battleCam != BattleNone) {
                    battleCam = BattleOut;
                    const Camera& b = camBeforeBattle;
                    if (hypotf(b.targetX - cam.targetX, b.targetZ - cam.targetZ) > cv4engine::kCameraTravel) { cam.targetX = b.targetX; cam.targetZ = b.targetZ; }
                    cam.targetX += (b.targetX - cam.targetX) * ease;
                    cam.targetZ += (b.targetZ - cam.targetZ) * ease;
                    cam.zoom    += (b.zoom - cam.zoom) * ease;
                    if (fabsf(b.zoom - cam.zoom) + fabsf(b.targetX - cam.targetX) + fabsf(b.targetZ - cam.targetZ) < 0.02f) {
                        cam = b; battleCam = BattleNone;
                    }
                }
            }
            if (int cx, cy; cv4engine::liveHudCity(cx, cy)) {
                const float sinPitch = sinf(cv4engine::kCameraPitchDeg * cv4engine::kPi / 180.0f);
                float pr[16];
                cv4engine::retailProjection(pr, (float)W / (float)(H ? H : 1), 50.0f, false);
                /* The panels leave this much of the window to the map. */
                const float top = 110, bottom = 175, side = 260;
                if (cx != cityViewX || cy != cityViewY) {
                    if (cityViewX < 0) camBeforeCity = cam;
                    cityViewX = cx; cityViewY = cy;
                    /* All seven rows and columns a city can work. */
                    const float perPlot = std::max(30.0f, std::min((W - 2 * side) / 7.2f, (H - top - bottom) / (7.2f * sinPitch)));
                    cam.zoom = pr[5] * 0.5f * H / perPlot;
                }
                const float perPlot = pr[5] * 0.5f * H / cam.zoom;
                cam.targetX = -0.5f * mapWf + (cx + 0.5f);
                cam.targetZ = -0.5f * mapHf + (cy + 0.5f)
                    + (0.5f * (H + top - bottom) - 0.5f * H * (1.0f - cv4engine::kCameraOffCentre)) / (perPlot * sinPitch);
            } else if (cityViewX >= 0) {
                cityViewX = cityViewY = -1;
                cam = camBeforeCity;
            }
            /* Clamp: target inside the map's footprint; zoom to sane range. */
            float halfW = mapWf * 0.5f, halfH = mapHf * 0.5f;
            /* The globe has no edge where the world goes round: moving on past it turns the globe
             * (the original has no other way to spin it either, 0x46b920). */
            if (globe.on() && cityViewX < 0 && mapWf > 0.0f && mapHf > 0.0f) {
                if (g_map_wrapX || !g_map_wrapY) cam.targetX -= mapWf * floorf(cam.targetX / mapWf + 0.5f);
                else                             cam.targetZ -= mapHf * floorf(cam.targetZ / mapHf + 0.5f);
            }
            if (cam.targetX < -halfW) cam.targetX = -halfW;
            if (cam.targetX >  halfW) cam.targetX =  halfW;
            if (cam.targetZ < -halfH) cam.targetZ = -halfH;
            if (cam.targetZ >  halfH) cam.targetZ =  halfH;
            float zoomMin = cv4engine::kCameraMin;
            /* The original's limit (Civ4BeyondSword.exe, 0x42a220): the distance at which the map,
             * seen from above, fills the window in both directions, times CAMERA_MAX_DISTANCE_FADER
             * (CIV4DetailManager.xml, 0.75), and never less than CAMERA_SMALLEST_MAX_DISTANCE
             * (GlobalDefines.xml, 7000). */
            float zoomMax = std::max(mapWf, mapHf) * 2.5f;
            if (W > 0 && H > 0) {
                zoomMax = 7000.0f / cv4engine::kUnitsPerPlot;
                float pr[16];
                cv4engine::retailProjection(pr, (float)W / (float)H, 50.0f, false);
                zoomMax = std::max(zoomMax, 0.75f * 0.5f * std::min(mapWf * pr[0], mapHf * pr[5]));
            }
            /* A world that goes round becomes a globe far out. The original (0x46bb60) asks for a map
             * that wraps in exactly one direction, and for CvGame::getGlobeviewConfigurationParameters
             * to call the world round (the team centres its map, or somebody sailed round the world):
             * that second answer is not sent by the host yet, so every such map counts as round here.
             * Its limit (0x42a2f2): where the circle through the rolled-up map's edge, of the radius
             * width / (2 pi 0.43), fills CAMERA_MAX_DISTANCE_FADER (0.75) of half the view's diagonal. */
            const bool roundWorld = ((g_map_wrapX != 0) != (g_map_wrapY != 0) && cv4engine::liveHudWorldRound()) || globeAlways;
            if (roundWorld) {
                const float across = g_map_wrapX || !g_map_wrapY ? mapWf : mapHf;
                zoomMax = std::max(7000.0f / cv4engine::kUnitsPerPlot, across / (2.0f * cv4engine::kPi * 0.43f)
                    / tanf(0.75f * 0.5f * cv4engine::kCameraDiagFov * cv4engine::kPi / 180.0f));
            }
            /* Ours, by the user's word (2027-01-01): no farther out than a tenth beyond where the globe
             * fills the window from side to side (the ice caps need not be seen whole), and the window
             * never looks past a pole. */
            const bool roundNS = g_map_wrapY && !g_map_wrapX;       /* the axis lies east-west */
            float seenPerZoom = 1.0f;                                /* plots from the middle of the window to its upper edge, for each plot of distance */
            if (roundWorld && W > 0 && H > 0 && mapWf > 0.0f && mapHf > 0.0f) {
                float pr[16];
                cv4engine::retailProjection(pr, (float)W / (float)H, 50.0f, false);
                seenPerZoom = 1.0f / (roundNS ? pr[0] : pr[5]);
                cv4engine::Globe whole;
                whole.set(0.43f, mapWf, mapHf, 0.0f, 0.0f, roundNS);
                /* From side to side the globe is as wide as its middle, or, when its axis lies east-west,
                 * as long as from pole to pole. */
                const float across = roundNS ? std::max(cv4engine::globePoleAhead(whole, 0), cv4engine::globePoleAhead(whole, 1)) : whole.u[0][2];
                zoomMax = std::max(1.2f * kFarView, 1.1f * across * pr[0]);
            }

            if (cam.zoom < zoomMin) cam.zoom = zoomMin;
            if (cam.zoom > zoomMax) cam.zoom = zoomMax;
            /* DF_GLOBE_MORPH: 0 at 6400 units, 1 at 0.97 of the limit; the roll is 0.43 of it (0x46baf0). */
            const float globeMorph = !roundWorld || cityViewX >= 0 ? 0.0f
                : 0.43f * std::max(0.0f, std::min(1.0f, (cam.zoom - kFarView) / (0.97f * zoomMax - kFarView)));
            if (globeMorph > 0.0f) {
                float& along = roundNS ? cam.targetX : cam.targetZ;
                const float halfAlong = 0.5f * (roundNS ? mapWf : mapHf), seen = cam.zoom * seenPerZoom;
                /* How far the map's edge towards the pole of `end` lies from the point looked at, seen from
                 * above. Only a strip of the ice cap beyond it is shown (the user, 2027-01-01: "we don't
                 * need to show as much"): the edge comes no nearer to the middle than 0.8 of the way to
                 * the window's edge. */
                auto ahead = [&](float at, int end) {
                    cv4engine::Globe g;
                    g.set(globeMorph, mapWf, mapHf, roundNS ? at : cam.targetX, roundNS ? cam.targetZ : at, roundNS);
                    const float edge = end ? halfAlong : -halfAlong;
                    float x = roundNS ? edge : cam.targetX, y = 0.0f, z = roundNS ? cam.targetZ : edge;
                    g.bend(x, y, z);
                    const float d = ((roundNS ? x : z) - at) / 0.8f;
                    return end ? d : -d;
                };
                /* The farthest the look may go towards each pole. */
                auto limit = [&](int end) {
                    float lo = 0.0f, hi = halfAlong;                /* towards the pole of `end` */
                    if (ahead(end ? hi : -hi, end) >= seen) return hi;
                    if (ahead(0.0f, end) < seen) return 0.0f;
                    for (int k = 0; k < 14; ++k) { const float mid = 0.5f * (lo + hi); (ahead(end ? mid : -mid, end) >= seen ? lo : hi) = mid; }
                    return lo;
                };
                const float north = limit(1), south = limit(0);
                if (along > north) along = north;
                if (along < -south) along = -south;
            }

            /* The far view: the scripts hide the lower panels (CyEngine().isGlobeviewUp()),
             * and the map shows no units, as in the original (issue #20). */
            const bool farView = cityViewX < 0 && cam.zoom >= kFarView;
            if (g_new_game.load()) farViewTold = -1;         /* a new host has not been told */
            if (!scenePath && (int)farView != farViewTold && cv4engine::liveHudMe() >= 0) {
                farViewTold = farView;
                engine_post_action(farView ? "ui\tfarview\t1" : "ui\tfarview\t0");
            }

            int vw = W, vh = H;
            float lookY = cityViewX < 0 && battleY > 0.001f ? battleY : 0.0f;
            bgfx::FrameBufferHandle viewInto = BGFX_INVALID_HANDLE;
            lentUnits = true;
            if (cv4engine::liveHudScreen() && cityViewX < 0) {
                std::vector<cv4engine::ModelBox> places;
                for (const cv4engine::ModelBox& b : cv4engine::liveHudModelBoxes(W, H)) if (b.kind == "plot") places.push_back(b);
                for (const cv4engine::ModelBox& b : places) {
                    auto& pic = modelPictures[b.key];
                    if (!pic) pic = std::make_unique<ModelPicture>();
                    pic->seen = modelPictureFrame;
                }
                int px = 0, py = 0;
                if (!places.empty()) {
                    const cv4engine::ModelBox& b = places[lentTurn++ % places.size()];
                    auto& pic = modelPictures[b.key];
                    if (!bgfx::isValid(pic->fb)) {
                        const uint64_t clamp = BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP;
                        bgfx::TextureHandle t[2] = {
                            bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_RT_MSAA_X4 | clamp),
                            bgfx::createTexture2D((uint16_t)b.w, (uint16_t)b.h, false, 1, bgfx::TextureFormat::D24S8, BGFX_TEXTURE_RT_MSAA_X4 | BGFX_TEXTURE_RT_WRITE_ONLY) };
                        pic->fb = bgfx::createFrameBuffer(2, t, true);
                        cv4engine::liveHudModelPicture(b.key, bgfx::getTexture(pic->fb, 0));
                        fprintf(stderr, "[box] view of plot %s, %d away, %dx%d\n", b.type.c_str(), b.index, b.w, b.h);
                    }
                    if (sscanf(b.type.c_str(), "%d:%d", &px, &py) == 2) {
                        camOwn = cam; camLent = true;
                        cam.targetX = -halfW + px + 0.5f; cam.targetZ = -halfH + py + 0.5f;
                        cam.zoom = std::max(100, b.index) / cv4engine::kUnitsPerPlot;
                        lookY = worldRenderer.height().at(cam.targetX, cam.targetZ);
                        vw = b.w; vh = b.h; viewInto = pic->fb; lentUnits = b.tilt != 0.0f;
                    }
                }
            }
            bgfx::setViewFrameBuffer(0, viewInto);

            /* Build view/proj. Eye sits SOUTH of the target, looking north, so
             * plot (0,0) ends up at the lower-left of the screen as in retail. */
            /* The city screen and the pictures inside screens keep the pitch they were laid out for. */
            camPitchDeg = camLent || cityViewX >= 0 ? cv4engine::kCameraPitchDeg : pitchAt(cam.zoom);
            const float pitchRad = camPitchDeg * cv4engine::kPi / 180.0f;
            float dy = cam.zoom * sinf(pitchRad);
            float dz = cam.zoom * cosf(pitchRad);
            /* The city screen (CAMERA_CITY_TURN, 0) and the pictures in screens look north. */
            const float headRad = (camLent || cityViewX >= 0 ? 0.0f : camTurn) * cv4engine::kPi / 180.0f;
            camHeadSin = sinf(headRad); camHeadCos = cosf(headRad);
            bx::Vec3 eye = { cam.targetX - camHeadSin * dz, lookY + dy, cam.targetZ - camHeadCos * dz };
            if (!camLent) ear = { eye.x * cv4engine::kUnitsPerPlot, eye.y * cv4engine::kUnitsPerPlot, eye.z * cv4engine::kUnitsPerPlot };
            if (!camLent) cv4engine::audioListenerRight(camHeadCos, -camHeadSin);
            bx::Vec3 at  = { cam.targetX, lookY, cam.targetZ };
            bx::Vec3 up  = { camHeadSin * sinf(pitchRad), cosf(pitchRad), camHeadCos * sinf(pitchRad) };   /* ahead stays up, also straight down */
            float view[16], proj[16];
            bx::mtxLookAt(view, eye, at, up);
            float aspect = (float)vw / (float)(vh ? vh : 1);
            cv4engine::retailProjection(proj, aspect,
                                        std::max(50.0f, cam.zoom * 4.0f),
                                        bgfx::getCaps()->homogeneousDepth);
            /* The globe comes to the middle of the window as it forms (our choice: where the
             * original's view looks in that range has not been read). */
            if (!camLent && globeMorph > 0.0f) proj[9] -= cv4engine::kCameraOffCentre * globeMorph / 0.43f;
            if (camLent) proj[9] -= cv4engine::kCameraOffCentre;   /* the place is in the middle */
            worldRenderer.setCameraMatrices(view, proj);
            bx::mtxMul(cityVp, view, proj);
            /* Make sure NIF rendering (which submits to view 0 without setting
             * its own transform) uses the same camera. */
            bgfx::setViewTransform(0, view, proj);
            bgfx::setViewRect(0, 0, 0, (uint16_t)vw, (uint16_t)vh);
            /* The globe touches the flat world at the point looked at. Pictures inside screens stay flat. */
            globe.set(camLent ? 0.0f : globeMorph, mapWf, mapHf, cam.targetX, cam.targetZ, g_map_wrapY && !g_map_wrapX);
            cv4engine::NifModel::setGlobe(globe.on() ? &globe.u[0][0] : nullptr);

            /* IN_GAME: draw the world before imgui (so imgui overlays render on top). */
            worldRenderer.render(vw, vh);
            /* Lazy-load art-defs on first IN_GAME frame. Roots come from
             * the shared `asset_roots.h` config. */
            if (!artDbLoaded) {
                if (!artDbRead) { artDbRead = true; artDb.order = cv4engine::setupTypes; artDb.load(); }
                buildTerrain();
                /* Force mesh rebuild so per-terrain submeshes get UVs +
                 * white color where textures are now available. */
                rebuildWorld();
                /* Resolve peak/hill 3D model paths once. Retail uses these
                 * NIFs (AoE inherits BTS layout) — variants a/b/c exist for
                 * visual variety but for now we use one each. */
                peakModelPath = artDb.resolve("Art/Terrain/Features/Peak/peak_mountaina.nif");
                hillModelPath = artDb.resolve("Art/Terrain/Features/Hills/hills_grassa.nif");
                fprintf(stderr, "[engine] peak NIF: %s\n",
                        peakModelPath.empty() ? "(unresolved)" : peakModelPath.c_str());
                fprintf(stderr, "[engine] hill NIF: %s\n",
                        hillModelPath.empty() ? "(unresolved)" : hillModelPath.c_str());
                /* Extract piece 15 (full-coverage tile) from PeakBlend.dds
                 * and HillBlend.dds — same content the terrain shader samples
                 * for surrounding plots. Binding it on the peak/hill NIF
                 * makes the model surface visually continuous with the ground,
                 * so it reads as a bump in the same terrain rather than a
                 * separately-textured object dropped on top. Atlas is 4×4 of
                 * 256×256 pieces for PeakBlend/HillBlend (1024×1024 DDS). */
                std::string peakAtlas = artDb.resolve("Art/Terrain/Textures/PeakBlend.dds");
                std::string hillAtlas = artDb.resolve("Art/Terrain/Textures/HillBlend.dds");
                peakDecalTex = extract_atlas_piece(peakAtlas, /*rows=*/4, /*pieceIdx=*/15);
                hillDecalTex = extract_atlas_piece(hillAtlas, /*rows=*/4, /*pieceIdx=*/15);
                fprintf(stderr, "[engine] peak surface (PeakBlend p15): %s (valid=%d)\n",
                        peakAtlas.empty() ? "(unresolved)" : peakAtlas.c_str(),
                        bgfx::isValid(peakDecalTex));
                fprintf(stderr, "[engine] hill surface (HillBlend p15): %s (valid=%d)\n",
                        hillAtlas.empty() ? "(unresolved)" : hillAtlas.c_str(),
                        bgfx::isValid(hillDecalTex));
                cityRenderer.init(artDb);
                plotRenderer.init(cityRenderer);
                artDbLoaded = true;
            }

            /* Pull the latest plot snapshot under lock — many plots refer
             * to the same art-info, so unique-models is small. */
            std::vector<cv4_plot_snap> plots;
            std::vector<cv4_unit_snap> units;
            std::vector<std::string> unitStrings;
            std::shared_ptr<const std::vector<cv4engine::CityInfo>> cities;
            std::shared_ptr<const cv4engine::PlotList> plotList;
            uint16_t gridW = 0, gridH = 0;
            uint32_t unitsSeq = 0;
            std::string unitEvents;
            {
                std::lock_guard<std::mutex> lk(g_state_mu);
                unitsSeq = g_units_seq;
                /* Only together with the snapshot that shows their outcome. */
                if (unitsSeq != unitsSeen) unitEvents.swap(g_unit_events);
                plots = g_plots;
                units = g_units;
                cities = g_cities;
                plotList = g_plot_list;
                unitStrings = g_unit_strings;
                gridW = g_map_width;
                gridH = g_map_height;
            }

            /* One-time: center + zoom the camera on the human's (slot-0) units
             * the first frame they appear, so you don't have to hunt for them
             * among the other players' look-alike clusters. */
            const int myPlayer = std::max(0, cv4engine::liveHudMe());
            static int lookedFor = -1;        /* in a hot seat game the next person sees their own land */
            if (g_new_game.exchange(false)) { camCenteredOnUnits = false; lookedFor = -1; }
            if (!scenePath && cv4engine::liveHudMe() >= 0 && myPlayer != lookedFor) { camCenteredOnUnits = false; lookedFor = myPlayer; }
            if (!camCenteredOnUnits && gridW > 0 && (cv4engine::liveHudMe() >= 0 || scenePath)) {
                for (const cv4_unit_snap& u : units) if (u.owner == myPlayer) {
                    cam.targetX = -0.5f * gridW + (u.x + 0.5f);
                    cam.targetZ = -0.5f * gridH + (u.y + 0.5f);
                    cam.zoom = cv4engine::kCameraDefault;
                    cam.initialized = true;
                    camCenteredOnUnits = true;
                    fprintf(stderr, "[cam] centered on your units at (%d,%d)\n", u.x, u.y);
                    break;
                }
                /* A scenario may start with cities only. */
                const cv4engine::CityInfo* home = nullptr;
                if (!camCenteredOnUnits && cities && !units.empty())
                    for (const cv4engine::CityInfo& c : *cities) if (c.owner == myPlayer && (!home || c.capital)) home = &c;
                if (home) {
                    cam.targetX = -0.5f * gridW + (home->x + 0.5f);
                    cam.targetZ = -0.5f * gridH + (home->y + 0.5f);
                    cam.zoom = cv4engine::kCameraDefault;
                    cam.initialized = camCenteredOnUnits = true;
                    fprintf(stderr, "[cam] centered on your city at (%d,%d)\n", home->x, home->y);
                }
            }

            /* Ensure cache entry for every distinct art-info NIF referenced.
             * cv4_plot_snap.feature is uint8 (255=NONE); bonusType is int16
             * (-1=NONE). Use SHADERNIF if present (correct diffuse), else
             * NIF. */
            /* Peaks and hills are stand-ins until the terrain has real heights.
             * Their size was tuned by eye against the old 256-unit plot. */
            const float kReliefScale = cv4engine::kUnitsPerPlot / 256.0f;
            auto ensureModel = [&](const cv4engine::ArtInfo* ai)
                -> cv4engine::NifModel* {
                if (!ai) return nullptr;
                const std::string& path = !ai->shaderNif.empty() ? ai->shaderNif : ai->nif;
                return ensureModelByPath(path, ai->fScale);
            };
            if (!plotRenderer.moves) plotRenderer.moves = [&artDb](const std::string& file, const std::string& kfm, int play) {
                static std::map<std::string, bool> known;
                auto it = known.find(file + kfm);
                if (it != known.end()) return it->second;
                bool yes = false;
                cv4engine::NifModel m;
                m.setUpAxis(true); m.setScale(1.0f / cv4engine::kUnitsPerPlot); m.setKeepAnimated(true);
                const std::string nif = artDb.resolve(file), list = artDb.resolve(kfm);
                try {
                    if (!nif.empty() && m.load(nif.c_str()))
                        for (int s : { play >= 0 ? play : (int)cv4engine::ArtDb::LandWorked, play >= 0 ? play : (int)cv4engine::ArtDb::LandIdle }) {
                            const std::string kf = artDb.landClip(list, s);
                            if (yes || kf.empty() || !m.loadAnimation(kf.c_str(), false)) continue;
                            const auto got = m.measure();
                            yes = got.moved > 0.002f || got.flips > 0;
                        }
                } catch (...) {}
                fprintf(stderr, "[land] %s: %s\n", file.c_str(), yes ? "moves" : "stands still");
                return known[file + kfm] = yes;
            };
            /* CV4_LAND_AUDIT=1: does everything on the land that has animations play them? */
            static bool audited = !getenv("CV4_LAND_AUDIT");
            static size_t auditAt = 0;          /* a few per frame: destroyed textures free their slot only then */
            if (!audited) {
                size_t job = 0;
                auto look = [&](const std::string& tag, const std::string& nif, const std::string& kfm, float scale, int play) {
                    if (job++ < auditAt || job > auditAt + 8) return;
                    if (nif.empty()) { fprintf(stderr, "[audit] %s\tNO MODEL\n", tag.c_str()); return; }
                    for (int s = 1; s <= 3; ++s) {
                        const std::string kf = artDb.landClip(kfm, play >= 0 ? play : s);
                        auto* m = ensureLandModel(nif, kfm, scale, "audit:" + tag, play >= 0 ? play : s, 0);
                        if (!m) { fprintf(stderr, "[audit] %s\t%d\tLOAD FAILED\t%s\n", tag.c_str(), s, nif.c_str()); break; }
                        const auto r = m->measure();
                        fprintf(stderr, "[audit] %s\t%d\t%.1f\t%.4f\t%d/%d\t%d\t%s\t%s\t%s\t%s\t%.3f\t%.0f\n", tag.c_str(), s, r.length, r.moved, r.found, r.tracks, r.flips,
                                kf.empty() ? (kfm.empty() ? "no-kfm" : "NO-CLIP") : kf.c_str() + kf.find_last_of("/\\") + 1,
                                r.skipped.empty() ? "-" : r.skipped.c_str(), r.self.empty() ? "-" : r.self.c_str(), nif.c_str(), r.slid, r.faded);
                        if (play >= 0 || kfm.empty()) break;
                    }
                    for (auto it = nifCache.begin(); it != nifCache.end(); )
                        it = it->first.compare(0, 11, "land:audit:") == 0 ? nifCache.erase(it) : std::next(it);
                };
                auto art = [&](const char* kind, const cv4engine::ArtInfo* ai) {
                    if (ai) look(kind + ai->typeName, !ai->shaderNif.empty() ? ai->shaderNif : ai->nif, ai->kfm, ai->fScale, -1); };
                for (size_t i = 0; i < artDb.improvementCount(); ++i) art("imp:", artDb.improvement((int)i));
                for (size_t i = 0; i < artDb.bonusCount(); ++i)       art("res:", artDb.bonus((int)i));
                for (const auto& a : plotRenderer.layout().moving())
                    look(a.tag + "|" + a.file, artDb.resolve(a.file), a.kfm.empty() ? std::string() : artDb.resolve(a.kfm), 1.0f, a.play);
                auditAt += 8;
                if (auditAt >= job) { audited = true; fprintf(stderr, "[audit] done\n"); }
            }
            /* What the host says about each tile, by plot index. */
            static std::vector<uint8_t> landState;      /* 1 worked, 2 improvement uses the resource */
            static std::shared_ptr<const cv4engine::PlotList> landFrom;
            if (landFrom != plotList || landState.size() != plots.size()) {
                landFrom = plotList;
                landState.assign(plots.size(), 0);
                if (plotList) for (const auto& p : plotList->plots)
                    if (p.index >= 0 && (size_t)p.index < landState.size())
                        landState[(size_t)p.index] = (uint8_t)((p.worked ? 1 : 0) | (p.bonusImproved ? 2 : 0));
            }
            auto landClipOf = [&](int plot, bool wild) {
                const uint8_t s = (size_t)plot < landState.size() ? landState[(size_t)plot] : 0;
                if (wild && !(s & 2)) return (int)cv4engine::ArtDb::LandWild;
                return (int)(s & 1 ? cv4engine::ArtDb::LandWorked : cv4engine::ArtDb::LandIdle);
            };
            auto ensureLandArt = [&](const cv4engine::ArtInfo* ai, int plot, bool wild) -> cv4engine::NifModel* {
                if (!ai) return nullptr;
                return ensureLandModel(!ai->shaderNif.empty() ? ai->shaderNif : ai->nif, ai->kfm, ai->fScale,
                                       ai->typeName, landClipOf(plot, wild), plot);
            };
            /* Which of the map's own layers are drawn (map_layers.h): a mod's file may hide one
             * or let the player switch it. The terrain and the sea are always there. */
            const struct LayerOn { bool ground, rivers, routes, features, improvements, resources, cities, units, signs; } layerOn = {
                cv4engine::mapLayerShown("GROUND"), cv4engine::mapLayerShown("RIVERS"), cv4engine::mapLayerShown("ROUTES"),
                cv4engine::mapLayerShown("FEATURES"), cv4engine::mapLayerShown("IMPROVEMENTS"), cv4engine::mapLayerShown("RESOURCES"),
                cv4engine::mapLayerShown("CITIES"), cv4engine::mapLayerShown("UNITS"), cv4engine::mapLayerShown("SIGNS") };
            /* Rivers with their flood plains, then the sea over them. */
            {
                /* Found once: looking for a file goes through the folders and archives each time,
                 * and this line runs in every frame (a sixth of the frame's time, profile of 2027-01-01). */
                static const std::string riverInfos = artDb.resolve("XML/Art/CIV4RiverModelInfos.xml");
                waterRenderer.init(riverInfos, [&](const char* rel, bool base) -> bgfx::TextureHandle {
                    std::string file = base ? artDb.resolveArchived(rel) : std::string();
                    if (file.empty()) file = artDb.resolve(rel);
                    uint32_t tw = 0, th = 0;
                    return file.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(file.c_str(), &tw, &th);
                });
                static const int flood = [&]() {
                    for (size_t i = 0; i < artDb.featureCount(); ++i)
                        if (const auto* f = artDb.feature((int)i)) if (f->typeName == "ART_DEF_FEATURE_FLOOD_PLAINS") return (int)i;
                    return -1;
                }();
                floodPlain = flood;
                waterRenderer.build(gridW, gridH, plots.data(), worldRenderer.height(), flood);
                waterRenderer.drawRivers(nifProg, nifTexSampler, layerOn.ground ? (int)cv4engine::mapLayerDepth("GROUND") : -1,
                                         layerOn.rivers ? (int)cv4engine::mapLayerDepth("RIVERS") : -1);
                waterRenderer.drawSea(SDL_GetTicks() / 1000.0);
            }
            /* Waves running up the beaches, each made for one beach piece. */
            waterRenderer.drawWaves(worldRenderer.shores(), SDL_GetTicks() / 1000.0, [&](const cv4engine::WorldRenderer::Shore& s) {
                if (!g_fog.showsPlot(plots[(size_t)s.plot])) return false;
                float in[4] = { s.x, cv4engine::TerrainHeight::kWater, s.z, 1.0f }, c[4];
                globe.bend(in[0], in[1], in[2]);
                bx::vec4MulMtx(c, in, cityVp);
                return c[3] > 0.0f && fabsf(c[0]) < c[3] + 3.0f && fabsf(c[1]) < c[3] + 5.0f;
            }, [&](const char* rel) { return artDb.resolve(rel); });
            /* A feature is a ground decal (not a 3D model) when its resolved
             * art path is a DDS — see featureDecalCache. */
            auto featureIsDecal = [](const cv4engine::ArtInfo* ai) -> bool {
                if (!ai || ai->nif.size() < 4) return false;
                std::string ext = ai->nif.substr(ai->nif.size() - 4);
                for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 32;
                return ext == ".dds";
            };
            /* Load-or-fetch a decal feature's texture (assumes featureIsDecal).
             * BGFX_INVALID_HANDLE cached on failure so we don't retry. */
            auto featureDecalTex = [&](const cv4engine::ArtInfo* ai) -> bgfx::TextureHandle {
                if (!ai) return BGFX_INVALID_HANDLE;
                auto it = featureDecalCache.find(ai->nif);
                if (it != featureDecalCache.end()) return it->second;
                uint32_t tw = 0, th = 0;
                bgfx::TextureHandle tex = load_texture_from_file(ai->nif.c_str(), &tw, &th);
                featureDecalCache.emplace(ai->nif, tex);
                fprintf(stderr, "[engine] feature decal %s: %s (%ux%u)\n",
                        bgfx::isValid(tex) ? "loaded" : "FAILED",
                        ai->nif.c_str(), tw, th);
                return tex;
            };
            int featCount = 0, bonusCount = 0, peakCount = 0, hillCount = 0;
            static bool s_reported = false;
            std::map<int, int> bonusHistogram;  /* bonus index → plot count */
            int impCount = 0, routeCount = 0;
            for (const cv4_plot_snap& p : plots) {
                if (p.feature != 255)  {
                    featCount++;
                    const cv4engine::ArtInfo* fai = artDb.feature(p.feature);
                    if (featureIsDecal(fai)) featureDecalTex(fai);  /* ground-decal feature */
                    else                     ensureModel(fai);
                }
                if (p.bonusType != -1) {
                    bonusCount++;
                    if (!s_reported) bonusHistogram[p.bonusType]++;
                    ensureModel(artDb.bonus(p.bonusType));
                }
                if (p.improvementType >= 0) { impCount++;   ensureModel(artDb.improvement(p.improvementType)); }
                if (p.routeType       >= 0) { routeCount++; /* route NIFs loaded below per-plot */ }
                if (p.plotType == 0) { peakCount++; ensureModelByPath(peakModelPath, kReliefScale, peakDecalTex); }
                if (p.plotType == 1) { hillCount++; ensureModelByPath(hillModelPath, kReliefScale, hillDecalTex); }
            }
            if (!s_reported) {
                fprintf(stderr, "[engine] snapshot has %d feature, %d bonus, %d peak, %d hill, %d improvement, %d route plots; cache size=%zu\n",
                        featCount, bonusCount, peakCount, hillCount, impCount, routeCount, nifCache.size());
                for (auto& kv : bonusHistogram) {
                    const cv4engine::ArtInfo* ai = artDb.bonus(kv.first);
                    const std::string& path = ai && !ai->shaderNif.empty() ? ai->shaderNif
                                            : (ai ? ai->nif : std::string());
                    fprintf(stderr, "[engine]   bonus[%d] x%d  type='%s' path='%s'\n",
                            kv.first, kv.second,
                            ai ? ai->typeName.c_str() : "(no ai)",
                            path.c_str());
                }

                /* Missing-content audit — walk every plot's XML references and
                 * report anything that didn't render. Each missing entry is
                 * grouped by (kind, type, reason) and aggregated by plot count
                 * so the log stays compact even on large maps. Reasons:
                 *   NO_ARTINFO   — index ≥ artDb table size or artDb.lookup returned null
                 *   EMPTY_PATH   — ArtInfo has no NIF/SHADERNIF path (XML omitted it)
                 *   LOAD_FAILED  — path resolved but NifModel.load returned false /
                 *                  was a DDS-instead-of-NIF / threw during parse
                 *   NO_GEOMETRY  — NIF loaded but every submesh was skipped (see
                 *                  --nif-verbose for per-submesh skip reasons) */
                struct MissKey {
                    const char* kind;
                    int         index;
                    const char* reason;
                    bool operator<(const MissKey& o) const {
                        if (kind != o.kind)     return strcmp(kind, o.kind) < 0;
                        if (index != o.index)   return index < o.index;
                        return strcmp(reason, o.reason) < 0;
                    }
                };
                std::map<MissKey, int> missing;
                auto classify = [&](const char* kind, int idx, const cv4engine::ArtInfo* ai) {
                    if (!ai) {
                        missing[{kind, idx, "NO_ARTINFO"}]++;
                        return;
                    }
                    /* DDS-path features are ground decals (featureDecalCache),
                     * not NIFs — a valid cached texture means it rendered. */
                    if (strcmp(kind, "FEATURE") == 0 && featureIsDecal(ai)) {
                        auto dt = featureDecalCache.find(ai->nif);
                        if (dt == featureDecalCache.end() || !bgfx::isValid(dt->second))
                            missing[{kind, idx, "DECAL_LOAD_FAILED"}]++;
                        return;
                    }
                    const std::string& path = !ai->shaderNif.empty() ? ai->shaderNif : ai->nif;
                    if (path.empty()) { missing[{kind, idx, "EMPTY_PATH"}]++; return; }
                    auto it = nifCache.find(path);
                    if (it == nifCache.end() || !it->second) { missing[{kind, idx, "LOAD_FAILED"}]++; return; }
                    if (!it->second->hasGeom()) {
                        /* A model that is only an effect (a plume of smoke as an improvement)
                         * is played by the effect player: see submitAt(). */
                        if (!effectsReady) {
                            effectsReady = true;
                            effects.init([&](const std::string& type) { return artDb.effect(type); }, fxTexture);
                        }
                        cv4engine::EffectArt probe;
                        probe.nif = ai->nif; probe.own = probe.particles = true;
                        if (!effects.nodesOf(probe)) missing[{kind, idx, "NO_GEOMETRY"}]++;
                        return;
                    }
                };
                for (const cv4_plot_snap& p : plots) {
                    if (p.feature         != 255) classify("FEATURE",     p.feature,         artDb.feature(p.feature));
                    if (p.bonusType       != -1)  classify("BONUS",       p.bonusType,       artDb.bonus(p.bonusType));
                    if (p.improvementType >= 0)   classify("IMPROVEMENT", p.improvementType, artDb.improvement(p.improvementType));
                    /* Routes use CIV4RouteModelInfos + connection-aware NIF
                     * selection (artDb.findRouteModel), not the per-Type
                     * ArtInfo table — skip them in the missing audit. */
                }
                if (missing.empty()) {
                    fprintf(stderr, "[missing] (none — every referenced art-def rendered)\n");
                } else {
                    fprintf(stderr, "[missing] %zu (kind,index,reason) groups not rendered:\n",
                            missing.size());
                    for (auto& kv : missing) {
                        const cv4engine::ArtInfo* ai =
                            strcmp(kv.first.kind, "FEATURE") == 0     ? artDb.feature(kv.first.index)
                          : strcmp(kv.first.kind, "BONUS") == 0       ? artDb.bonus(kv.first.index)
                          : strcmp(kv.first.kind, "IMPROVEMENT") == 0 ? artDb.improvement(kv.first.index)
                          : strcmp(kv.first.kind, "ROUTE") == 0       ? artDb.route(kv.first.index)
                          : nullptr;
                        const std::string& path = ai && !ai->shaderNif.empty() ? ai->shaderNif
                                                : (ai ? ai->nif : std::string());
                        fprintf(stderr, "[missing]   %-11s [%3d] x%-4d  %-12s  type='%s'  path='%s'\n",
                                kv.first.kind, kv.first.index, kv.second, kv.first.reason,
                                ai ? ai->typeName.c_str() : "(no ai)",
                                path.c_str());
                    }
                }

                s_reported = true;
            }

            /* Tick all cached models once per frame (shared animation time).
             * Skip negative-cache entries (nullptr) — ensureModel() inserts
             * those for paths that failed to load (DDS-in-ModelFile, missing
             * files, etc.) so we don't retry them every frame. */
            for (auto& kv : nifCache) if (kv.second) kv.second->update(gfx.frozen ? 0.0f : frameDt);

            /* Render per-plot. World position must match WorldRenderer's
             * grid layout: cell=1.0, world origin at grid center. */
            const float cellSize  = 1.0f;
            const float worldOffX = -0.5f * gridW * cellSize;
            const float worldOffZ = -0.5f * gridH * cellSize;

            /* ── Click pick: select a unit / order a move ──
             * Forward-project every plot centre with the SAME view*proj the
             * renderer uses, pick the plot nearest the click (robust; no
             * inverse-matrix). */
            auto plotAt = [&](float px, float py, int& bestGX, int& bestGY) {
                float vp[16]; bx::mtxMul(vp, view, proj);
                float bestD2 = 1e18f; bestGX = bestGY = -1;
                for (uint32_t i = 0; i < plots.size(); ++i) {
                    int gx = (int)(i % gridW), gy = (int)(i / gridW);
                    float cx = worldOffX + (gx + 0.5f) * cellSize;
                    float cz = worldOffZ + (gy + 0.5f) * cellSize;
                    float in[4] = { cx, worldRenderer.height().at(cx, cz), cz, 1.0f }, out[4];
                    globe.bend(in[0], in[1], in[2]);
                    for (int c = 0; c < 4; ++c)
                        out[c] = in[0]*vp[c] + in[1]*vp[4+c] + in[2]*vp[8+c] + in[3]*vp[12+c];
                    if (out[3] <= 0.0001f) continue;
                    float sx = (out[0]/out[3]*0.5f + 0.5f) * (float)W;
                    float sy = (1.0f - (out[1]/out[3]*0.5f + 0.5f)) * (float)H;
                    float ex = sx - px, ey = sy - py;
                    float d2 = ex*ex + ey*ey;
                    if (d2 < bestD2) { bestD2 = d2; bestGX = gx; bestGY = gy; }
                }
            };

            /* A move is being aimed: the route to the plot under the mouse is shown (issue #1). */
            bool aimingNow = scenePath != nullptr;      /* a saved scene shows the route it holds */
            /* Help for what the mouse rests on: a widget, or the plot. */
            if (!scenePath) {
                static double nextLook = 0;
                static std::string plotKey;
                const double now = (double)SDL_GetTicks() / 1000.0;
                std::string key, act;
                static int overX = -1, overY = -1;
                static bool wasBeside = false;
                const bool beside = cv4engine::liveHudBeside();
                if (beside != wasBeside) { wasBeside = beside; overX = overY = -1; }
                auto tellOver = [&](int x, int y) {
                    if (!beside || (x == overX && y == overY)) return;
                    overX = x; overY = y;
                    engine_post_action(("ui\tover\t" + std::to_string(x) + "\t" + std::to_string(y) + "\t" +
                                        std::to_string(x < 0 ? 0 : (int)mapHeld)).c_str());
                };
                const bool onHud = cv4engine::liveHudHover((float)mouse_x, (float)mouse_y, key);
                if (onHud) tellOver(-1, -1);
                if (!onHud && !plots.empty() && gridW > 0) {
                    if (now >= nextLook || (beside && mapHeld)) {
                        nextLook = now + 0.08;
                        int gx, gy;
                        plotAt((float)mouse_x, (float)mouse_y, gx, gy);
                        plotKey = gx < 0 ? std::string()
                                : "ui\tplothelp\t" + std::to_string(gx) + "\t" + std::to_string(gy);
                        tellOver(gx, gx < 0 ? -1 : gy);
                    }
                    key = cv4engine::layerOverlayHelp((float)mouse_x, (float)mouse_y, plotKey);
                }
                /* As in the original: while the right button is held on the map with units
                 * selected, or a mode that picks a plot is on, the host is told the plot aimed
                 * at and answers with the route (PATH); -1 -1 ends it. */
                {
                    static int aimX = -1, aimY = -1;
                    static double nextAim = 0;
                    aimingNow = !onHud && !beside && !plots.empty() && gridW > 0 && cityViewX < 0 && !mapDrag
                        && cv4engine::liveHudHasSelection() && !cv4engine::liveHudScreen() && !cv4engine::liveHudPopup()
                        && ((press.on && !press.ui && press.button == SDL_BUTTON_RIGHT) || cv4engine::liveHudMode() != 0);
                    int ax = aimingNow ? aimX : -1, ay = aimingNow ? aimY : -1;
                    if (aimingNow && (now >= nextAim || aimX < 0)) {
                        nextAim = now + 0.08;
                        plotAt((float)mouse_x, (float)mouse_y, ax, ay);
                        if (ax < 0) ay = -1;
                    }
                    if (ax != aimX || ay != aimY) {
                        aimX = ax; aimY = ay;
                        engine_post_action(("ui\taim\t" + std::to_string(ax) + "\t" + std::to_string(ay)).c_str());
                    }
                }
                if (cv4engine::liveHudHelp(key, now, act)) engine_post_action(act.c_str());
                if (cv4engine::liveHudBoxTold(act)) engine_post_action(act.c_str());
                if (cv4engine::liveHudMouse((float)mouse_x, (float)mouse_y, (mouse_buttons & 1) | (mouse_buttons & 2) | (mouse_buttons & 4), wheelTold, (float)W, (float)H, now, act)) engine_post_action(act.c_str());
                wheelTold = 0;
            }

            if (pendingPickX >= 0 && !plots.empty() && gridW > 0) {
                int bestGX, bestGY;
                plotAt((float)pendingPickX, (float)pendingPickY, bestGX, bestGY);
                pendingPickX = pendingPickY = -1;
                if (bestGX >= 0) {
                    char act[80] = "";
                    const cv4engine::CityInfo* mine = nullptr;
                    if (cities && pendingPickTwice)
                        for (const cv4engine::CityInfo& c : *cities)
                            if (c.x == bestGX && c.y == bestGY && c.owner == myPlayer) mine = &c;
                    if (cv4engine::liveHudBeside()) {
                        snprintf(act, sizeof act, "ui\tplace\t%d\t%d\t%d", bestGX, bestGY, pendingPickRight ? 1 : 0);
                    } else if (int cx, cy; cv4engine::liveHudCity(cx, cy)) {
                        snprintf(act, sizeof act, "ui\tcityplot\t%d\t%d\t%d", bestGX, bestGY, pendingPickRight ? 1 : 0);
                    } else if (mine && cv4engine::liveHudMode() == 0) {
                        snprintf(act, sizeof act, "ui\tcity\t%d\t%d", mine->owner, mine->id);
                    } else if (globe.on() && !pendingPickRight && cv4engine::liveHudMode() == 0) {
                        /* On the globe a click turns that place to the front. */
                        cam.targetX = worldOffX + (bestGX + 0.5f) * cellSize;
                        cam.targetZ = worldOffZ + (bestGY + 0.5f) * cellSize;
                    } else if (pendingPickRight) {
                        if (cv4engine::liveHudHasSelection())
                            snprintf(act, sizeof act, "ui\ttarget\t%d\t%d\t1", bestGX, bestGY);
                    } else if (cv4engine::liveHudMode() != 0) {
                        snprintf(act, sizeof act, "ui\ttarget\t%d\t%d", bestGX, bestGY);
                    } else {
                        int id = -1;
                        for (const cv4_unit_snap& u : units)
                            if (u.x == bestGX && u.y == bestGY && u.owner == myPlayer &&
                                (id < 0 || (u.flags & CV4_UNIT_CENTER))) id = u.unitId;
                        snprintf(act, sizeof act, "ui\tselect\t%d\t%d", id < 0 ? -1 : 0, id);
                    }
                    if (act[0]) engine_post_action(act);
                }
            }

            /* Ownership + selection markers: a GREEN outline under each of YOUR
             * (slot-0) units so you can find/command them, plus a YELLOW outline
             * on the currently selected plot. Drawn via riverProg (vertex
             * colour). */
            static const bgfx::TextureHandle borderTex = [&] {
                /* The original's own sheet: 4x4 pieces with the glow in their alpha. */
                const std::string f = artDb.resolve("Art/Terrain/Routes/Rivers/NoRiverCurvedBorder.dds");
                uint32_t tw = 0, th = 0;
                fprintf(stderr, "[border] %s\n", f.empty() ? "no art, plain lines" : f.c_str());
                return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
            }();
            if (bgfx::isValid(riverProg)) {
                struct HV { float x, y, z; uint32_t color; float nx, ny, nz; };
                std::vector<HV> hv; std::vector<uint32_t> hi;
                auto box = [&](int gx, int gy, uint32_t col, float inset, float yy, int sides = 15, float tt = 0.018f) {
                    float cx = worldOffX + (gx + 0.5f) * cellSize;
                    float cz = worldOffZ + (gy + 0.5f) * cellSize;
                    float hq = 0.5f * cellSize - inset;
                    auto seg = [&](float x0, float z0, float x1, float z1) {
                        float dx = x1-x0, dz = z1-z0, len = sqrtf(dx*dx+dz*dz); if (len < 1e-4f) return;
                        const float nx = -dz/len*tt, nz = dx/len*tt;
                        const int parts = 8;                     /* follows hills */
                        for (int i = 0; i <= parts; ++i) {
                            const float x = x0 + dx*i/parts, z = z0 + dz*i/parts;
                            const float y = std::max(0.0f, worldRenderer.height().at(x, z)) + yy;   /* on the water */
                            const uint32_t b = (uint32_t)hv.size();
                            hv.push_back({x-nx,y,z-nz,col,0,1,0}); hv.push_back({x+nx,y,z+nz,col,0,1,0});
                            if (i) hi.insert(hi.end(), {b-2,b-1,b+1, b-2,b+1,b});
                        }
                    };
                    /* Where the line goes on in the next plot it runs to the edge. */
                    const float half = 0.5f * cellSize;
                    const float n = sides & 1 ? hq : half, e = sides & 2 ? hq : half, s = sides & 4 ? hq : half, w = sides & 8 ? hq : half;
                    if (sides & 1) seg(cx-w,cz-hq,cx+e,cz-hq);
                    if (sides & 2) seg(cx+hq,cz-n,cx+hq,cz+s);
                    if (sides & 4) seg(cx+e,cz+hq,cx-w,cz+hq);
                    if (sides & 8) seg(cx-hq,cz+s,cx-hq,cz-n);
                };
                /* (green per-unit selection boxes removed per user request) */
                /* The borders of each nation without the art for them (see below). */
                if (!bgfx::isValid(borderTex) && plots.size() == (size_t)gridW * gridH)
                    for (int p = 0; p < (int)plots.size(); ++p) {
                        const int o = plots[(size_t)p].ownerPlayer;
                        if (o < 0 || (size_t)o >= g_player_colors.size() || !g_player_colors[(size_t)o].valid
                            || !g_fog.showsPlot(plots[(size_t)p])) continue;
                        const int px = p % gridW, py = p / gridW;
                        auto ends = [&](int x, int y) {
                            if (y < 0 || y >= gridH) return false;
                            const cv4_plot_snap& q = plots[(size_t)y * gridW + (x + gridW) % gridW];
                            return q.ownerPlayer != o && g_fog.showsPlot(q);
                        };
                        const int sides = ends(px, py - 1) | ends(px + 1, py) << 1 | ends(px, py + 1) << 2 | ends(px - 1, py) << 3;
                        if (!sides || hv.size() > 120000) continue;
                        const cv4_player_color& c = g_player_colors[(size_t)o];
                        box(px, py, 0xff000000u | (uint32_t)c.primaryB << 16 | (uint32_t)c.primaryG << 8 | c.primaryR, 0.03f, 0.02f, sides, 0.028f);
                    }
                /* The grid: each plot the player knows draws two of its sides. */
                if (cv4engine::liveHudView()->mask & cv4engine::MapView::Grid)
                    for (int p = 0; p < (int)plots.size() && hv.size() < 60000; ++p) {
                        const int px = p % gridW, py = p / gridW;
                        if (!g_fog.showsPlot(plots[(size_t)p])) continue;
                        float in[4] = { worldOffX + (px + 0.5f) * cellSize, 0, worldOffZ + (py + 0.5f) * cellSize, 1 };
                        globe.bend(in[0], in[1], in[2]);
                        float c[4]; bx::vec4MulMtx(c, in, cityVp);
                        const float pad = 1.6f * std::max(fabsf(proj[0]), fabsf(proj[5]));
                        if (c[3] > 0 && fabsf(c[0]) < c[3] + pad && fabsf(c[1]) < c[3] + pad)
                            box(px, py, 0xff202020, 0.0f, 0.015f, 6, 0.008f);
                    }
                /* Areas the WorldBuilder shows: a line only where they end. */
                for (const cv4engine::MapMark& m : cv4engine::liveHudMarks()) {
                    std::vector<char> in((size_t)gridW * gridH, 0);
                    for (const auto& [first, n] : m.runs)
                        for (int i = std::max(0, first); i < first + n && i < (int)in.size(); ++i) in[i] = 1;
                    auto has = [&](int x, int y) { return x >= 0 && y >= 0 && x < gridW && y < gridH && in[(size_t)y * gridW + x]; };
                    for (int y = 0; y < gridH; ++y) for (int x = 0; x < gridW; ++x) {
                        if (!has(x, y)) continue;
                        const int sides = !has(x, y - 1) | !has(x + 1, y) << 1 | !has(x, y + 1) << 2 | !has(x - 1, y) << 3;
                        if (sides) box(x, y, m.color, 0.02f, 0.025f, sides);
                    }
                }
                if (int ax, ay; cv4engine::liveHudAim(ax, ay)) box(ax, ay, 0xff40ff40, 0.03f, 0.03f);
                if (!hv.empty()
                    && bgfx::getAvailTransientVertexBuffer((uint32_t)hv.size(), riverLayout) == hv.size()
                    && bgfx::getAvailTransientIndexBuffer((uint32_t)hi.size(), true) == hi.size()) {
                    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                    bgfx::allocTransientVertexBuffer(&tvb, (uint32_t)hv.size(), riverLayout);
                    bgfx::allocTransientIndexBuffer(&tib, (uint32_t)hi.size(), true);
                    memcpy(tvb.data, hv.data(), hv.size()*sizeof(HV));
                    memcpy(tib.data, hi.data(), hi.size()*sizeof(uint32_t));
                    float ident[16]={1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
                    bgfx::setTransform(ident);
                    bgfx::setVertexBuffer(0,&tvb); bgfx::setIndexBuffer(&tib);
                    bgfx::setState(BGFX_STATE_WRITE_RGB|BGFX_STATE_WRITE_Z|BGFX_STATE_DEPTH_TEST_LESS|BGFX_STATE_MSAA);
                    cv4engine::NifModel::bindFog();         /* for the globe */
                    bgfx::submit(0, riverProg);
                }
            }
            int selOwner = -1, selId = -1;
            cv4engine::liveHudHead(selOwner, selId);
            if (centreOnSelection) {
                centreOnSelection = false;
                for (const cv4_unit_snap& u : units)
                    if (u.owner == selOwner && u.unitId == selId) {
                        camGo.on = true;
                        camGo.x = worldOffX + (u.x + 0.5f) * cellSize; camGo.z = worldOffZ + (u.y + 0.5f) * cellSize;
                        if (testInput.on) fprintf(stderr, "[test] view to the selected unit on %d %d\n", u.x, u.y);
                        break;
                    }
            }
            int drawn = 0;
            /* Render a flat textured ground quad covering one plot footprint,
             * lifted slightly above the terrain to avoid z-fighting. Used for
             * DDS-only "decal" features (flood plains) the original engine
             * paints on the river-bank tile. Built in the NifModel vertex
             * layout and submitted via nifProg so it reuses the textured
             * model shader + s_texColor sampler. Alpha-over blend honours the
             * DDS's authored alpha mask (the bank fade). */
            /* Draw textured quads draped over the ground. Each is split into a
             * grid fine enough to follow the terrain lattice. */
            std::vector<GV> drapeV; std::vector<uint32_t> drapeI;
            auto addDraped = [&](const float (&px)[4], const float (&pz)[4],
                                 const float (&pu)[4], const float (&pv)[4],
                                 uint32_t abgr, int n) {
                const uint32_t b = (uint32_t)drapeV.size();
                for (int j = 0; j <= n; ++j)
                    for (int i = 0; i <= n; ++i) {
                        const float s = (float)i / n, t = (float)j / n;
                        const float k[4] = { (1-s)*(1-t), s*(1-t), s*t, (1-s)*t };
                        GV g{0, 0, 0, 0, 1, 0, abgr, 0, 0};
                        for (int c = 0; c < 4; ++c) {
                            g.x += k[c]*px[c]; g.z += k[c]*pz[c];
                            g.u += k[c]*pu[c]; g.v += k[c]*pv[c];
                        }
                        drapeV.push_back(g);
                    }
                for (int j = 0; j < n; ++j)
                    for (int i = 0; i < n; ++i) {
                        const uint32_t p = b + j*(n+1) + i;
                        drapeI.insert(drapeI.end(), { p, p+1, p+uint32_t(n)+2, p, p+uint32_t(n)+2, p+uint32_t(n)+1 });
                    }
            };
            /* `depth`: where it comes among the map's see-through things (mapLayerDepth, map_layers.h). */
            auto flushDraped = [&](bgfx::TextureHandle tex, float pull, uint32_t depth) {
                const bgfx::VertexLayout& nl = cv4engine::NifModel::vertexLayout();
                const uint32_t nv = (uint32_t)drapeV.size(), ni = (uint32_t)drapeI.size();
                if (nv && bgfx::isValid(tex) && bgfx::isValid(nifProg)
                    && bgfx::getAvailTransientVertexBuffer(nv, nl) == nv
                    && bgfx::getAvailTransientIndexBuffer(ni, true) == ni) {
                    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                    bgfx::allocTransientVertexBuffer(&tvb, nv, nl);
                    bgfx::allocTransientIndexBuffer(&tib, ni, true);
                    memcpy(tvb.data, drapeV.data(), nv * sizeof(GV));
                    memcpy(tib.data, drapeI.data(), ni * sizeof(uint32_t));
                    bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                    bgfx::setTexture(0, nifTexSampler, tex);
                    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS
                                 | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA,
                                                         BGFX_STATE_BLEND_INV_SRC_ALPHA)
                                 | BGFX_STATE_MSAA);
                    cv4engine::NifModel::Ground g;
                    g.conform = true; g.pull = pull; g.light = cv4engine::NifModel::LightNone;
                    cv4engine::NifModel::bindGround(g);
                    bgfx::submit(0, nifProg, depth);
                    ++drawn;
                }
                drapeV.clear(); drapeI.clear();
            };
            /* DDS-only "decal" features (flood plains) painted on the plot. */
            auto submitGroundDecal = [&](bgfx::TextureHandle tex, float cx, float cz, float) {
                const float h = 0.5f * cellSize;
                addDraped({cx-h, cx+h, cx+h, cx-h}, {cz-h, cz-h, cz+h, cz+h},
                          {0, 1, 1, 0}, {0, 0, 1, 1}, 0xffffffffu, 8);
                flushDraped(tex, 0.03f, cv4engine::mapLayerDepth("GROUND"));
            };
            /* Blob shadows: the quad named by the unit's <ShadowDef>, drawn in
             * one batch per texture after all units are placed. */
            struct ShadowArt { cv4engine::NifModel::FlatQuad q; bool ok = false; };
            static std::map<std::string, ShadowArt> shadowArt;
            static std::map<std::string, bgfx::TextureHandle> shadowTex;
            struct ShadowInst { const ShadowArt* art; float x, z, s, c, sn; };
            std::vector<ShadowInst> shadows;
            auto addUnitShadow = [&](const cv4engine::ArtInfo* ai, float x, float z, float us, float turn) {
                if (!ai || ai->shadowNif.empty() || ai->shadowScale <= 0.0f) return;
                auto it = shadowArt.find(ai->shadowNif);
                if (it == shadowArt.end()) {
                    ShadowArt a;
                    a.ok = cv4engine::NifModel::readFlatQuad(ai->shadowNif.c_str(), a.q);
                    if (a.ok && !shadowTex.count(a.q.texture)) {
                        std::string tp = artDb.findTexture(a.q.texture, ai->shadowNif);
                        uint32_t tw = 0, th = 0;
                        shadowTex[a.q.texture] = tp.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE)
                                               : load_texture_from_file(tp.c_str(), &tw, &th);
                    }
                    const bool texOk = a.ok && bgfx::isValid(shadowTex[a.q.texture]);
                    fprintf(stderr, "[unit] shadow %s: %s (%s), half width %.1f, uv %.2f,%.2f..%.2f,%.2f\n",
                            ai->shadowNif.c_str(), texOk ? "loaded" : "FAILED", a.q.texture.c_str(),
                            a.q.x[2], a.q.u[0], a.q.v[0], a.q.u[2], a.q.v[2]);
                    it = shadowArt.emplace(ai->shadowNif, a).first;
                }
                if (it->second.ok)
                    shadows.push_back({ &it->second, x, z,
                        ai->fScale * us * ai->shadowScale / cv4engine::kUnitsPerPlot,
                        cosf(turn), sinf(turn) });
            };
            float viewProj[16]; bx::mtxMul(viewProj, view, proj);
            auto toClip = [&](float x, float y, float z, float (&c)[4]) {
                globe.bend(x, y, z);
                for (int k = 0; k < 4; ++k)
                    c[k] = x*viewProj[k] + y*viewProj[4+k] + z*viewProj[8+k] + viewProj[12+k];
            };
            auto onScreen = [&](float x, float z) {
                float c[4];
                toClip(x, worldRenderer.height().at(x, z), z, c);
                /* One plot of margin, so nothing pops in at the edges. */
                const float pad = 1.6f * std::max(fabsf(proj[0]), fabsf(proj[5]));
                return c[3] > 0.0f && fabsf(c[0]) < c[3] + pad && fabsf(c[1]) < c[3] + pad;
            };
            /* The borders of each nation. A piece lies on the corner between four
             * plots and shows the edge of the land of those that have some of them. */
            if (bgfx::isValid(borderTex) && plots.size() == (size_t)gridW * gridH) {
                /* Which piece, by the quarters owned: 1 south-west, 2 south-east, 4 north-west, 8 north-east. */
                static const int8_t piece[16] = { -1, 2, 3, 1, 8, 6, -1, 10, 9, -1, 7, 11, 0, 4, 5, -1 };
                const float h = 0.5f * cellSize;
                for (int gy = 0; gy <= gridH; ++gy) for (int gx = 0; gx < gridW; ++gx) {
                    int own[4]; bool mixed = false;
                    for (int q = 0; q < 4; ++q) {
                        const int x = (gx - 1 + (q & 1) + gridW) % gridW, y = gy - 1 + (q >> 1);
                        own[q] = -2;                                     /* unknown, or off the map: no edge there */
                        if (y >= 0 && y < gridH) {
                            const cv4_plot_snap& p = plots[(size_t)y * gridW + x];
                            if (g_fog.showsPlot(p)) own[q] = p.ownerPlayer;
                        }
                        for (int k = 0; k < q; ++k) mixed |= own[k] != own[q];
                    }
                    if (!mixed) continue;
                    const float cx = worldOffX + gx * cellSize, cz = worldOffZ + gy * cellSize;
                    if (!onScreen(cx, cz)) continue;
                    for (int q = 0; q < 4; ++q) {
                        const int o = own[q];
                        if (o < 0 || (size_t)o >= g_player_colors.size() || !g_player_colors[(size_t)o].valid) continue;
                        bool before = false; int m = 0;
                        for (int k = 0; k < 4; ++k) { before |= k < q && own[k] == o; if (own[k] == o || own[k] == -2) m |= 1 << k; }
                        if (before) continue;
                        const cv4_player_color& c = g_player_colors[(size_t)o];
                        const uint32_t col = 0xff000000u | (uint32_t)c.primaryB << 16 | (uint32_t)c.primaryG << 8 | c.primaryR;
                        auto put = [&](int mask) {
                            const int t = piece[mask]; if (t < 0) return;
                            const float in = 0.75f / 512.0f, u0 = (t % 4) * 0.25f + in, u1 = (t % 4 + 1) * 0.25f - in;
                            const float v0 = (t / 4) * 0.25f + in, v1 = (t / 4 + 1) * 0.25f - in;      /* the top is north */
                            addDraped({cx-h, cx+h, cx+h, cx-h}, {cz-h, cz-h, cz+h, cz+h}, {u0, u1, u1, u0}, {v1, v1, v0, v0}, col, 8);
                        };
                        if (m == 6 || m == 9) { put(m & 3); put(m & 12); }          /* land that only meets at the corner */
                        else put(m);
                    }
                }
                flushDraped(borderTex, 0.03f, cv4engine::mapBorderDepth());
            }
            if (!effectsReady) {
                effectsReady = true;
                effects.init([&](const std::string& type) { return artDb.effect(type); }, fxTexture);
            }
            /* Models of improvements that keep trees off, and where they stand. */
            std::vector<std::pair<const cv4engine::NifModel*, std::array<float, 16>>> landClearings;
            /* Fields, cottages and farm buildings, laid out plot by plot. */
            /* The bare map: the land without what stands on it, but the cities. */
            const auto mapView = cv4engine::liveHudView();
            const bool bare = (mapView->mask & cv4engine::MapView::Bare) != 0;
            if (bgfx::isValid(nifProg) && !bare) {
                plotRenderer.unseenLight = g_fog.active() ? cv4engine::FogOfWar::kSeen : 1.0f;
                plotRenderer.inView = [&](int x, int y) { return onScreen(worldOffX + (x + 0.5f) * cellSize, worldOffZ + (y + 0.5f) * cellSize); };
                /* A hidden layer of the map's own: the land is laid out without it. */
                std::shared_ptr<const cv4engine::PlotList> landList = plotList;
                if (plotList && (!layerOn.improvements || !layerOn.resources || !layerOn.units)) {
                    static std::shared_ptr<const cv4engine::PlotList> from, made;
                    static int madeFor = -1;
                    const int without = (layerOn.improvements ? 0 : 1) | (layerOn.resources ? 0 : 2) | (layerOn.units ? 0 : 4);
                    if (from != plotList || madeFor != without) {
                        auto copy = std::make_shared<cv4engine::PlotList>(*plotList);
                        copy->plots.clear();
                        if (without & 4) copy->enemies.clear();        /* the mark under an enemy on the player's land */
                        for (cv4engine::PlotList::Plot p : plotList->plots) {
                            if (without & 1) { p.improvement = -1; p.worked = p.irrigated = false; }
                            if (without & 2) p.bonus = -1;
                            if (p.improvement >= 0 || p.bonus >= 0) copy->plots.push_back(p);
                        }
                        from = plotList; made = copy; madeFor = without;
                    }
                    landList = made;
                }
                static std::vector<cv4_plot_snap> noFeatures;
                if (!layerOn.features) { noFeatures = plots; for (cv4_plot_snap& q : noFeatures) q.feature = 255; }
                plotRenderer.update(landList, layerOn.features ? plots : noFeatures, gridW, gridH, worldRenderer.height(),
                    [&](int x, int y) {
                        return g_fog.showsPlot(plots[(size_t)y * gridW + x])
                            && onScreen(worldOffX + (x + 0.5f) * cellSize, worldOffZ + (y + 0.5f) * cellSize);
                    }, shotPath ? 1e9 : 6.0);
                plotRenderer.holdEffects(effects, artDb, worldRenderer.height());
                plotRenderer.drawGround(nifProg, nifTexSampler);     /* a mod's layers: pictures and colours on the ground */
                for (const auto* ch : plotRenderer.visible()) {
                    /* A chunk without plots of its own is of features that tile (ice). */
                    cityRenderer.draw(ch->mesh, nifProg, nifTexSampler, cv4engine::mapLayerDepth(ch->members.empty() ? "FEATURES" : "IMPROVEMENTS"));
                    for (size_t gi = 0; gi < ch->goals.size(); ++gi) {
                        const auto& g = ch->goals[gi];
                        if (!g_fog.showsPlot(plots[(size_t)g.plot]) || !onScreen(g.x, g.z)) continue;
                        static std::map<std::string, std::string> goalPaths;     /* game path -> disk */
                        cv4engine::NifModel* m = nullptr;
                        std::string nif;
                        if (g.file.empty()) {
                            const cv4engine::ArtInfo* ia = artDb.improvement(g.improvement);
                            m = ensureLandArt(ia, g.plot, false); if (ia) nif = ia->nif;
                        }
                        else {
                            auto it = goalPaths.find(g.file);
                            if (it == goalPaths.end()) it = goalPaths.emplace(g.file, artDb.resolve(g.file)).first;
                            /* Its own cache entry: the art define may scale the same file. */
                            auto ik = goalPaths.find(g.kfm);
                            if (ik == goalPaths.end()) ik = goalPaths.emplace(g.kfm, g.kfm.empty() ? std::string() : artDb.resolve(g.kfm)).first;
                            m = ensureLandModel(it->second, ik->second, 1.0f, "goal:" + g.file + g.kfm,
                                                g.play >= 0 ? g.play : landClipOf(g.plot, g.wild), g.plot);
                            nif = it->second;
                        }
                        if (!m || (!m->hasGeom() && fxOf(m, nif, true).items.empty())) continue;
                        const float a = -g.rot * cv4engine::kPi / 180.0f;
                        const float co = cosf(a) * g.scale, si = sinf(a) * g.scale;
                        const float w[16] = {
                            co,  0,       -si, 0,
                            0,   g.scale, 0,   0,
                            si,  0,       co,  0,
                            g.x, -m->yShift() * g.scale, g.z, 1,
                        };
                        cv4engine::NifModel::Ground gr;
                        gr.conform = true; gr.pull = 0.03f; gr.light = cv4engine::NifModel::LightSun;
                        if (!m->treeCuts().empty()) { std::array<float, 16> k; std::copy(w, w + 16, k.begin()); landClearings.push_back({ m, k }); }
                        m->render(w, nifProg, nifTexSampler, BGFX_INVALID_HANDLE, &gr);
                        if (g_fog.showsUnits(plots[(size_t)g.plot]))
                            holdFixture(m, nif, "goal" + std::to_string(g.plot) + "/" + std::to_string(gi), w, true);
                        ++drawn;
                    }
                }
            }
            /* Clearings among the trees, by plot. Gathered while drawing, every
             * 16th frame, and used from the next one on. */
            static std::map<int, std::vector<cv4engine::NifModel::Cut>> clearings, clearingsNext;
            static unsigned clearFrame = 0;
            static const bool noCuts = getenv("CV4_NO_CUTS") != nullptr;      /* for measuring */
            static const bool oneTreePiece = getenv("CV4_ONE_TREE_PIECE") != nullptr;   /* for comparing: the first piece on the plot's middle */
            const bool gather = !noCuts && clearFrame++ % 16 == 0;
            if (!noCuts && clearFrame % 16 == 2) { clearings.swap(clearingsNext); clearingsNext.clear(); }
            auto clear = [&](float x, float z, float r) {
                if (!gather) return;
                for (int gy = (int)floorf(z - r - worldOffZ - 0.2f); gy <= (int)floorf(z + r - worldOffZ + 0.2f); ++gy)
                    for (int gx = (int)floorf(x - r - worldOffX - 0.2f); gx <= (int)floorf(x + r - worldOffX + 0.2f); ++gx)
                        if (gx >= 0 && gy >= 0 && gx < (int)gridW && gy < (int)gridH) clearingsNext[gy * (int)gridW + gx].push_back({ x, z, r });
            };
            auto clearFor = [&](const cv4engine::NifModel* m, const float* w) {
                if (!gather) return;
                for (const auto& c : m->treeCuts())
                    clear(c.x * w[0] + c.z * w[8] + w[12], c.x * w[2] + c.z * w[10] + w[14], c.r * hypotf(w[0], w[2]));
            };
            for (const auto& g : landClearings) clearFor(g.first, g.second.data());
            if (bgfx::isValid(nifProg)) {
                for (uint32_t i = 0; i < plots.size(); ++i) {
                    const cv4_plot_snap& p = plots[i];
                    if (!g_fog.showsPlot(p)) continue;
                    int gx = (int)(i % gridW);
                    int gy = (int)(i / gridW);
                    float cx = worldOffX + (gx + 0.5f) * cellSize;
                    float cz = worldOffZ + (gy + 0.5f) * cellSize;
                    const float plotY = 0.0f;   /* the vertex shader adds the ground */
                    auto submitAt = [&](cv4engine::NifModel* m,
                                        float yOffset = 0.0f,
                                        float ySquash = 1.0f,
                                        float xzScale = 1.0f,
                                        float rotationDeg = 0.0f,
                                        float pull = 0.03f,
                                        int light = cv4engine::NifModel::LightSun,
                                        const cv4engine::ArtInfo* art = nullptr) {
                        if (!m) return;
                        /* A model without shapes may still be an effect: smoke, as an improvement or a resource. */
                        if (!m->hasGeom() && !(art && !fxOf(m, art->nif, true).items.empty())) return;
                        /* Non-uniform world-space scale + Y-axis CW rotation.
                         * The rotation is CW looking down (matches the
                         * connection-mask rotMask90CW convention used by
                         * ArtDb's road model picker). Column-major matrix. */
                        float rad = rotationDeg * 3.14159265f / 180.0f;
                        float c = cosf(rad), s = sinf(rad);
                        float w[16] = {
                            xzScale*c,  0,       -xzScale*s, 0,
                            0,          ySquash, 0,          0,
                            xzScale*s,  0,       xzScale*c,  0,
                            /* The loader stands a model on its lowest point; a quarry's or a
                             * whale's own ground is higher. */
                            cx, plotY + yOffset - m->yShift() * ySquash, cz, 1,
                        };
                        cv4engine::NifModel::Ground g;
                        g.conform = true; g.pull = pull; g.light = light;
                        if (light == cv4engine::NifModel::LightNone) {
                            auto it = clearings.find((int)i);
                            if (it != clearings.end()) g.cuts = &it->second;
                        }
                        clearFor(m, w);
                        m->render(w, nifProg, nifTexSampler, BGFX_INVALID_HANDLE, &g);
                        if (art && g_fog.showsUnits(p) && onScreen(cx, cz)) holdFixture(m, art->nif, art->typeName + std::to_string(i), w, true);
                        ++drawn;
                    };
                    /* Peaks and hills are part of the terrain mesh itself. */
                    if (p.feature != 255 && !(plotRenderer.hidesFeature((int)i) && artDb.featureSymbol(p.feature))) {
                        const cv4engine::ArtInfo* fai = artDb.feature(p.feature);
                        if (p.feature == floodPlain && waterRenderer.ok()) {}
                        else if (featureIsDecal(fai)) { if (layerOn.ground) submitGroundDecal(featureDecalTex(fai), cx, cz, plotY); }
                        else if (!bare && layerOn.features && !(fai && !fai->trees.empty() && !oneTreePiece))   /* trees: below, on the corners */
                            submitAt(ensureModel(fai), 0.0f, 1.0f, 1.0f, 0.0f, 0.03f,
                                     cv4engine::NifModel::LightNone, fai);   /* retail trees are unlit */
                    }
                    if (p.bonusType != -1 && !bare && layerOn.resources && !plotRenderer.showsBonus((int)i))
                        submitAt(ensureLandArt(artDb.bonus(p.bonusType), (int)i, true),
                                 0.0f, cv4engine::kPropScale, cv4engine::kPropScale, 0.0f, 0.03f,
                                 cv4engine::NifModel::LightSun, artDb.bonus(p.bonusType));
                    /* Improvements (farms, cottages, mines, etc.) and routes
                     * (roads, railroads) — render after features so they sit
                     * on top of grass/tile texture. */
                    if (p.improvementType >= 0 && !bare && layerOn.improvements && !plotRenderer.showsImprovement((int)i))
                        submitAt(ensureLandArt(artDb.improvement(p.improvementType), (int)i, false),
                                 0.0f, cv4engine::kPropScale, cv4engine::kPropScale, 0.0f, 0.03f,
                                 cv4engine::NifModel::LightSun, artDb.improvement(p.improvementType));
                    /* Road network: connection-aware NIF picked per plot.
                     * Civ4 routes use CIV4RouteModelInfos.xml — each entry
                     * names a NIF for one neighbour-connection pattern, with
                     * valid rotation angles. Build the plot's 8-bit
                     * "neighbours-with-same-route" mask, ask artDb for a
                     * matching model + rotation, then submit at that rot. */
                    if (p.routeType >= 0 && layerOn.routes) {
                        auto sameRoute = [&](int dgx, int dgy) -> bool {
                            int nx = gx + dgx, ny = gy + dgy;
                            if (nx < 0 || ny < 0 || nx >= (int)gridW || ny >= (int)gridH) return false;
                            return plots[(size_t)ny * gridW + nx].routeType == p.routeType;
                        };
                        /* Civ4 plot grid: gy=0 is south, gy increases north.
                         * Mask bits: N=0, NE=1, E=2, SE=3, S=4, SW=5, W=6, NW=7. */
                        uint8_t mask = 0;
                        if (sameRoute(0,  1)) mask |= 0x01;  /* N  */
                        if (sameRoute(1,  1)) mask |= 0x02;  /* NE */
                        if (sameRoute(1,  0)) mask |= 0x04;  /* E  */
                        if (sameRoute(1, -1)) mask |= 0x08;  /* SE */
                        if (sameRoute(0, -1)) mask |= 0x10;  /* S  */
                        if (sameRoute(-1,-1)) mask |= 0x20;  /* SW */
                        if (sameRoute(-1, 0)) mask |= 0x40;  /* W  */
                        if (sameRoute(-1, 1)) mask |= 0x80;  /* NW */
                        uint32_t seed = (uint32_t)((uint32_t)gx * 73856093u
                                                 ^ (uint32_t)gy * 19349663u);
                        int rotDeg = 0;
                        const cv4engine::RouteModel* rm =
                            artDb.findRouteModel(p.routeType, mask, seed, rotDeg);
                        if (rm) {
                            submitAt(ensureModelByPath(rm->nifPath, 1.0f),
                                     /*yOffset*/ 0.02f,
                                     /*ySquash*/ 1.0f,
                                     /*xzScale*/ 1.0f,
                                     /*rotation*/ (float)rotDeg,
                                     /*pull*/     0.06f);
                        }
                    }
                }
                /* Forests and the like stand on the corners between plots: a model one
                 * plot wide for each kind of trees round a corner, with trees in the
                 * quarters of the plots that have that kind (PlotRenderer::treePieces). */
                if (!bare && layerOn.features && !oneTreePiece) {
                    static std::map<std::string, std::string> treeFiles;      /* game path -> file */
                    static std::vector<cv4engine::NifModel::Cut> treeCuts;
                    for (const auto& t : plotRenderer.treePieces(artDb, plots, (int)gridW, (int)gridH,
                             [&](const cv4_plot_snap& q) { return g_fog.showsPlot(q); })) {
                        const float x = worldOffX + t.cx * cellSize, z = worldOffZ + t.cy * cellSize;
                        if (!onScreen(x, z)) continue;
                        auto f = treeFiles.find(*t.file);
                        if (f == treeFiles.end()) f = treeFiles.emplace(*t.file, artDb.resolve(*t.file)).first;
                        cv4engine::NifModel* m = ensureModelByPath(f->second, t.scale);
                        if (!m || !m->hasGeom()) continue;
                        const float w[16] = { 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  x, -m->yShift(), z, 1 };
                        cv4engine::NifModel::Ground g;
                        g.conform = true; g.pull = 0.03f; g.light = cv4engine::NifModel::LightNone;   /* retail trees are unlit */
                        treeCuts.clear();
                        bool lit = false;
                        for (int k = 0; k < t.count; ++k) {
                            auto it = clearings.find(t.plots[k]);
                            if (it != clearings.end()) treeCuts.insert(treeCuts.end(), it->second.begin(), it->second.end());
                            lit |= g_fog.showsUnits(plots[(size_t)t.plots[k]]);
                        }
                        if (!treeCuts.empty()) g.cuts = &treeCuts;
                        clearFor(m, w);
                        m->render(w, nifProg, nifTexSampler, BGFX_INVALID_HANDLE, &g);
                        if (lit) holdFixture(m, f->second, "trees" + std::to_string(t.feature) + "/" + std::to_string(t.cy * ((int)gridW + 1) + t.cx), w, true);
                        ++drawn;
                    }
                }
            }
            /* For the small map (drawMinimap): the colours of the ground, which features
             * lie on their plot as a sheet, and the ground in the window's four corners. */
            {
                g_mini.ready = worldRenderer.hasMesh();
                for (int t = 0; t < 256; ++t) {
                    const float* c = t < (int)artDb.terrainCount() ? worldRenderer.groundTint(t) : nullptr;
                    g_mini.known[t] = c != nullptr;
                    if (c) memcpy(g_mini.ground[t], c, sizeof g_mini.ground[t]);
                }
                const float* pk = worldRenderer.groundTint(-1), * hl = worldRenderer.groundTint(-2);
                g_mini.hasPeak = pk != nullptr; if (pk) memcpy(g_mini.peak, pk, sizeof g_mini.peak);
                g_mini.hasHill = hl != nullptr; if (hl) memcpy(g_mini.hill, hl, sizeof g_mini.hill);
                g_mini.sheet.assign(std::min<size_t>(255, artDb.featureCount()), 0);
                for (size_t i = 0; i < g_mini.sheet.size(); ++i)
                    if (const cv4engine::ArtInfo* f = artDb.feature((int)i)) g_mini.sheet[i] = f->tiled() ? 1 : 0;
                float back[16]; bx::mtxInverse(back, viewProj);
                static const float corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
                g_mini.hasView = gridW > 0 && gridH > 0;
                for (int k = 0; k < 4 && g_mini.hasView; ++k) {
                    float p[2][3];                      /* two points of the line of sight */
                    for (int n = 0; n < 2; ++n) {
                        const float v[3] = { corner[k][0], corner[k][1], n ? 0.9f : 0.1f };
                        float o[4];
                        for (int j = 0; j < 4; ++j) o[j] = v[0] * back[j] + v[1] * back[4 + j] + v[2] * back[8 + j] + back[12 + j];
                        for (int j = 0; j < 3; ++j) p[n][j] = o[j] / o[3];
                    }
                    const float fall = p[0][1] - p[1][1];
                    const float t = fabsf(fall) > 1e-6f ? p[0][1] / fall : -1.0f;      /* where it meets height 0 */
                    if (!(t > 0.0f && t < 1e4f)) { g_mini.hasView = false; break; }      /* looks over the horizon */
                    g_mini.view[k][0] = (p[0][0] + (p[1][0] - p[0][0]) * t - worldOffX) / cellSize;
                    g_mini.view[k][1] = (p[0][2] + (p[1][2] - p[0][2]) * t - worldOffZ) / cellSize;
                }
            }
            /* ── Cities ── houses, real buildings, name bar. */
            barHits.clear();
            /* The Great Wall: along the edge of its owner's land, wherever more
             * land of the same landmass lies beyond. A plot's edge takes four
             * segments between two towers (37 of 180 units each). */
            if (cities && layerOn.cities && bgfx::isValid(nifProg)) for (const cv4engine::CityInfo& c : *cities) {
                if (!c.greatWall || c.x < 0 || c.y < 0 || c.x >= (int)gridW || c.y >= (int)gridH) continue;
                static const std::string segFile = artDb.resolve("Art/Structures/Buildings/Great_Wall/Great_Wall_1Unit.nif");
                static const std::string towFile = artDb.resolve("Art/Structures/Buildings/Great_Wall/Great_Wall_Tower.nif");
                cv4engine::NifModel* seg = ensureModelByPath(segFile, 1.0f);
                cv4engine::NifModel* tow = ensureModelByPath(towFile, 1.0f);
                const int gw = (int)gridW, gh = (int)gridH;
                auto at = [&](int x, int y) -> int {
                    if (g_map_wrapX) x = (x + gw) % gw;
                    if (g_map_wrapY) y = (y + gh) % gh;
                    return x < 0 || y < 0 || x >= gw || y >= gh ? -1 : y * gw + x; };
                std::vector<uint8_t> land(plots.size(), 0);
                std::vector<int> todo{ at(c.x, c.y) };
                land[(size_t)todo[0]] = 1;
                while (!todo.empty()) {
                    const int p = todo.back(); todo.pop_back();
                    for (int d = 0; d < 9; ++d) {
                        const int q = at(p % gw + d % 3 - 1, p / gw + d / 3 - 1);
                        if (q >= 0 && !land[(size_t)q] && plots[(size_t)q].plotType != 3) { land[(size_t)q] = 1; todo.push_back(q); }
                    }
                }
                auto place = [&](cv4engine::NifModel* m, float x, float z, bool turned) {
                    if (!m || !m->hasGeom()) return;
                    const float co = turned ? 0.0f : 1.0f, si = turned ? 1.0f : 0.0f;
                    const float w[16] = { co, 0, -si, 0,  0, 1, 0, 0,  si, 0, co, 0,
                                          x, worldRenderer.height().at(x, z) - m->yShift(), z, 1 };
                    m->render(w, nifProg, nifTexSampler);
                    ++drawn;
                };
                std::set<std::pair<int, int>> corners;
                for (int p = 0; p < gw * gh; ++p) {
                    if (!land[(size_t)p] || plots[(size_t)p].ownerPlayer != c.owner || !g_fog.showsPlot(plots[(size_t)p])) continue;
                    const int px = p % gw, py = p / gw;
                    const float cx = worldOffX + (px + 0.5f) * cellSize, cz = worldOffZ + (py + 0.5f) * cellSize;
                    if (!onScreen(cx, cz)) continue;
                    static const int dx[4] = { 0, 1, 0, -1 }, dy[4] = { 1, 0, -1, 0 };
                    for (int d = 0; d < 4; ++d) {
                        const int q = at(px + dx[d], py + dy[d]);
                        if (q < 0 || !land[(size_t)q] || plots[(size_t)q].ownerPlayer == c.owner) continue;
                        const bool turned = dx[d] != 0;
                        for (int i = 0; i < 4; ++i) {
                            const float along = (i - 1.5f) * 37.0f / cv4engine::kUnitsPerPlot;
                            place(seg, cx + 0.5f * dx[d] + (turned ? 0 : along), cz + 0.5f * dy[d] + (turned ? along : 0), turned);
                        }
                        for (int e = 0; e < 2; ++e)
                            corners.insert({ px + (dx[d] > 0 ? 1 : dx[d] < 0 ? 0 : e), py + (dy[d] > 0 ? 1 : dy[d] < 0 ? 0 : e) });
                    }
                }
                for (const auto& k : corners) place(tow, worldOffX + k.first * cellSize, worldOffZ + k.second * cellSize, false);
            }
            /* The colours the chosen layer of the far view gives the plots (layer_overlay.cpp). */
            if (cityViewX < 0 && !scenePath)
                cv4engine::layerOverlayTint(cityVp, (float)W, (float)H, (int)gridW, (int)gridH, (camLent ? camOwn : cam).zoom >= kFarView,
                                            [&](float x, float z) { return worldRenderer.height().at(x, z); });
            /* The strategy layer's lines (issue #20): the player's own drawing on the map, in the
             * player's colour. Cut into pieces so that they follow the globe. A line of no length is
             * the corner the next line starts from. */
            if (cityViewX < 0) {
                const std::vector<int> sl = cv4engine::liveHudStrategyLines();
                ImDrawList* dl = ImGui::GetBackgroundDrawList();
                for (size_t i = 0; i + 4 < sl.size(); i += 5) {
                    ImU32 col = IM_COL32(255, 255, 255, 235);
                    const int o = sl[i + 4];
                    if (o >= 0 && (size_t)o < g_player_colors.size() && g_player_colors[(size_t)o].valid)
                        col = IM_COL32(g_player_colors[(size_t)o].primaryR, g_player_colors[(size_t)o].primaryG, g_player_colors[(size_t)o].primaryB, 235);
                    const float x1 = worldOffX + (sl[i] + 0.5f) * cellSize, z1 = worldOffZ + (sl[i + 1] + 0.5f) * cellSize;
                    const float x2 = worldOffX + (sl[i + 2] + 0.5f) * cellSize, z2 = worldOffZ + (sl[i + 3] + 0.5f) * cellSize;
                    std::vector<ImVec2> pts;
                    const int pieces = 16;
                    for (int k = 0; k <= pieces; ++k) {
                        const float t = (float)k / pieces, x = x1 + (x2 - x1) * t, z = z1 + (z2 - z1) * t;
                        float cl[4]; toClip(x, std::max(0.0f, worldRenderer.height().at(x, z)) + 0.05f, z, cl);
                        if (cl[3] <= 0.0f) { pts.clear(); break; }
                        pts.push_back(ImVec2((0.5f + 0.5f * cl[0] / cl[3]) * W, (0.5f - 0.5f * cl[1] / cl[3]) * H));
                    }
                    if (pts.empty()) continue;
                    if (x1 == x2 && z1 == z2) { dl->AddCircleFilled(pts[0], 5.0f, col); dl->AddCircle(pts[0], 6.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f); continue; }
                    dl->AddPolyline(pts.data(), (int)pts.size(), IM_COL32(0, 0, 0, 160), 0, 5.0f);
                    dl->AddPolyline(pts.data(), (int)pts.size(), col, 0, 3.0f);
                    dl->AddCircleFilled(pts.front(), 4.0f, col); dl->AddCircleFilled(pts.back(), 4.0f, col);
                }
            }
            /* Names on the map, below the city bars. Like those they do not
             * grow past their size at the normal zoom. */
            if (cityViewX < 0 && (!bare || cv4engine::liveHudStrategy()) && layerOn.signs) for (const cv4engine::MapSign& s : cv4engine::liveHudSigns()) {
                if (s.x < 0 || s.y < 0 || s.x >= (int)gridW || s.y >= (int)gridH) continue;
                if (!g_fog.showsPlot(plots[(size_t)s.y * gridW + s.x])) continue;
                const float x = worldOffX + (s.x + 0.5f) * cellSize, z = worldOffZ + (s.y + 0.5f) * cellSize;
                if (!onScreen(x, z)) continue;
                float cl[4]; toClip(x, std::max(0.0f, worldRenderer.height().at(x, z)), z, cl);
                if (cl[3] <= 0.0f) continue;
                const float perUnit = proj[5] * 0.5f * H / cv4engine::kUnitsPerPlot;
                float k = std::min(cv4engine::cityBarScale(cam.zoom) * perUnit / cl[3],
                                         cv4engine::cityBarScale(cv4engine::kCameraDefault) * perUnit / cv4engine::kCameraDefault);
                /* With the strategy layer they stay readable from far out (ours: the original's size there has not been read). */
                if (cv4engine::liveHudStrategy() && cam.zoom >= kFarView)
                    k = 0.8f * cv4engine::cityBarScale(cv4engine::kCameraDefault) * perUnit / cv4engine::kCameraDefault;
                float frame[3] = { 1.0f, 0.984f, 1.0f };
                if (s.owner >= 0 && (size_t)s.owner < g_player_colors.size() && g_player_colors[(size_t)s.owner].valid) {
                    const cv4_player_color& pc = g_player_colors[(size_t)s.owner];
                    frame[0] = pc.primaryR / 255.0f; frame[1] = pc.primaryG / 255.0f; frame[2] = pc.primaryB / 255.0f;
                }
                cityRenderer.drawSign(s.text, frame, (0.5f + 0.5f * cl[0] / cl[3]) * W, (0.5f - 0.5f * cl[1] / cl[3]) * H, k);
            }
            if (cities && layerOn.cities && bgfx::isValid(nifProg)) {
                std::vector<const cv4engine::CityInfo*> bars;
                for (const cv4engine::CityInfo& c : *cities) {
                    if (c.x < 0 || c.y < 0 || c.x >= (int)gridW || c.y >= (int)gridH) continue;
                    if (!g_fog.showsPlot(plots[(size_t)c.y * gridW + c.x])) continue;
                    const float cx = worldOffX + (c.x + 0.5f) * cellSize;
                    const float cz = worldOffZ + (c.y + 0.5f) * cellSize;
                    if (!onScreen(cx, cz)) continue;
                    bars.push_back(&c);
                    /* CvPlot::getAqueductSourceWeight. A lake is water of at most nine plots. */
                    auto feeds = [&](int dx, int dy) -> float {
                        const int x0 = c.x + dx, y0 = c.y + dy;
                        if (x0 < 0 || y0 < 0 || x0 >= (int)gridW || y0 >= (int)gridH) return 0.0f;
                        const cv4_plot_snap& q = plots[(size_t)y0 * gridW + x0];
                        if (q.plotType == 0) return 1.0f;
                        if (q.plotType == 3) {
                            std::vector<int> lake{ y0 * (int)gridW + x0 };
                            for (size_t k = 0; k < lake.size() && lake.size() <= 9; ++k)
                                for (int d = 0; d < 9; ++d) {
                                    const int nx = lake[k] % (int)gridW + d % 3 - 1, ny = lake[k] / (int)gridW + d / 3 - 1;
                                    if (nx < 0 || ny < 0 || nx >= (int)gridW || ny >= (int)gridH) continue;
                                    const int n = ny * (int)gridW + nx;
                                    if (plots[(size_t)n].plotType == 3 && std::find(lake.begin(), lake.end(), n) == lake.end()) lake.push_back(n);
                                }
                            return lake.size() <= 9 ? 1.0f : 0.0f;
                        }
                        if (q.feature != 255)
                            if (const cv4engine::ArtInfo* f = artDb.feature(q.feature))
                                if (f->typeName.find("OASIS") != std::string::npos || f->typeName.find("ETERNAL") != std::string::npos) return 1.0f;
                        return q.plotType == 1 ? 0.67f : 0.0f;
                    };
                    const auto* cm = cityRenderer.mesh(c, cx, cz, worldRenderer.height(), feeds);
                    if (!cm) continue;
                    for (const auto& q : cm->cuts) clear(q.x, q.z, q.r);
                    cityRenderer.draw(*cm, nifProg, nifTexSampler, cv4engine::mapLayerDepth("CITIES"));
                    int bi = 0;
                    for (const auto& b : cm->buildings) {
                        ++bi;
                        cv4engine::NifModel* m = ensureModelByPath(b.art->nif, b.art->fScale);
                        if (!m || !m->hasGeom()) continue;
                        /* The largest slot is 0.36 plots; a few art entries are
                         * spell effects several plots wide. */
                        if (m->poseExtent() * b.scale > 0.9f) continue;
                        /* The loader lifts a model onto its lowest point; here
                         * that is a foundation, which belongs in the ground. */
                        const float a = -b.rot * cv4engine::kPi / 180.0f;
                        const float co = cosf(a) * b.scale, si = sinf(a) * b.scale;
                        const float w[16] = {
                            co,  0,       -si, 0,
                            0,   b.scale, 0,   0,
                            si,  0,       co,  0,
                            b.x, b.y - m->yShift() * b.scale, b.z, 1,
                        };
                        m->render(w, nifProg, nifTexSampler);
                        if (g_fog.showsUnits(plots[(size_t)c.y * gridW + c.x]))
                            holdFixture(m, b.art->nif, "b" + std::to_string(c.y * gridW + c.x) + "/" + std::to_string(bi) + b.art->nif, w, false);
                        ++drawn;
                    }
                }
                /* Bars nearer the camera cover those behind them. They hang on a
                 * card 300 units towards the camera, always facing it, so on
                 * screen they are plain scaled pictures. */
                std::sort(bars.begin(), bars.end(), [&](const auto* a, const auto* b) {
                    return a->x * camHeadSin + a->y * camHeadCos > b->x * camHeadSin + b->y * camHeadCos; });
                float inv[16]; bx::mtxInverse(inv, view);
                const float barScale = cv4engine::cityBarScale(cam.zoom) / cv4engine::kUnitsPerPlot;
                const float normalBar = cv4engine::cityBarScale(cv4engine::kCameraDefault) / cv4engine::kUnitsPerPlot * proj[5]
                                      / (cv4engine::kCameraDefault - 300.0f / cv4engine::kUnitsPerPlot) * 0.5f * H;
                for (const cv4engine::CityInfo* c : bars) {
                    float p[3] = { worldOffX + (c->x + 0.5f) * cellSize, 0,
                                   worldOffZ + (c->y + 0.5f) * cellSize };
                    p[1] = std::max(0.0f, worldRenderer.height().at(p[0], p[2]));
                    p[0] -= camHeadSin * cv4engine::cityBarOffset(cam.zoom) / cv4engine::kUnitsPerPlot;
                    p[2] -= camHeadCos * cv4engine::cityBarOffset(cam.zoom) / cv4engine::kUnitsPerPlot;
                    float d[3] = { inv[12] - p[0], inv[13] - p[1], inv[14] - p[2] };
                    const float len = sqrtf(d[0]*d[0] + d[1]*d[1] + d[2]*d[2]);
                    for (int k = 0; k < 3; ++k) p[k] += d[k] / len * std::min(300.0f / cv4engine::kUnitsPerPlot, 0.5f * len);
                    float cl[4]; toClip(p[0], p[1], p[2], cl);
                    if (cl[3] <= 0.0f) continue;
                    cv4engine::CityRenderer::Colours col;
                    if (c->owner >= 0 && (size_t)c->owner < g_player_colors.size() && g_player_colors[(size_t)c->owner].valid) {
                        const cv4_player_color& pc = g_player_colors[(size_t)c->owner];
                        const uint8_t v[6] = { pc.primaryR, pc.primaryG, pc.primaryB, pc.secondaryR, pc.secondaryG, pc.secondaryB };
                        for (int k = 0; k < 3; ++k) { col.primary[k] = v[k] / 255.0f; col.secondary[k] = v[3+k] / 255.0f; }
                    }
                    if (cityViewX >= 0) continue;          /* the city screen shows no bars */
                    const float bx = (0.5f + 0.5f * cl[0] / cl[3]) * W, by = (0.5f - 0.5f * cl[1] / cl[3]) * H;
                    /* Zooming in does not enlarge it beyond its size at the normal zoom. */
                    const float bk = std::min(barScale * proj[5] / cl[3] * 0.5f * H, normalBar);
                    cityRenderer.drawBar(*c, col, bx, by, bk);
                    if (c->owner == myPlayer)
                        barHits.push_back({c->owner, c->id, bx - 95 * bk, by - 6 * bk, bx + 126 * bk, by + 38 * bk});
                }
            }
            /* The marked plot again, fainter, over hills and city bars that hide it. */
            if (int ax, ay; cv4engine::liveHudAim(ax, ay)) {
                const float cx = worldOffX + (ax + 0.5f) * cellSize, cz = worldOffZ + (ay + 0.5f) * cellSize, h = 0.5f * cellSize - 0.03f;
                const float qx[5] = { cx-h, cx+h, cx+h, cx-h, cx-h }, qz[5] = { cz-h, cz-h, cz+h, cz+h, cz-h };
                std::vector<ImVec2> line;
                bool front = true;
                for (int i = 0; i < 32; ++i) {
                    const float s = (i % 8) / 8.0f, x = qx[i/8] + (qx[i/8+1] - qx[i/8]) * s, z = qz[i/8] + (qz[i/8+1] - qz[i/8]) * s;
                    float c[4]; toClip(x, worldRenderer.height().at(x, z) + 0.03f, z, c);
                    front = front && c[3] > 0.0f;
                    line.push_back(ImVec2((0.5f + 0.5f * c[0] / c[3]) * W, (0.5f - 0.5f * c[1] / c[3]) * H));
                }
                if (front) ImGui::GetBackgroundDrawList()->AddPolyline(line.data(), (int)line.size(), IM_COL32(64, 255, 64, 130), ImDrawFlags_Closed, 2.0f);
            }
            /* Plots the rules mark for the selection (CvGame::updateColoredPlots): an area gets a faint fill and
             * a line along its edge (the reach of a ranged unit, a city's work area), a single plot a ring. */
            if (const std::vector<cv4engine::PlotMarks> marks = cv4engine::liveHudPlotMarks(); !marks.empty()) {
                static const bgfx::TextureHandle plainTex = [] { const uint32_t w = 0xffffffffu;
                    return bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(&w, 4)); }();
                static const bgfx::TextureHandle markRing = [&] {
                    const std::string f = artDb.resolve("Art/Units/Selection Effect/GroundSelectionWaypoint.dds");
                    uint32_t tw = 0, th = 0;
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                auto tint = [](uint32_t rgba, float alpha) {      /* rrggbbaa -> the vertex colour's order */
                    const uint32_t a = (uint32_t)(std::min(1.0f, alpha) * 255.0f);
                    return a << 24 | (rgba >> 8 & 255) << 16 | (rgba >> 16 & 255) << 8 | (rgba >> 24 & 255);
                };
                for (const cv4engine::PlotMarks& m : marks) {
                    if (m.style >= 0) {
                        for (size_t i = 0; i + 1 < m.plots.size(); i += 2) {
                            const int px = m.plots[i], py = m.plots[i + 1];
                            if (px < 0 || py < 0 || px >= gridW || py >= gridH) continue;
                            const float cx = worldOffX + (px + 0.5f) * cellSize, cz = worldOffZ + (py + 0.5f) * cellSize, r = 0.46f * cellSize;
                            for (int twice = 0; twice < 2 && bgfx::isValid(markRing); ++twice)
                                addDraped({cx-r, cx+r, cx+r, cx-r}, {cz-r, cz-r, cz+r, cz+r}, {0, 1, 1, 0}, {0, 0, 1, 1}, tint(m.rgba, 1.0f), 4);
                        }
                        if (bgfx::isValid(markRing)) flushDraped(markRing, 0.05f, cv4engine::kDrawSky - 2);
                        continue;
                    }
                    std::set<std::pair<int, int>> in;
                    for (size_t i = 0; i + 1 < m.plots.size(); i += 2) in.insert({m.plots[i], m.plots[i + 1]});
                    const float t = 0.07f * cellSize;             /* the line's width */
                    for (const auto& p : in) {
                        if (p.first < 0 || p.second < 0 || p.first >= gridW || p.second >= gridH) continue;
                        const float x0 = worldOffX + p.first * cellSize, z0 = worldOffZ + p.second * cellSize, x1 = x0 + cellSize, z1 = z0 + cellSize;
                        addDraped({x0, x1, x1, x0}, {z0, z0, z1, z1}, {0, 1, 1, 0}, {0, 0, 1, 1}, tint(m.rgba, 0.13f), 4);
                        const uint32_t edge = tint(m.rgba, 0.9f);
                        if (!in.count({p.first - 1, p.second})) addDraped({x0, x0 + t, x0 + t, x0}, {z0, z0, z1, z1}, {0, 1, 1, 0}, {0, 0, 1, 1}, edge, 4);
                        if (!in.count({p.first + 1, p.second})) addDraped({x1 - t, x1, x1, x1 - t}, {z0, z0, z1, z1}, {0, 1, 1, 0}, {0, 0, 1, 1}, edge, 4);
                        if (!in.count({p.first, p.second - 1})) addDraped({x0, x1, x1, x0}, {z0, z0, z0 + t, z0 + t}, {0, 1, 1, 0}, {0, 0, 1, 1}, edge, 4);
                        if (!in.count({p.first, p.second + 1})) addDraped({x0, x1, x1, x0}, {z1 - t, z1 - t, z1, z1}, {0, 1, 1, 0}, {0, 0, 1, 1}, edge, 4);
                    }
                    flushDraped(plainTex, 0.05f, cv4engine::kDrawSky - 2);
                }
            }
            /* The route of the move being aimed (issue #1): the original's waypoint ring
             * (ART_UNITGROUP_WAYPOINTSELECTION: Selection_Waypoint.nif is this texture on a
             * flat square) on each plot of it, larger where a turn ends, and there the
             * number of the turn. */
            if (const std::vector<int> route = cv4engine::liveHudPath(); aimingNow && route.size() >= 3) {
                static const bgfx::TextureHandle ringTex = [&] {
                    const std::string f = artDb.resolve("Art/Units/Selection Effect/GroundSelectionWaypoint.dds");
                    uint32_t tw = 0, th = 0;
                    fprintf(stderr, "[path] waypoint ring: %s\n", f.empty() ? "no art, plain dots" : f.c_str());
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                const int steps = (int)route.size() / 3;
                ImDrawList* dl = ImGui::GetBackgroundDrawList();
                for (int i = 0; i < steps; ++i) {
                    const int px = route[(size_t)i * 3], py = route[(size_t)i * 3 + 1], turn = route[(size_t)i * 3 + 2];
                    if (px < 0 || py < 0 || px >= gridW || py >= gridH) continue;
                    const bool ends = i + 1 == steps || route[(size_t)i * 3 + 5] != turn;
                    const float cx = worldOffX + (px + 0.5f) * cellSize, cz = worldOffZ + (py + 0.5f) * cellSize;
                    const float r = (ends ? 0.36f : 0.2f) * cellSize;
                    /* Twice: the art is faint, and the route must show on any ground. */
                    for (int twice = 0; twice < 2 && bgfx::isValid(ringTex); ++twice)
                        addDraped({cx-r, cx+r, cx+r, cx-r}, {cz-r, cz-r, cz+r, cz+r}, {0, 1, 1, 0}, {0, 0, 1, 1}, 0xffffffffu, 4);
                    float c[4], e[4];
                    const float y = std::max(0.0f, worldRenderer.height().at(cx, cz)) + 0.03f;
                    toClip(cx, y, cz, c); toClip(cx + r * camHeadCos, y, cz - r * camHeadSin, e);
                    if (c[3] <= 0.0f || e[3] <= 0.0f) continue;
                    const ImVec2 at((0.5f + 0.5f * c[0] / c[3]) * W, (0.5f - 0.5f * c[1] / c[3]) * H);
                    const float wide = fabsf((0.5f + 0.5f * e[0] / e[3]) * W - at.x);     /* the ring's radius on screen */
                    if (!bgfx::isValid(ringTex)) {
                        dl->AddCircleFilled(at, std::max(3.0f, wide * 0.5f), IM_COL32(40, 40, 60, 160));
                        dl->AddCircle(at, std::max(3.0f, wide * 0.5f), IM_COL32(235, 235, 235, 230), 0, 2.0f);
                    }
                    if (ends) {
                        const std::string t = std::to_string(turn);
                        const float size = std::min(std::max(wide * 0.9f, 13.0f), 40.0f);
                        const ImVec2 ts = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, t.c_str());
                        const ImVec2 p(at.x - ts.x * 0.5f, at.y - ts.y * 0.5f);
                        for (int k = 0; k < 4; ++k)
                            dl->AddText(ImGui::GetFont(), size, ImVec2(p.x + (k & 1 ? 1.0f : -1.0f), p.y + (k & 2 ? 1.0f : -1.0f)), IM_COL32(0, 0, 0, 255), t.c_str());
                        dl->AddText(ImGui::GetFont(), size, p, IM_COL32(255, 255, 255, 255), t.c_str());
                    }
                }
                if (bgfx::isValid(ringTex)) flushDraped(ringTex, 0.06f, cv4engine::kDrawSky - 1);      /* over all that is painted on the ground */
            }
            /* Far out the original fades in its layer of clouds (issue #20). CIV4DetailManager.xml,
             * DF_SKY (Beyond the Sword's file): nothing up to 6000 units from the camera, all of it from 6400 on. The art is
             * ART_GLOBEVIEW_CLOUDS, once round the world, GLOBE_SKY_HEIGHT (65 units) up. */
            if (const float sky = std::min(1.0f, (cam.zoom * cv4engine::kUnitsPerPlot - 6000.0f) / 400.0f);
                sky > 0.0f && !camLent && cityViewX < 0 && bgfx::isValid(nifProg) && gridW > 0 && gridH > 0) {
                static const bgfx::TextureHandle cloudTex = [&] {
                    const std::string f = artDb.resolve("Art/Terrain/Sky/Clouds01.dds");
                    uint32_t tw = 0, th = 0;
                    fprintf(stderr, "[clouds] %s\n", f.empty() ? "no art" : f.c_str());
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                /* Their shadows on the ground: ART_GLOBEVIEW_CLOUD_SHADOWS, black and at most a quarter
                 * solid, moving with the clouds (the original gives both the same shift, 0x469bc4),
                 * GLOBE_LANDSCAPE_BIAS (5 units) up. */
                static const bgfx::TextureHandle shadeTex = [&] {
                    const std::string f = artDb.resolve("Art/Terrain/Sky/Clouds01decal.dds");
                    uint32_t tw = 0, th = 0;
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                const bgfx::VertexLayout& nl = cv4engine::NifModel::vertexLayout();
                /* Flat it is one piece; on the globe it bends with the land, so it is cut finer. */
                const int cloudN = globe.on() ? 32 : 1;
                const uint32_t cloudNV = (uint32_t)(cloudN + 1) * (cloudN + 1), cloudNI = (uint32_t)cloudN * cloudN * 6;
                for (int layer = 0; layer < 2; ++layer)
                if (const bgfx::TextureHandle layerTex = layer ? shadeTex : cloudTex;
                    bgfx::isValid(layerTex) && bgfx::getAvailTransientVertexBuffer(cloudNV, nl) == cloudNV
                    && bgfx::getAvailTransientIndexBuffer(cloudNI, true) == cloudNI) {
                    const float x0 = worldOffX, x1 = worldOffX + gridW * cellSize, z0 = worldOffZ, z1 = worldOffZ + gridH * cellSize;
                    const float up = (layer ? 5.0f : 65.0f) / cv4engine::kUnitsPerPlot;
                    const float drift = fmodf((float)SDL_GetTicks() * 0.000002f, 1.0f);     /* they wander east, slowly */
                    const uint32_t col = (uint32_t)(sky * 255.0f) << 24 | 0xffffffu;
                    const GV v4[4] = { {x0, up, z0, 0, 1, 0, col, 0 - drift, 1}, {x1, up, z0, 0, 1, 0, col, 1 - drift, 1},
                                       {x1, up, z1, 0, 1, 0, col, 1 - drift, 0}, {x0, up, z1, 0, 1, 0, col, 0 - drift, 0} };
                    const uint32_t ix4[6] = { 0, 1, 2, 0, 2, 3 };
                    std::vector<GV> v(v4, v4 + 4); std::vector<uint32_t> ix(ix4, ix4 + 6);
                    if (cloudN > 1) {
                        v.clear(); ix.clear();
                        for (int j = 0; j <= cloudN; ++j) for (int i = 0; i <= cloudN; ++i) {
                            const float s = (float)i / cloudN, t = (float)j / cloudN;
                            v.push_back({ x0 + (x1 - x0) * s, up, z0 + (z1 - z0) * t, 0, 1, 0, col, s - drift, 1.0f - t });
                        }
                        for (int j = 0; j < cloudN; ++j) for (int i = 0; i < cloudN; ++i) {
                            const uint32_t a = (uint32_t)(j * (cloudN + 1) + i), b = a + 1, d = a + cloudN + 1, c = d + 1;
                            ix.insert(ix.end(), { a, b, c, a, c, d });
                        }
                    }
                    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                    bgfx::allocTransientVertexBuffer(&tvb, cloudNV, nl);
                    bgfx::allocTransientIndexBuffer(&tib, cloudNI, true);
                    memcpy(tvb.data, v.data(), v.size() * sizeof(GV)); memcpy(tib.data, ix.data(), ix.size() * 4);
                    float ident[16] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
                    bgfx::setTransform(ident);
                    bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                    bgfx::setTexture(0, nifTexSampler, layerTex, 0);                         /* repeats */
                    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA
                                 | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
                    cv4engine::NifModel::Ground g;
                    g.light = cv4engine::NifModel::LightNone;       /* the fog of war hides them like the land */
                    cv4engine::NifModel::bindGround(g);
                    bgfx::submit(0, nifProg, cv4engine::kDrawSky);
                }
            }
            /* The ice caps of a round world (issue #20). The original makes them itself (0x44c4d0 to
             * 0x44d4e0) and lays ART_GLOBEVIEW_ICECAP_NORTH / _SOUTH on them (_EAST / _WEST for a
             * world that goes round the other way), all one picture, WorldCapIce.dds. They are the
             * one thing in the far view with a light of its own: GLOBE_MATERIAL_AMBIENT_DAMPING 0.15
             * and GLOBE_MATERIAL_DIFFUSE_DAMPING 1.0 on white (0x468e5b). The GLOBE_SPOTLIGHT_ values
             * of CIV4DetailManager.xml are not read by the program. The caps' curve (view_math.h,
             * globeCap) and how the picture lies on it are ours. They come in as the world rolls up. */
            if (globe.on() && !camLent && cityViewX < 0 && bgfx::isValid(nifProg) && gridW > 0 && gridH > 0) {
                static const bgfx::TextureHandle capTex = [&] {
                    const std::string f = artDb.resolve("Art/Terrain/Features/WorldCap/WorldCapIce.dds");
                    uint32_t tw = 0, th = 0;
                    fprintf(stderr, "[caps] %s\n", f.empty() ? "no art" : f.c_str());
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                const bgfx::VertexLayout& nl = cv4engine::NifModel::vertexLayout();
                const int nu = 96, nv = 24;
                const uint32_t capNV = (uint32_t)(nu + 1) * (nv + 1), capNI = (uint32_t)nu * nv * 6;
                const float halfAcross = globe.u[2][0];
                const float reach = cv4engine::globeCapReach(globe);
                /* There as soon as the world starts to roll up, so that nothing black shows beyond the map's edge. */
                const float shown = std::max(0.0f, std::min(1.0f, globeMorph / 0.43f * 12.0f));
                /* The picture is eight times as wide as high and goes once round the world. Its clear
                 * ragged edge lies a little inside the map, unstretched, so that the ice comes over the
                 * outermost sea; the ice above it is drawn out over the rest of the cap, to the pole.
                 * The picture's upper third, which darkens to black, is left out: laid on the cap it
                 * was a black hole at each pole (the user, 2027-01-01). */
                const float strip = 2.0f * halfAcross / 8.0f, inset = 0.25f * strip;
                /* From the viewer's side, so that both poles shade off alike towards the globe's rim. The
                 * original's 0.15 of ambient light left the far pole nearly black under this light: 0.3. */
                const float sun[3] = { 0.25f / 1.0025f, 0.95f / 1.0025f, 0.2f / 1.0025f };
                const float front = (globe.u[4][3] + halfAcross) * globe.u[0][1];               /* the angle looked at */
                for (int end = 0; end < 2 && shown > 0.0f && reach > 0.0f; ++end)
                if (bgfx::isValid(capTex) && bgfx::getAvailTransientVertexBuffer(capNV, nl) == capNV
                    && bgfx::getAvailTransientIndexBuffer(capNI, true) == capNI) {
                    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                    bgfx::allocTransientVertexBuffer(&tvb, capNV, nl);
                    bgfx::allocTransientIndexBuffer(&tib, capNI, true);
                    GV* v = (GV*)tvb.data; uint32_t* ix = (uint32_t*)tib.data;
                    for (int j = 0; j <= nv; ++j) for (int i = 0; i <= nu; ++i) {
                        const float s = (float)i / nu, t = (float)j / nv;
                        const float angle = front + (2.0f * s - 1.0f) * cv4engine::kPi;     /* right round: the sides are closed too */
                        const float beyond = (reach + inset) * t * t - inset;               /* more rings where the picture is */
                        /* Down the picture: 1 its clear edge, 0.7 where the plain ice begins, 0.38 where it starts to darken. */
                        const float in = beyond + inset, edge = 0.3f * strip;
                        const float down = in < edge ? 1.0f - in / strip : 0.7f - 0.32f * (in - edge) / std::max(1e-4f, reach + inset - edge);
                        float at[3], n[3];
                        cv4engine::globeCap(globe, end, angle, beyond, 5.0f / cv4engine::kUnitsPerPlot, at, n);   /* GLOBE_LANDSCAPE_BIAS */
                        const float lit = std::max(0.0f, n[0]*sun[0] + n[1]*sun[1] + n[2]*sun[2]);
                        const uint32_t g = (uint32_t)(255.0f * std::min(1.0f, 0.3f + 0.7f * lit));
                        const uint32_t col = (uint32_t)(shown * 255.0f) << 24 | g << 16 | g << 8 | g;
                        *v++ = { at[0], at[1], at[2], n[0], n[1], n[2], col,
                                 angle / (globe.u[0][1] * 2.0f * halfAcross), down };
                    }
                    for (int j = 0; j < nv; ++j) for (int i = 0; i < nu; ++i) {
                        const uint32_t a = (uint32_t)(j * (nu + 1) + i), b = a + 1, d = a + nu + 1, c = d + 1;
                        const uint32_t q[6] = { a, b, c, a, c, d };
                        memcpy(ix, q, sizeof q); ix += 6;
                    }
                    float ident[16] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
                    bgfx::setTransform(ident);
                    bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                    bgfx::setTexture(0, nifTexSampler, capTex, BGFX_SAMPLER_V_CLAMP);    /* repeats round the world only */
                    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA
                                 | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
                    cv4engine::NifModel::Ground g;
                    g.light = cv4engine::NifModel::LightNone; g.fog = false;
                    cv4engine::NifModel::setGlobe(nullptr);                              /* its places are on the globe already */
                    cv4engine::NifModel::bindGround(g);
                    cv4engine::NifModel::setGlobe(&globe.u[0][0]);
                    bgfx::submit(0, nifProg, cv4engine::kDrawSky);
                }
            }
            /* The stars behind a round world (ART_GLOBEVIEW_NIGHTSKY: one ball with NightSky.dds on it,
             * which the original lays on its side, 0x46bd40). They come with DF_SKY like the clouds.
             * The ball is ours, round the eye, and drawn after the world, where the world left room;
             * it turns as the globe is spun, by the angle the globe turns. */
            if (const float sky = std::min(1.0f, (cam.zoom * cv4engine::kUnitsPerPlot - 6000.0f) / 400.0f);
                sky > 0.0f && roundWorld && !camLent && cityViewX < 0 && bgfx::isValid(nifProg)) {
                static const bgfx::TextureHandle starTex = [&] {
                    const std::string f = artDb.resolve("Art/Terrain/Features/WorldCap/NightSky.dds");
                    uint32_t tw = 0, th = 0;
                    fprintf(stderr, "[stars] %s\n", f.empty() ? "no art" : f.c_str());
                    return f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                }();
                const bgfx::VertexLayout& nl = cv4engine::NifModel::vertexLayout();
                const int nu = 32, nv = 16;
                /* How often the picture repeats on the ball has not been read from the model: 16 x 8
                 * shows its stars about as large as they are painted. */
                const float starsRound = 16.0f, starsDown = 8.0f;
                const uint32_t starNV = (uint32_t)(nu + 1) * (nv + 1), starNI = (uint32_t)nu * nv * 6;
                if (bgfx::isValid(starTex) && bgfx::getAvailTransientVertexBuffer(starNV, nl) == starNV
                    && bgfx::getAvailTransientIndexBuffer(starNI, true) == starNI) {
                    float inv[16]; bx::mtxInverse(inv, view);
                    const float r = 3.0f * cam.zoom;                                    /* inside the far plane, 4 x */
                    const float turn = globe.on() ? globe.u[4][3] * globe.u[0][1] / (2.0f * cv4engine::kPi) : 0.0f;
                    const uint32_t col = (uint32_t)(sky * 255.0f) << 24 | 0xffffffu;
                    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                    bgfx::allocTransientVertexBuffer(&tvb, starNV, nl);
                    bgfx::allocTransientIndexBuffer(&tib, starNI, true);
                    GV* v = (GV*)tvb.data; uint32_t* ix = (uint32_t*)tib.data;
                    for (int j = 0; j <= nv; ++j) for (int i = 0; i <= nu; ++i) {
                        const float a = 2.0f * cv4engine::kPi * i / nu, b = cv4engine::kPi * j / nv;      /* its poles lie north and south */
                        const float d[3] = { sinf(b) * sinf(a), -sinf(b) * cosf(a), cosf(b) };
                        *v++ = { inv[12] + r * d[0], inv[13] + r * d[1], inv[14] + r * d[2], -d[0], -d[1], -d[2], col,
                                 ((float)i / nu + turn) * starsRound, (float)j / nv * starsDown };
                    }
                    for (int j = 0; j < nv; ++j) for (int i = 0; i < nu; ++i) {
                        const uint32_t a = (uint32_t)(j * (nu + 1) + i), b = a + 1, d = a + nu + 1, c = d + 1;
                        const uint32_t q[6] = { a, b, c, a, c, d };
                        memcpy(ix, q, sizeof q); ix += 6;
                    }
                    const uint16_t starView = 20;                                       /* after the world's view and the pictures' */
                    bgfx::setViewRect(starView, 0, 0, (uint16_t)vw, (uint16_t)vh);
                    bgfx::setViewTransform(starView, view, proj);
                    float ident[16] = {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
                    bgfx::setTransform(ident);
                    bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                    bgfx::setTexture(0, nifTexSampler, starTex, 0);                     /* repeats */
                    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS
                                 | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
                    cv4engine::NifModel::setView(starView, false);                      /* not bent with the world */
                    cv4engine::NifModel::Ground g;
                    g.light = cv4engine::NifModel::LightNone; g.fog = false;
                    cv4engine::NifModel::bindGround(g);
                    bgfx::submit(starView, nifProg);
                    cv4engine::NifModel::setView(0, false);
                }
            }
            /* ── Units ── Like retail, a plot shows one unit: the selected one
             * if it is there, else the one the host marked as the plot's
             * centre unit. That unit is a small group of figures laid out by
             * CIV4FormationInfos.xml, thinned as it takes damage, plus the
             * owner's flag. */
            if (bgfx::isValid(nifProg) && !units.empty()) {
                using cv4engine::NifModel;
                int unitsDrawn = 0, unitsMissing = 0;
                float selRX = 0, selRY = 0, selRZ = 0; bool selRendered = false;
                const float US = cv4engine::unitZoomScale(cam.zoom);
                const float FS = 0.8f * cv4engine::flagZoomScale(cam.zoom);   /* 0.8 = flag art fScale */
                /* Formation positions are in half plots (bts.trace: x 90 units,
                 * all seven figures seen there within 3.5 units). */
                const float spread = 0.5f * cellSize;
                auto hash01 = [](uint32_t a, uint32_t b) {
                    uint32_t n = a * 374761393u + b * 668265263u;
                    n = (n ^ (n >> 13)) * 1274126177u;
                    return (float)((n ^ (n >> 16)) & 0xffff) / 65535.0f;
                };
                auto stringAt = [&](int i) -> const std::string& {
                    static const std::string none;
                    return i >= 0 && (size_t)i < unitStrings.size() ? unitStrings[(size_t)i] : none;
                };


                /* Where figure f of n stands when its unit rests on plot (x, y).
                 * Fixed per unit, so nobody twitches between updates. */
                auto restPlace = [&](const std::string& type, int owner, int unitId, int f, int n, int x, int y) {
                    const auto& slots = artDb.idleFormation(type, n);
                    cv4engine::ArtDb::FormationSlot sl = { 0, -0.1f, 0, cv4engine::kPi, 0 };
                    if ((size_t)f < slots.size()) sl = slots[(size_t)f];
                    const uint32_t seed = (uint32_t)unitId * 8u + (uint32_t)f;
                    const float a = 2.0f * cv4engine::kPi * hash01(seed, 1);
                    const float d = 0.18f * sl.radius / cv4engine::kUnitsPerPlot * hash01(seed, 2);
                    /* The formations are drawn up looking south; the group as a whole
                     * turns to where the unit last went. */
                    float face = cv4engine::kPi;
                    unitActors.facing(owner, unitId, face);
                    const float turn = face - cv4engine::kPi, tc = cosf(turn), ts = sinf(turn);
                    const float ox = sl.x * spread + d * cosf(a), oz = sl.y * spread + d * sinf(a);
                    return cv4engine::FigurePlace{
                        worldOffX + (x + 0.5f) * cellSize + ox * tc + oz * ts,
                        worldOffZ + (y + 0.5f) * cellSize - ox * ts + oz * tc,
                        sl.dir + turn + sl.dirVar * (hash01(seed, 3) - 0.5f) };
                };
                /* The clip of a model for a category, -1 if it has only its idle. */
                auto clipOf = [&](const cv4engine::ArtInfo* ai, NifModel* m, int category, int variant) -> int {
                    if (!ai || !m || category == cv4engine::ClipIdle) return -1;
                    const std::string kf = artDb.unitClip(ai->kfm, category, variant);
                    return kf.empty() ? -1 : m->addClip(kf.c_str());
                };
                /* A figure facing `dir`, clockwise from north. Models face south. */
                auto drawFigure = [&](const cv4engine::ArtInfo* ai, NifModel* m, float x, float z, float dir,
                                      const Paint& paint, const NifModel::Pose* pose) {
                    const float turn = dir - cv4engine::kPi;
                    const float c = cosf(turn) * US, s = sinf(turn) * US;
                    const float w[16] = {
                        c,  0,  -s, 0,
                        0,  US, 0,  0,
                        s,  0,  c,  0,
                        x, worldRenderer.height().at(x, z), z, 1,
                    };
                    m->render(w, nifProg, nifTexSampler, paint.team, &paint.ground, pose);
                    if (!pose || pose->opacity > 0.5f) addUnitShadow(ai, x, z, US, turn);
                    ++drawn;
                };

                /* What a clip starts between the last frame and this one. Call right
                 * after setPose(), while the model still has this pose. */
                auto collectEffects = [&](FigurePose& fp, NifModel* m, int clip, float time) {
                    fp.due.clear();
                    const auto& notes = m->clipNotes(clip);
                    const float len = m->clipLength(clip);
                    const float t = len > 0 ? fmodf(time, len) : 0.0f;
                    const bool fresh = fp.clip != clip || time < fp.time;
                    const float was = fresh ? -1.0f : len > 0 ? fmodf(fp.time, len) : 0.0f;
                    const bool round = !fresh && (t < was || time - fp.time > len);
                    /* A clip that stays on its last frame starts nothing again. */
                    const bool held = !fresh && len > 0 && fp.time >= len && !m->clipLoops(clip);
                    const bool ends = !m->clipLoops(clip) && time >= len;
                    for (const auto& n : notes) {
                        if (n.effect.find("PRINT") != std::string::npos) continue;   /* footprints: too faint to matter */
                        FigurePose::Due d;
                        d.node = n.node; d.effect = n.effect;
                        d.now = !held && (ends ? n.time > was : round ? n.time > was || n.time <= t : n.time > was && n.time <= t);
                        if (n.sound()) { d.chance = n.chance; if (d.now) fp.due.push_back(d); continue; }
                        if (m->nodePlace(n.node, d.pos, d.axis) || m->nodePlace("", d.pos, d.axis)) fp.due.push_back(d);
                    }
                    fp.clip = clip; fp.time = time;
                };
                auto placeOf = [&](const float* pos, const float (*axis)[3], float x, float z, float dir) {
                    const float turn = dir - cv4engine::kPi, c = cosf(turn) * US, s = sinf(turn) * US;
                    const float K = cv4engine::kUnitsPerPlot;
                    cv4engine::EffectPlace at;
                    at.x = x + pos[0] * c + pos[2] * s;
                    at.z = z - pos[0] * s + pos[2] * c;
                    at.y = worldRenderer.height().at(x, z) + pos[1] * US;
                    for (int r = 0; r < 3; ++r) {
                        at.axis[r][0] = ( axis[r][0] * c + axis[r][1] * s) * K;
                        at.axis[r][1] = (-axis[r][0] * s + axis[r][1] * c) * K;
                        at.axis[r][2] = axis[r][2] * US * K;
                    }
                    return at;
                };
                /* Right after setPose(). */
                auto noteNodes = [&](FigurePose& fp, NifModel* m) {
                    const auto n = m->watchNames();
                    fp.nodes.resize(n.size());
                    for (size_t i = 0; i < n.size(); ++i) fp.nodes[i].ok = m->nodePlace(n[i], fp.nodes[i].pos, fp.nodes[i].axis);
                };
                auto holdEffects = [&](const ModelFx& fx, const std::vector<NifModel::Place>& nodes, const std::string& key,
                                       float x, float z, float dir, float health) {
                    for (size_t i = 0; i < fx.items.size(); ++i) {
                        const ModelFx::Item& it = *fx.items[i];
                        if (it.damage && health > 0.5f) continue;
                        std::vector<cv4engine::EffectPlace> at(it.nodes.size());
                        std::vector<const cv4engine::EffectPlace*> to(it.nodes.size(), nullptr);
                        for (size_t k = 0; k < it.nodes.size(); ++k) {
                            const size_t n = (size_t)it.nodes[k];
                            if (n >= nodes.size() || !nodes[n].ok) continue;
                            at[k] = placeOf(nodes[n].pos, nodes[n].axis, x, z, dir);
                            to[k] = &at[k];
                        }
                        if (it.art.own) {
                            cv4engine::EffectPlace root; root.x = x; root.z = z; root.y = worldRenderer.height().at(x, z);
                            effects.hold(key + "#" + std::to_string(i), it.art, root, &to);
                        } else if (!to.empty() && to[0]) effects.hold(key + "#" + std::to_string(i), it.art, *to[0]);
                    }
                };
                auto runEffects = [&](const FigurePose& fp, const std::string& key, float x, float z, float dir, bool walking,
                                      const cv4engine::UnitActors::Figure* shot) {
                    if (fp.due.empty()) return;
                    const float turn = dir - cv4engine::kPi, c = cosf(turn) * US, s = sinf(turn) * US;
                    for (const auto& d : fp.due) {
                        if (d.chance >= 0) { heard(d.effect, d.chance, x, z); continue; }
                        const std::string id = key + "/" + d.node + "/" + d.effect;
                        const bool carried = !walking && effects.carried(id);
                        if (!d.now && !carried) continue;
                        cv4engine::EffectPlace at;
                        at.x = x + d.pos[0] * c + d.pos[2] * s;
                        at.z = z - d.pos[0] * s + d.pos[2] * c;
                        at.y = worldRenderer.height().at(x, z) + d.pos[1] * US;
                        const float K = cv4engine::kUnitsPerPlot;
                        for (int r = 0; r < 3; ++r) {
                            at.axis[r][0] = ( d.axis[r][0] * c + d.axis[r][1] * s) * K;
                            at.axis[r][1] = (-d.axis[r][0] * s + d.axis[r][1] * c) * K;
                            at.axis[r][2] = d.axis[r][2] * US * K;
                        }
                        if (carried) effects.follow(id, at);
                        if (!d.now) continue;
                        const cv4engine::EffectArt* art = artDb.effect(d.effect);
                        if (art && art->missile) {
                            float tx = x + sinf(dir) * cellSize, tz = z + cosf(dir) * cellSize;
                            if (shot && shot->aimed) { tx = shot->ax; tz = shot->az; }
                            effects.shoot(d.effect, at, tx, worldRenderer.height().at(tx, tz) + 32.0f * US / K, tz);
                        } else effects.play(d.effect, at, walking ? std::string() : id);
                    }
                };

                cv4engine::UnitActors::Hooks hooks;
                hooks.rest = [&](const cv4engine::UnitState& u, int f, int n, int x, int y) {
                    return restPlace(u.type, u.owner, u.id, f, n, x, y);
                };
                hooks.battleSlot = [&](const cv4engine::UnitState& u, int f, int n) {
                    const auto& s = artDb.battleFormation(u.type, n);
                    if ((size_t)f < s.size()) return cv4engine::FigurePlace{ s[(size_t)f].x, s[(size_t)f].y, 0 };
                    return cv4engine::FigurePlace{ n > 1 ? -0.8f + 1.6f * f / (n - 1) : 0.0f, 0, 0 };
                };
                hooks.clipLength = [&](const std::string& art, int category, int variant) {
                    const cv4engine::ArtInfo* ai = artDb.unitArt(art);
                    NifModel* m = ensureUnitModel(ai);
                    const int c = clipOf(ai, m, category, variant);
                    return c < 0 ? 0.0f : m->clipLength(c);
                };
                hooks.plotCentre = [&](int x, int y, float& wx, float& wz) {
                    wx = worldOffX + (x + 0.5f) * cellSize; wz = worldOffZ + (y + 0.5f) * cellSize;
                };
                hooks.selected = [&](const cv4engine::UnitState& u) {
                    return selOwner == myPlayer && u.owner == myPlayer && u.id == selId;
                };
                if (unitsSeq != unitsSeen) {
                    unitsSeen = unitsSeq;
                    if (!unitEvents.empty()) unitActors.events(unitEvents.data(), unitEvents.size());
                    for (const auto& b : unitActors.takeBursts()) {
                        if (b.x < 0 || b.y < 0 || b.x >= (int)gridW || b.y >= (int)gridH) continue;
                        if (!g_fog.showsUnits(plots[(size_t)b.y * gridW + b.x])) continue;
                        cv4engine::EffectPlace at;
                        at.x = worldOffX + (b.x + 0.5f) * cellSize; at.z = worldOffZ + (b.y + 0.5f) * cellSize;
                        at.y = worldRenderer.height().at(at.x, at.z);
                        const float a = b.turn * cv4engine::kPi / 180.0f;
                        at.axis[0][0] = at.axis[1][1] = cosf(a); at.axis[0][1] = sinf(a); at.axis[1][0] = -sinf(a);
                        const bool ok = effects.play(b.type, at);
                        fprintf(stderr, "[fx] %s on (%d,%d)%s\n", b.type.c_str(), b.x, b.y, ok ? "" : ": not played");
                    }
                    std::vector<cv4engine::UnitState> now(units.size());
                    for (size_t i = 0; i < units.size(); ++i) {
                        const cv4_unit_snap& u = units[i];
                        cv4engine::UnitState& o = now[i];
                        o.owner = u.owner; o.id = u.unitId; o.x = u.x; o.y = u.y;
                        o.alive = u.alive; o.action = u.action; o.moves = u.moves;
                        o.health = u.health / 100.0f; o.strength = u.strength / 100.0f;
                        o.centre = (u.flags & CV4_UNIT_CENTER) != 0;
                        o.noFlag = (u.flags & CV4_UNIT_NOFLAG) != 0;
                        o.active = (u.flags & CV4_UNIT_ACTIVE) != 0;
                        o.patrol = (u.flags & CV4_UNIT_PATROL) != 0;
                        o.facing = u.facing ? (int)u.facing - 1 : -1;
                        if (!u.numFigures) continue;
                        o.type = stringAt(u.typeName);
                        for (int f = 0; f < (gfx.single ? std::min<int>(1, u.numFigures) : u.numFigures); ++f) o.figures.push_back(stringAt(u.figure[f]));
                    }
                    snd.flyers.clear();
                    for (const auto& o : now) if (o.patrol && !o.figures.empty())
                        if (const cv4engine::ArtInfo* ai = artDb.unitArt(o.figures[0]))
                            if (!ai->patrolSound.empty()) snd.flyers.push_back({ o.x, o.y, ai->patrolSound, "" });
                    unitActors.snapshot(std::move(now), hooks);
                }
                unitActors.update(frameDt, hooks);
                if (!gfx.frozen) unitClock += frameDt;
                ++unitFrame;

                /* In the far view the original shows no units and no flags. */
                const bool farUnits = farView && !camLent;
                /* Which unit each plot shows. */
                std::map<uint32_t, const cv4_unit_snap*> shown;
                /* The player's own units on each plot, for the lights by the flag: id, moves. */
                std::map<uint32_t, std::vector<std::pair<int, int>>> stacks;
                for (const cv4_unit_snap& u : units) {
                    if (bare || farUnits || !layerOn.units) break;
                    if (u.x < 0 || u.y < 0 || u.x >= (int)gridW || u.y >= (int)gridH) continue;
                    const uint32_t pidx = (uint32_t)u.y * gridW + (uint32_t)u.x;
                    if (pidx >= plots.size() || !g_fog.showsUnits(plots[pidx])) continue;
                    if (unitActors.acting(u.owner, u.unitId) || unitActors.fighting(u.x, u.y)) continue;
                    if ((u.flags & CV4_UNIT_ACTIVE) && !(u.flags & CV4_UNIT_NOFLAG)) stacks[pidx].push_back({ u.unitId, CV4_UNIT_LIGHT(u) });
                    const bool sel = selOwner == myPlayer && u.owner == myPlayer && u.unitId == selId
                                  && u.numFigures > 0;
                    if (sel) shown[pidx] = &u;
                    else if (u.flags & CV4_UNIT_CENTER) shown.emplace(pidx, &u);
                }

                struct Dot { float x, y, z; int moves; };
                /* The lights by the flags, a little larger than the model has them: they were
                 * reported as hard to see (issue #5). */
                const float kMedal = 1.2f;
                std::vector<Dot> dots;
                struct Bar { float x, z, left, strength; };
                std::vector<Bar> healthBars;
                /* The flag stands upright, left of the group. Offsets of the flag and
                 * its light are measured in bts.trace. */
                auto drawFlag = [&](const Paint& paint, float px, float pz, bool none, bool light, int moves,
                                    int id = -1, const std::vector<std::pair<int, int>>* stack = nullptr) {
                    if (none || !bgfx::isValid(paint.ground.emblem)) return;
                    NifModel* flag = ensureUnitModel(&flagArt);
                    if (!flag || !flag->hasGeom()) return;
                    const float U = 1.0f / cv4engine::kUnitsPerPlot;
                    /* Left of the unit as the camera sees it, and turned to the camera. */
                    const float hs = camHeadSin, hc = camHeadCos;
                    const float fx = px - 60.0f * U * hc + 2.0f * U * hs, fz = pz + 60.0f * U * hs + 2.0f * U * hc;
                    const float fy = worldRenderer.height().at(fx, fz) - 6.8f * U;
                    const float w[16] = {
                        FS * hc, 0,  -FS * hs, 0,
                        0,       FS, 0,        0,
                        FS * hs, 0,  FS * hc,  0,
                        fx,      fy, fz,       1,
                    };
                    NifModel::Ground fg = paint.ground;
                    fg.light = NifModel::LightNone;          /* as in Civ4FlagDecal.fx */
                    flag->render(w, nifProg, nifTexSampler, paint.team, &fg);
                    ++drawn;
                    /* Movement lights by the flag, for the player's own units: one for each
                     * unit on the plot, up to the seven the original's model has
                     * (ART_UNITGROUP_COIN: Art/Units/Flag/Medallions.nif, nodes Medallion_01 to
                     * _07: four in a row, three above between them; issue #5). */
                    if (light) {
                        static const float at[7][3] = {     /* from Medallion_01, in game units: right, up, north */
                            { 0.0f, 0.0f, 0.0f }, { 12.20f, 0.0f, 0.0f }, { 25.40f, 0.0f, 0.0f }, { 37.60f, 0.0f, 0.0f },
                            { 5.96f, 5.99f, 1.11f }, { 18.55f, 5.99f, 1.11f }, { 31.08f, 5.99f, 1.11f } };
                        /* The first is placed by eye at the pole's left tip, as in the retail
                         * screenshots; the traced offset left a gap. */
                        const float x0 = -0.120f * FS, y0 = fy + 0.880f * FS, z0 = -0.061f * FS, k = FS * U * kMedal;
                        int n = 0;
                        auto put = [&](int m) {
                            const float right = x0 + (n < 7 ? at[n][0] : 0.0f) * k, ahead = z0 + (n < 7 ? at[n][2] : 0.0f) * k;
                            if (n < 7) dots.push_back({ fx + right * hc + ahead * hs, y0 + at[n][1] * k, fz - right * hs + ahead * hc, m });
                            ++n;
                        };
                        int own = moves;                    /* white when its group sleeps or is fortified */
                        if (stack) for (const auto& o : *stack) if (o.first == id) own = o.second;
                        put(own);                           /* the unit that is shown, then the others */
                        if (stack) for (const auto& o : *stack) if (o.first != id) put(o.second);
                    }
                };
                for (const auto& kv : shown) {
                    const cv4_unit_snap& u = *kv.second;
                    const float px = worldOffX + (u.x + 0.5f) * cellSize;
                    const float pz = worldOffZ + (u.y + 0.5f) * cellSize;
                    if (!onScreen(px, pz)) continue;
                    const Paint& paint = paintFor(u.owner);
                    const int n = gfx.single ? 1 : std::max(1, std::min<int>(u.alive, u.numFigures));
                    std::map<int, int> copies;      /* art string -> figures so far */
                    int placed = 0;
                    for (int f = 0; f < n && f < u.numFigures; ++f) {
                        const cv4engine::ArtInfo* ai = artDb.unitArt(stringAt(u.figure[f]));
                        const int phase = copies[u.figure[f]]++ % 3;
                        /* On guard or at work: figures of one kind share three
                         * poses, like the idle ones share three models. */
                        NifModel* m = ensureUnitModel(ai, u.action ? 0 : phase);
                        if (!m || !m->hasGeom()) continue;
                        const NifModel::Pose* pose = nullptr;
                        const FigurePose* active = nullptr;
                        const int clip = clipOf(ai, m, u.action, phase);
                        if (clip >= 0) {
                            auto& fp = figurePoses["=" + ai->typeName + "/" + std::to_string(u.action) + "/" + std::to_string(phase)];
                            if (!fp) fp = std::make_unique<FigurePose>();
                            if (fp->frame != unitFrame) {
                                m->setPose(fp->pose, clip, unitClock + 1.37f * phase, clip, 0, 1.0f, 1.0f);
                                collectEffects(*fp, m, clip, unitClock + 1.37f * phase);
                                fxOf(m, unitNif(ai), false); noteNodes(*fp, m);
                                fp->frame = unitFrame;
                            }
                            pose = &fp->pose; active = fp.get();
                        }
                        const cv4engine::FigurePlace at = restPlace(stringAt(u.typeName), u.owner, u.unitId, f, n, u.x, u.y);
                        if (clip < 0 && !u.action) {
                            const std::string who = std::to_string(u.owner) + "/" + std::to_string(u.unitId) + "/" + std::to_string(f);
                            auto it = fidgets.find(who);
                            if (it == fidgets.end() && m->idleEnded() && rand() < fidgetChance * (RAND_MAX + 1.0f)) {
                                const int c = clipOf(ai, m, cv4engine::ClipFidget, rand() % 32);
                                if (c >= 0 && m->clipLength(c) > 0) {
                                    it = fidgets.emplace(who, Fidget()).first;
                                    it->second.clip = c;
                                    if (fidgetEnv) fprintf(stderr, "[fidget] %s %s %.1f s\n", who.c_str(), ai->typeName.c_str(), m->clipLength(c));
                                }
                            }
                            if (it != fidgets.end()) {
                                const float mix = 0.2f;       /* seconds from one clip to the other */
                                Fidget& fi = it->second;
                                const float len = m->clipLength(fi.clip);
                                fi.t += frameDt; fi.frame = unitFrame;
                                if (fi.t >= len + mix) fidgets.erase(it);
                                else {
                                    auto& fp = figurePoses["~" + who];
                                    if (!fp) fp = std::make_unique<FigurePose>();
                                    fp->frame = unitFrame;
                                    if (fi.t < len) {
                                        m->setPose(fp->pose, fi.clip, fi.t, -1, m->idleTime(), std::min(1.0f, fi.t / mix), 1.0f);
                                        collectEffects(*fp, m, fi.clip, fi.t);
                                    } else {
                                        m->setPose(fp->pose, -1, m->idleTime(), fi.clip, len * 0.999f, (fi.t - len) / mix, 1.0f);
                                        fp->due.clear(); fp->clip = -2;
                                    }
                                    fxOf(m, unitNif(ai), false); noteNodes(*fp, m);
                                    pose = &fp->pose; active = fp.get();
                                }
                            } else for (const auto& s : m->due())
                                if (s.sound()) heard(s.effect, s.chance, at.x, at.z);
                        }
                        drawFigure(ai, m, at.x, at.z, at.dir, paint, pose);
                        const ModelFx& fx = fxOf(m, unitNif(ai), false);
                        if (!fx.items.empty())
                            holdEffects(fx, active ? active->nodes : m->watched(),
                                        std::to_string(u.owner) + "/" + std::to_string(u.unitId) + "/" + std::to_string(f),
                                        at.x, at.z, at.dir, u.health / 100.0f);
                        if (active) runEffects(*active, std::to_string(u.owner) + "/" + std::to_string(u.unitId) + "/" + std::to_string(f), at.x, at.z, at.dir, false, nullptr);
                        ++placed;
                    }
                    if (!placed) { ++unitsMissing; continue; }
                    ++unitsDrawn;
                    if (selOwner == myPlayer && u.owner == myPlayer && u.unitId == selId) {
                        selRX = px; selRY = 0; selRZ = pz; selRendered = true;
                    }

                    if (u.health < 100 && !(u.flags & CV4_UNIT_NOFLAG)) healthBars.push_back({ px, pz, u.health / 100.0f, u.strength / 100.0f });
                    drawFlag(paint, px, pz, (u.flags & CV4_UNIT_NOFLAG) != 0, (u.flags & CV4_UNIT_ACTIVE) != 0, u.moves, u.unitId, &stacks[kv.first]);
                }

                /* Units that are walking, fighting or doing something once. */
                for (const auto& sh : unitActors.shown()) {
                    if (bare || farUnits || !layerOn.units) break;
                    const cv4engine::UnitState& u = *sh.unit;
                    if (!onScreen(sh.x, sh.z)) continue;
                    const int gx = (int)floorf(sh.x - worldOffX), gy = (int)floorf(sh.z - worldOffZ);
                    if (gx < 0 || gy < 0 || gx >= (int)gridW || gy >= (int)gridH) continue;
                    if (!u.active && !g_fog.showsUnits(plots[(size_t)gy * gridW + gx])) continue;
                    if (!lentUnits) continue;
                    const Paint& paint = paintFor(u.owner);
                    /* Wheels, water: heard for as long as the group is under way. */
                    if (!sh.figures.empty()) {
                        const cv4engine::ArtInfo* ai = artDb.unitArt(*sh.figures[0].art);
                        const std::string who = "run/" + std::to_string(u.owner) + "/" + std::to_string(u.id);
                        const cv4engine::Audio::Point at{ sh.x * cv4engine::kUnitsPerPlot, 0, sh.z * cv4engine::kUnitsPerPlot };
                        const bool going = sh.figures[0].clip == cv4engine::ClipMove;
                        if (ai && !ai->runLoop.empty() && going) {
                            /* As the ground was where it set out. */
                            std::string& loop = underWay[who];
                            if (loop.empty()) loop = snd.step(ai->runLoop, sh.x, sh.z);
                            audio.hold(who, loop, 1.0f, &at);
                        }
                        else if (underWay.erase(who) && ai && !ai->runEnd.empty()) audio.play(snd.step(ai->runEnd, sh.x, sh.z), at);
                    }
                    for (size_t f = 0; f < sh.figures.size(); ++f) {
                        const auto& g = sh.figures[f];
                        const cv4engine::ArtInfo* ai = artDb.unitArt(*g.art);
                        NifModel* m = ensureUnitModel(ai);
                        if (!m || !m->hasGeom()) continue;
                        const std::string who = std::to_string(u.owner) + "/" + std::to_string(u.id) + "/" + std::to_string(sh.index[f]);
                        auto& fp = figurePoses[who];
                        if (!fp) fp = std::make_unique<FigurePose>();
                        fp->frame = unitFrame;
                        m->setPose(fp->pose, clipOf(ai, m, g.clip, g.variant), g.time,
                                   clipOf(ai, m, g.fromClip, g.fromVariant), g.fromTime, g.blend, g.opacity);
                        collectEffects(*fp, m, clipOf(ai, m, g.clip, g.variant), g.time);
                        const ModelFx& fx = fxOf(m, unitNif(ai), false);
                        if (!fx.items.empty() && g.opacity > 0.5f) {
                            noteNodes(*fp, m);
                            holdEffects(fx, fp->nodes, who, g.x, g.z, g.dir, sh.health);
                        }
                        drawFigure(ai, m, g.x, g.z, g.dir, paint, &fp->pose);
                        runEffects(*fp, who, g.x, g.z, g.dir, g.clip == cv4engine::ClipMove, &g);
                    }
                    ++unitsDrawn;
                    if (selOwner == myPlayer && u.owner == myPlayer && u.id == selId) {
                        selRX = sh.x; selRY = 0; selRZ = sh.z; selRendered = true;
                    }
                    if ((sh.battle || sh.health < 1.0f) && !u.noFlag) healthBars.push_back({ sh.x, sh.z, sh.health, u.strength });
                    drawFlag(paint, sh.x, sh.z, u.noFlag, u.active, u.moves);
                }
                for (auto it = fidgets.begin(); it != fidgets.end(); )      /* out of sight, or moved */
                    if (it->second.frame != unitFrame) it = fidgets.erase(it); else ++it;
                for (auto it = figurePoses.begin(); it != figurePoses.end(); )
                    if (unitFrame - it->second->frame > 120) it = figurePoses.erase(it); else ++it;
                for (const auto& f : testInput.fx) {
                    cv4engine::EffectPlace at;
                    at.x = cam.targetX + f.dx; at.z = cam.targetZ + f.dy; at.y = worldRenderer.height().at(at.x, at.z);
                    effects.play(f.type, at);
                }
                testInput.fx.clear();
                effects.update(frameDt);
                if (!gfx.noEffects) effects.draw(nifProg, nifTexSampler, view);

                drawModelBoxes(units, unitStrings);
                if (gfx.bars && !healthBars.empty()) {
                    /* Upright towards the camera, over the group. Its length stands for
                     * strength, as CvUnit::getHealthBarModifier has it. */
                    static bgfx::TextureHandle plain = [] { const uint32_t w = 0xffffffffu;
                        return bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::RGBA8, 0, bgfx::copy(&w, 4)); }();
                    const bgfx::VertexLayout& nl = NifModel::vertexLayout();
                    const uint32_t nv = (uint32_t)healthBars.size() * 12, ni = (uint32_t)healthBars.size() * 18;
                    if (bgfx::getAvailTransientVertexBuffer(nv, nl) == nv && bgfx::getAvailTransientIndexBuffer(ni, true) == ni) {
                        bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                        bgfx::allocTransientVertexBuffer(&tvb, nv, nl); bgfx::allocTransientIndexBuffer(&tib, ni, true);
                        GV* v = (GV*)tvb.data; uint32_t* ix = (uint32_t*)tib.data; uint32_t b = 0;
                        const float pitch = camPitchDeg * cv4engine::kPi / 180.0f, U = US / cv4engine::kUnitsPerPlot;
                        for (const Bar& h : healthBars) {
                            const float half = 0.5f * std::max(36.0f, 100.0f * std::min(1.0f, h.strength)) * U, tall = 3.6f * U, rim = 1.2f * U;
                            const float cy = worldRenderer.height().at(h.x, h.z) + 96.0f * U;
                            const float left = std::max(0.0f, std::min(1.0f, h.left)), at = h.x - half + 2 * half * left;
                            const uint32_t colour = left > 0.67f ? 0xff30c828u : left > 0.34f ? 0xff20d0f0u : 0xff2828e0u;
                            auto quad = [&](float x0, float x1, float up, uint32_t abgr) {
                                const float xs[4] = { x0, x1, x1, x0 }, ys[4] = { up, up, -up, -up };
                                for (int q = 0; q < 4; ++q) {
                                    const float right = xs[q] - h.x, ahead = ys[q] * sinf(pitch);
                                    v[b + q] = { h.x + right * camHeadCos + ahead * camHeadSin, cy + ys[q] * cosf(pitch),
                                                 h.z - right * camHeadSin + ahead * camHeadCos, 0, 1, 0, abgr, 0, 0 };
                                }
                                const uint32_t id[6] = { b, b+1, b+2, b, b+2, b+3 };
                                memcpy(ix, id, sizeof id); ix += 6; b += 4; };
                            quad(h.x - half - rim, h.x + half + rim, tall + rim, 0xe0000000u);
                            quad(at, h.x + half, tall, 0xe0282060u);
                            quad(h.x - half, at, tall, colour);
                        }
                        bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                        bgfx::setTexture(0, nifTexSampler, plain);
                        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_MSAA
                                     | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
                        NifModel::Ground hg; hg.light = NifModel::LightNone; hg.fog = false;
                        NifModel::bindGround(hg);
                        bgfx::submit(0, nifProg, cv4engine::kDrawMarks);
                    }
                }
                if (!dots.empty()) {
                    static bgfx::TextureHandle dotTex = [] {
                        const bgfx::Memory* mem = bgfx::alloc(32 * 32 * 4);
                        for (int y = 0; y < 32; ++y)
                            for (int x = 0; x < 32; ++x) {
                                const float dx = (x - 15.5f) / 15.5f, dy = (y - 15.5f) / 15.5f;
                                const float r2 = sqrtf(dx*dx + dy*dy);
                                const float hl = std::max(0.0f, 1.0f - 1.6f * sqrtf((dx+0.3f)*(dx+0.3f) + (dy+0.35f)*(dy+0.35f)));
                                uint8_t* q = mem->data + (y * 32 + x) * 4;
                                q[0] = q[1] = q[2] = (uint8_t)(150.0f + 105.0f * hl);
                                q[3] = (uint8_t)(255.0f * std::max(0.0f, std::min(1.0f, (1.0f - r2) * 6.0f)));
                            }
                        return bgfx::createTexture2D(32, 32, false, 1, bgfx::TextureFormat::RGBA8, 0, mem);
                    }();
                    /* The original's own lights: Medallions.dds, four of them one below the other,
                     * each a fifth of the picture's height (yellow, white, red, green, nothing).
                     * The model's clips move the picture by fifths: _CanMove to the green one,
                     * _HalfMove yellow, _CannotMove red, _Fortify white, _Off none. */
                    static const bgfx::TextureHandle medalTex = [&] {
                        const std::string f = artDb.resolve("Art/Units/Flag/Medallions.dds");
                        uint32_t tw = 0, th = 0;
                        bgfx::TextureHandle t = f.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : load_texture_from_file(f.c_str(), &tw, &th);
                        if (bgfx::isValid(t) && th != tw * 4) t = BGFX_INVALID_HANDLE;      /* not that picture */
                        fprintf(stderr, "[engine] unit lights: %s\n", bgfx::isValid(t) ? f.c_str() : "drawn (no Medallions.dds)");
                        return t;
                    }();
                    const bool medals = bgfx::isValid(medalTex);
                    const bgfx::VertexLayout& nl = NifModel::vertexLayout();
                    const uint32_t nv = (uint32_t)dots.size() * 4, ni = (uint32_t)dots.size() * 6;
                    if (bgfx::getAvailTransientVertexBuffer(nv, nl) == nv
                        && bgfx::getAvailTransientIndexBuffer(ni, true) == ni) {
                        bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
                        bgfx::allocTransientVertexBuffer(&tvb, nv, nl);
                        bgfx::allocTransientIndexBuffer(&tib, ni, true);
                        GV* v = (GV*)tvb.data; uint32_t* ix = (uint32_t*)tib.data;
                        const float pitch = camPitchDeg * cv4engine::kPi / 180.0f;
                        /* The model's square is 12 game units wide, its ball a little smaller. */
                        const float r = (medals ? 0.0333f : 0.030f) * FS * kMedal, uy = r * cosf(pitch), uz = r * sinf(pitch);
                        for (size_t k = 0; k < dots.size(); ++k) {
                            const Dot& o = dots[k];
                            const uint32_t b = (uint32_t)k * 4;
                            const float sx[4] = { -1, 1, 1, -1 }, sy[4] = { 1, 1, -1, -1 };
                            const uint32_t abgr = medals ? 0xffffffffu
                                : o.moves == 3 ? 0xfff0f0f0u : o.moves == 2 ? 0xff20c030u : o.moves == 1 ? 0xff20d0f0u : 0xff2828d0u;
                            /* all moves left: green; some: yellow; none: red; asleep or fortified: white */
                            const float cell = medals ? (o.moves == 3 ? 1.0f : o.moves == 2 ? 3.0f : o.moves == 1 ? 0.0f : 2.0f) : 0.0f;
                            const float tall = medals ? 0.2f : 1.0f, in = medals ? 0.5f / 128.0f : 0.0f;
                            for (int q = 0; q < 4; ++q)
                                v[b + q] = { o.x + sx[q] * r * camHeadCos + sy[q] * uz * camHeadSin, o.y + sy[q] * uy,
                                             o.z - sx[q] * r * camHeadSin + sy[q] * uz * camHeadCos,
                                             0, 1, 0, abgr, sx[q] * 0.5f + 0.5f,
                                             (cell + 0.5f - sy[q] * 0.5f) * tall + sy[q] * in };
                            const uint32_t id[6] = { b, b+1, b+2, b, b+2, b+3 };
                            memcpy(ix + k * 6, id, sizeof id);
                        }
                        bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
                        if (medals) bgfx::setTexture(0, nifTexSampler, medalTex, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
                        else bgfx::setTexture(0, nifTexSampler, dotTex);
                        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS
                                     | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA,
                                                             BGFX_STATE_BLEND_INV_SRC_ALPHA)
                                     | BGFX_STATE_MSAA);
                        NifModel::Ground dg; dg.pull = 0.05f; dg.light = NifModel::LightNone; dg.fog = false;
                        NifModel::bindGround(dg);
                        bgfx::submit(0, nifProg, cv4engine::kDrawMarks);
                    }
                }
                /* Authentic Civ4 selection ring: small pulsing ground circle at
                 * the SELECTED unit's feet (Art/Units/Selection Effect/
                 * groundselectioncircle.dds). */
                static bgfx::TextureHandle selCircleTex = BGFX_INVALID_HANDLE;
                static bool selCircleTried = false;
                if (!selCircleTried) {
                    selCircleTried = true;
                    std::string sp = artDb.resolve("Art/Units/Selection Effect/groundselectioncircle.dds");
                    if (!sp.empty()) { uint32_t tw=0, th=0; selCircleTex = load_texture_from_file(sp.c_str(), &tw, &th); }
                    fprintf(stderr, "[engine] selection circle texture: %s\n",
                            bgfx::isValid(selCircleTex) ? "loaded" : "unresolved");
                }
                if (selRendered && bgfx::isValid(selCircleTex)) {
                    static float selPhase = 0.0f; selPhase += 3.6f * frameDt;  /* 0.06/frame @60fps */
                    float r = 0.45f * cellSize * (0.92f + 0.08f * sinf(selPhase));  /* group-sized */
                    (void)selRY;
                    addDraped({selRX-r, selRX+r, selRX+r, selRX-r}, {selRZ-r, selRZ-r, selRZ+r, selRZ+r},
                              {0, 1, 1, 0}, {0, 0, 1, 1}, 0xffffffffu, 6);
                    flushDraped(selCircleTex, 0.05f, cv4engine::kDrawMarks);
                }
                /* As authored: size 1, 60% opacity. The faint blobs of people and
                 * animals barely show that way, so those are drawn stronger. */
                for (auto& st : shadowTex) {
                    for (const ShadowInst& sh : shadows) {
                        const auto& q = sh.art->q;
                        if (q.texture != st.first) continue;
                        const bool  small = fabsf(q.x[0]) < 100.0f;
                        const float kShadowSize = small ? 1.5f : 1.0f;
                        float px[4], pz[4];
                        for (int c = 0; c < 4; ++c) {
                            const float k = sh.s * kShadowSize;
                            px[c] = sh.x + ( q.x[c]*sh.c + q.y[c]*sh.sn) * k;
                            pz[c] = sh.z + (-q.x[c]*sh.sn + q.y[c]*sh.c) * k;
                        }
                        addDraped(px, pz, q.u, q.v, small ? 0xffffffffu : 0x99ffffffu, 3);
                    }
                    flushDraped(st.second, 0.04f, cv4engine::kDrawMarks);
                }
                static int lastUnitsDrawn = -1;
                if (unitsDrawn != lastUnitsDrawn) {
                    fprintf(stderr, "[engine] units: %d drawn, %d missing (of %zu)\n",
                            unitsDrawn, unitsMissing, units.size());
                    lastUnitsDrawn = unitsDrawn;
                }
            }
            static int lastDrawn = -1;
            if (drawn != lastDrawn) {
                if (g_log_detail) fprintf(stderr, "[engine] frame: %d model draws submitted\n", drawn);
                lastDrawn = drawn;
            }

        }

        /* A mod's screen over the main menu: only its model boxes are drawn. */
        if (menuScreen && bgfx::isValid(nifProg)) {
            if (!artDbRead) { artDbRead = true; artDb.order = cv4engine::setupTypes; artDb.load(); }
            if (!effectsReady) {
                effectsReady = true;
                effects.init([&](const std::string& type) { return artDb.effect(type); }, fxTexture);
            }
            for (auto& kv : nifCache) if (kv.second) kv.second->update(frameDt);
            drawModelBoxes(std::vector<cv4_unit_snap>(), std::vector<std::string>());
        }

        /* Live IPC status overlay (bottom-left corner). */
        if (nif_verbose && !scenePath && state != ENGINE_STATE_IN_GAME) {
            char buf[256];
            std::string host_status, ipc_status;
            {
                std::lock_guard<std::mutex> lk(g_action_mu);
                host_status = g_engine_status_from_host;
                ipc_status  = g_ipc_status;
            }
            snprintf(buf, sizeof buf, "IPC: %s | %d calls served%s%s",
                     ipc_status.c_str(), g_ipc_calls.load(),
                     host_status.empty() ? "" : " | host: ",
                     host_status.c_str());
            ImGui::SetNextWindowPos(ImVec2(8, (float)H - 28));
            ImGui::SetNextWindowSize(ImVec2((float)W - 16, 24));
            ImGui::Begin("##ipc_status", nullptr,
                ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                ImGuiWindowFlags_NoBringToFrontOnFocus);
            ImGui::TextColored(ImVec4(0.55f, 0.80f, 1.0f, 1.0f), "%s", buf);
            ImGui::End();
        }

        /* ── a film in the open screen ── */
        {
            static std::unique_ptr<cv4engine::Movie> film; static int filmSerial = 0;
            cv4engine::FilmBox box;
            if (state != ENGINE_STATE_IN_GAME || scenePath || !cv4engine::liveHudFilm(box)) {
                if (film) { cv4engine::liveHudFilmPicture(BGFX_INVALID_HANDLE, 1); film.reset(); }
                filmSerial = 0;
            } else {
                if (box.serial != filmSerial) {
                    filmSerial = box.serial;
                    cv4engine::liveHudFilmPicture(BGFX_INVALID_HANDLE, 1);
                    film = std::make_unique<cv4engine::Movie>(audio);
                    const std::string file = artDb.resolve(box.file);
                    if (file.empty()) fprintf(stderr, "[film] not found: %s\n", box.file.c_str());
                    if (file.empty() || !film->open(file)) film.reset();
                }
                if (film) {
                    film->step(SDL_GetTicks() / 1000.0);
                    cv4engine::liveHudFilmPicture(film->picture(), film->aspect());
                }
                if (!film || film->over()) {
                    const std::string act = cv4engine::liveHudFilmOver(box.serial);
                    if (!act.empty()) { fprintf(stderr, "[film] over after %.1f s\n", film ? film->played() : 0.0); engine_post_action(act.c_str()); }
                } else if (cv4engine::liveHudFilmEnded(box.serial)) film->hush();
            }
            filmOn = film && !film->over();
        }

        /* ── sound ── */
        {
            const double now = SDL_GetTicks() / 1000.0;
            std::string lines;
            { std::lock_guard<std::mutex> lk(g_state_mu); lines.swap(g_sounds); }
            std::istringstream in(lines);
            for (std::string l; std::getline(in, l); ) {
                char a[128] = "", b[2048] = ""; float x, y; int v[6];
                if (l.compare(0, 2, "P ") == 0) {
                    const int n = sscanf(l.c_str(), "P %127s %f %f", a, &x, &y);
                    if (n == 3) audio.play(a, cv4engine::Audio::Point{ x, 0, y }); else if (n == 1) audio.play(a);
                } else if (sscanf(l.c_str(), "SONG %f %127s", &x, a) == 2) {
                    snd.song = a; snd.waiting = true; snd.next = now + (a[0] == '-' ? 30.0 : (double)x);
                } else if (sscanf(l.c_str(), "LAND %d %d %2047s", &v[0], &v[1], b) == 3) {
                    snd.landW = v[0]; snd.landH = v[1]; snd.landNames.clear();
                    std::istringstream names(b);
                    for (std::string n; std::getline(names, n, ','); ) snd.landNames.push_back(n);
                    snd.land = l.substr(l.rfind(' ') + 1);
                    if (snd.land.size() != (size_t)v[0] * v[1]) snd.land.clear();
                } else if (l.compare(0, 6, "STEPS ") == 0) {
                    std::istringstream t(l.substr(6)); std::string types, tags, classes, cells;
                    int w = 0, h = 0;
                    if (!(t >> w >> h >> types >> tags >> classes >> cells) || w <= 0 || h <= 0 || cells.size() != (size_t)w * h) continue;
                    snd.stepW = w; snd.stepH = h; snd.stepCells = cells; snd.stepIndex.clear(); snd.stepClasses.clear();
                    auto split = [](const std::string& s, char by) {
                        std::vector<std::string> v; std::istringstream i(s); for (std::string n; std::getline(i, n, by); ) v.push_back(n); return v; };
                    for (const std::string* names : { &types, &tags }) {
                        const auto v = split(*names, ',');
                        for (size_t i = 0; i < v.size(); ++i) if (v[i] != "-") snd.stepIndex.emplace(v[i], i);
                    }
                    for (const std::string& c : split(classes, '|')) snd.stepClasses.push_back(split(c, ','));
                    fprintf(stderr, "[sound] steps: %zu names, %zu kinds of ground\n", snd.stepIndex.size(), snd.stepClasses.size());
                } else if (l.compare(0, 5, "TOWNS") == 0) {
                    snd.towns.clear();
                    std::istringstream t(l.substr(5)); char c[128];
                    for (std::string w; t >> w; ) if (sscanf(w.c_str(), "%d,%d,%127[^,],%127s", &v[0], &v[1], a, c) == 4) snd.towns.push_back({ v[0], v[1], a, c });
                } else if (l.compare(0, 4, "HUTS") == 0) {
                    snd.huts.clear();
                    std::istringstream t(l.substr(4));
                    for (std::string w; t >> w; ) if (sscanf(w.c_str(), "%d,%d", &v[0], &v[1]) == 2) snd.huts.push_back({ v[0], v[1] });
                } else if (sscanf(l.c_str(), "CITY %127s", a) == 1) snd.city = a;
                else if (sscanf(l.c_str(), "VOL %d %d %d %d %d %d", v, v+1, v+2, v+3, v+4, v+5) == 6)
                    for (int i = 0; i < 6; ++i) audio.volume((cv4engine::Audio::Volume)i, v[i]);
                else if (l == "SETTINGS") { cv4engine::settingsReload(); applySettings(); }   /* the options window in a game wrote the file */
            }
            if (state == ENGINE_STATE_IN_GAME) {
                if (snd.menuOn) { snd.menuOn = false; audio.music("", false); snd.asked = snd.waiting = false; snd.next = now + 1.5; }
                if (filmOn) snd.next = std::max(snd.next, now + 1.0);      /* no song under a film */
                if (snd.waiting && now >= snd.next) {
                    snd.waiting = snd.asked = false;
                    if (snd.song != "-") audio.music(snd.song, false);
                } else if (!snd.waiting && !snd.asked && now >= snd.next && audio.musicOver()) {
                    snd.asked = true;
                    engine_post_action("ui\tsong");
                }
                const bool screen = cv4engine::liveHudScreen() || (snd.screen && cv4engine::liveHudPopup());
                if (screen != snd.screen) audio.play(screen ? "AS2D_IF_SCREEN_UP" : "AS2D_IF_SCREEN_DOWN");
                snd.screen = screen;
                float songLevel = 1;
                if (!screen) {
                    if (snd.city != "-") audio.hold("city", snd.city, 1.0f);
                    else if (!snd.land.empty()) {
                        /* The original's own rule (Civ4BeyondSword.exe, 0x41e6a0). All of it
                         * goes by the point looked at and the camera's distance: up to the
                         * normal one (START), out to where the sky begins (FAR), beyond. */
                        const float START = 2200, MIN = 700, FAR_ = 6600, MOST = 10000;
                        const float d = std::max(MIN, cam.zoom * cv4engine::kUnitsPerPlot);
                        float land, wind = 0, song, near_ = 0, hut;
                        if (d < START) {
                            const float t = (START - d) / (START - MIN);
                            land = 0.75f + 0.25f * t; hut = 0.75f; near_ = 0.75f * t;
                            song = 0.75f * std::max(0.0f, 1.0f - (START - d) / (0.25f * (START - MIN)));
                        } else if (d < FAR_) {
                            const float t = (d - START) / (FAR_ - START), u = std::max(0.0f, 2.0f * t - 1.0f);
                            land = hut = 0.75f * (1.0f - t);
                            wind = 0.75f * u; song = 0.75f * (1.0f - u);
                        } else {
                            land = hut = song = 0;
                            wind = std::max(0.5f, 0.75f - (d - FAR_) / (MOST - FAR_));
                        }
                        const int W = snd.landW, H_ = snd.landH;
                        const float cx = cam.targetX + 0.5f * W, cy = cam.targetZ + 0.5f * H_;
                        auto away = [&](float x, float y) {
                            float dx = fabsf(x - cx); dx = std::min(dx, fabsf(W - dx));
                            return hypotf(dx, y - cy); };
                        /* Cities, within three plots; the leader's music only from close by. */
                        float cityFar = 1; int best = -1;
                        for (size_t i = 0; i < snd.towns.size(); ++i) {
                            const float f = away(snd.towns[i].x + 0.5f, snd.towns[i].y + 0.5f) / 3.0f;
                            if (f < cityFar) { cityFar = f; best = (int)i; }
                        }
                        if (best >= 0) {
                            const auto& t = snd.towns[(size_t)best];
                            if (t.scape != "-") audio.hold("town/" + t.scape, t.scape, (1 - cityFar) * near_);
                            if (t.song != "-") audio.hold("townsong/" + t.song, t.song, std::min(1.0f, 2 * (1 - cityFar) * near_));
                        }
                        float hutFar = 1;
                        for (const auto& h : snd.huts) hutFar = std::min(hutFar, away(h.first + 0.5f, h.second + 0.5f) / 3.0f);
                        audio.hold("hut", "AS2D_GOODYMUSIC", (1 - hutFar) * hut);
                        /* The nearest corner of a river in sight, within two plots. */
                        float riverFar = 1;
                        {
                            std::lock_guard<std::mutex> lk(g_state_mu);
                            const int gw = g_map_width, gh = g_map_height;
                            if (gw > 0 && g_plots.size() == (size_t)gw * gh)
                                for (int y = (int)floorf(cy) - 3; y <= (int)floorf(cy) + 3; ++y) for (int x = (int)floorf(cx) - 3; x <= (int)floorf(cx) + 3; ++x) {
                                    if (y < 0 || y >= gh) continue;
                                    const cv4_plot_snap& pl = g_plots[(size_t)y * gw + ((x % gw) + gw) % gw];
                                    if (!(pl.flags & 1)) continue;
                                    if (pl.flags & 4) riverFar = std::min(riverFar, std::min(away((float)x, (float)y), away(x + 1.0f, (float)y)) / 2.0f);
                                    if (pl.flags & 8) riverFar = std::min(riverFar, std::min(away(x + 1.0f, (float)y), away(x + 1.0f, y + 1.0f)) / 2.0f);
                                }
                        }
                        audio.hold("river", "AS2D_RIVERAMB", (1 - riverFar) * land);
                        /* Whoever is on air patrol, within three plots. */
                        float flyFar = 1; std::string cry; cv4engine::Audio::Point at;
                        for (const auto& f : snd.flyers) {
                            const float k = away(f.x + 0.5f, f.y + 0.5f) / 3.0f;
                            if (k < flyFar) { flyFar = k; cry = f.scape; at = { (f.x + 0.5f - 0.5f * W) * cv4engine::kUnitsPerPlot, 0, (f.y + 0.5f - 0.5f * H_) * cv4engine::kUnitsPerPlot }; }
                        }
                        if (!cry.empty()) audio.hold("patrol/" + cry, cry, (1 - flyFar) * land, &at);
                        /* What a mod's layers let be heard (map_layers.h, sound=): within three plots. */
                        for (const auto& s : plotRenderer.sounds(cx, cy, 3.0f)) {
                            const cv4engine::Audio::Point from{ (s.x - 0.5f * W) * cv4engine::kUnitsPerPlot, 0, (s.y - 0.5f * H_) * cv4engine::kUnitsPerPlot };
                            audio.hold("layer/" + s.script, s.script, (1 - s.dist) * land, &from);
                        }
                        /* The plot looked at, once it has been so for half a second. */
                        const int px = ((((int)floorf(cx)) % W) + W) % W, py = std::max(0, std::min(H_ - 1, (int)floorf(cy)));
                        const int here = snd.land[(size_t)py * W + px] - '0';
                        const std::string scape = here >= 0 && here < (int)snd.landNames.size() ? snd.landNames[(size_t)here] : "";
                        if (scape != snd.landNext) { snd.landNext = scape; snd.landSince = now; }
                        else if (snd.landNow.empty() || (now - snd.landSince >= 0.5 && !scape.empty())) snd.landNow = scape;
                        if (!snd.landNow.empty()) audio.hold("land/" + snd.landNow, snd.landNow, land * (best >= 0 && near_ > 0 ? cityFar : 1.0f));
                        audio.hold("wind", "AS2D_CLOUDWIND", wind);
                        songLevel = song / 0.75f;               /* as loud as before from the normal height */
                        if (getenv("CV4_SOUND_LOG") && now - snd.told > 1) {
                            snd.told = now;
                            fprintf(stderr, "[sound] at %.1f,%.1f from %.0f: land %.2f %s river %.2f town %.2f hut %.2f patrol %.2f wind %.2f song %.2f\n", cx, cy, d, land,
                                    snd.landNow.c_str(), (1 - riverFar) * land, (1 - cityFar) * near_, (1 - hutFar) * hut, (1 - flyFar) * land, wind, songLevel);
                        }
                    }
                }
                snd.level += std::max(-frameDt, std::min(frameDt, songLevel - snd.level));
                audio.musicLevel(snd.level);
            } else {
                audio.musicLevel(snd.level = 1);
                snd.land.clear(); snd.city = "-"; snd.screen = false; underWay.clear();
                snd.towns.clear(); snd.huts.clear(); snd.flyers.clear(); snd.stepCells.clear(); snd.landNow.clear(); snd.landNext.clear();
                if (!snd.menuOn && !snd.menu.empty() && !scenePath) { snd.menuOn = true; audio.music(snd.menu, true); }
            }
            audio.frame(ear);
        }

        const bool hudOn = state == ENGINE_STATE_IN_GAME || menuScreen;
        if (!hudOn) hudW = hudH = 0;       /* tell the next game too */
        if (hudOn && (!scenePath || shotHud)) {
            int lw, lh;
            cv4engine::liveHudLayoutSize(W, H, lw, lh);
            if (lw != hudW || lh != hudH) {
                hudW = lw; hudH = lh;
                char act[64];
                snprintf(act, sizeof act, "ui\tsize\t%d\t%d", lw, lh);
                engine_post_action(act);
            }
            /* The land a city works: a ring round each worked plot, and what
             * every plot it could work yields. */
            /* The signs of the chosen layer of the far view (layer_overlay.cpp). */
            if (cityViewX < 0 && !menuScreen && !scenePath)
                cv4engine::layerOverlaySigns(cityVp, (float)W, (float)H, (int)mapW, (int)mapH, (camLent ? camOwn : cam).zoom >= kFarView,
                                             [&](float x, float z) { return worldRenderer.height().at(x, z); });
            const auto view = cv4engine::liveHudView();
            const bool icons = cityViewX < 0 && !menuScreen && (view->mask & (cv4engine::MapView::Yields | cv4engine::MapView::Resources | cv4engine::MapView::Units));
            if ((cityViewX >= 0 && !menuScreen) || icons) {
                const float (&vp)[16] = cityVp;
                const float ox = -0.5f * mapW, oz = -0.5f * mapH;
                auto screen = [&](float x, float z, ImVec2& out) {
                    float in[3] = { x, std::max(0.0f, worldRenderer.height().at(x, z)), z };
                    globe.bend(in[0], in[1], in[2]);
                    float o[4];
                    for (int c = 0; c < 4; ++c) o[c] = in[0]*vp[c] + in[1]*vp[4+c] + in[2]*vp[8+c] + vp[12+c];
                    if (o[3] <= 0.0001f) return false;
                    out = ImVec2((0.5f + 0.5f * o[0] / o[3]) * W, (0.5f - 0.5f * o[1] / o[3]) * H);
                    return true;
                };
                ImDrawList* dl = ImGui::GetBackgroundDrawList();
                for (const cv4engine::CityPlot& p : cv4engine::liveHudCityPlots()) {
                    const float x = ox + p.x + 0.5f, z = oz + p.y + 0.5f;
                    ImVec2 c, a, b, ring[40];
                    if (!screen(x, z, c) || !screen(x - 0.5f, z, a) || !screen(x + 0.5f, z, b)) continue;
                    bool ok = p.worked;
                    for (int i = 0; i < 40 && ok; ++i)
                        ok = screen(x + 0.44f * cosf(i * cv4engine::kPi / 20), z + 0.44f * sinf(i * cv4engine::kPi / 20), ring[i]);
                    if (ok) dl->AddPolyline(ring, 40, IM_COL32(255, 255, 255, 178), ImDrawFlags_Closed, std::max(1.5f, (b.x - a.x) * 0.025f));
                    cv4engine::liveHudDrawYield(p, c.x, c.y, b.x - a.x);
                }
                /* What the buttons beside the minimap add to the map. */
                if (icons && mapW > 0) {
                    std::vector<cv4_plot_snap> viewPlots; std::vector<cv4_unit_snap> viewUnits;
                    { std::lock_guard<std::mutex> lk(g_state_mu); viewPlots = g_plots; viewUnits = g_units; }
                    std::map<int, const cv4_unit_snap*> top;
                    for (const cv4_unit_snap& u : viewUnits)
                        if (u.x >= 0 && u.y >= 0 && (u.flags & CV4_UNIT_CENTER)) top[u.y * mapW + u.x] = &u;
                    for (int i = 0; i < (int)viewPlots.size(); ++i) {
                        if (!g_fog.showsPlot(viewPlots[(size_t)i])) continue;
                        const int gx = i % mapW, gy = i / mapW;
                        const float x = ox + gx + 0.5f, z = oz + gy + 0.5f;
                        ImVec2 c, a, b;
                        if (!screen(x, z, c) || c.x < -80 || c.y < -80 || c.x > W + 80 || c.y > H + 80) continue;
                        if (!screen(x - 0.5f, z, a) || !screen(x + 0.5f, z, b)) continue;
                        const float wide = b.x - a.x;
                        if (wide < 16) continue;
                        /* The original shows no yields from where its far view begins (issue #20):
                         * 6400 units, where DF_SKY and DF_GLOBE_TERRAIN are complete. */
                        if ((view->mask & cv4engine::MapView::Yields) && view->yields.size() >= ((size_t)i + 1) * 3
                            && (camLent ? camOwn : cam).zoom * cv4engine::kUnitsPerPlot < 6400.0f) {
                            const char* t = view->yields.data() + (size_t)i * 3;
                            if (*t != ' ') cv4engine::liveHudDrawYield({ gx, gy, true, { t[0] - '0', t[1] - '0', t[2] - '0' } }, c.x, c.y, wide);
                        }
                        const float size = std::min(std::max(wide * 0.30f, 16.0f), 44.0f);
                        if (view->mask & cv4engine::MapView::Resources) {
                            const auto it = view->bonus.find(viewPlots[(size_t)i].bonusType);
                            if (viewPlots[(size_t)i].bonusType >= 0 && it != view->bonus.end())
                                cv4engine::liveHudDrawMapIcon(it->second, c.x - wide * 0.28f, c.y - wide * 0.16f, size, IM_COL32(214, 190, 140, 255));
                        }
                        const auto u = top.find(i);
                        if ((view->mask & cv4engine::MapView::Units) && u != top.end() && g_fog.showsUnits(viewPlots[(size_t)i])) {
                            const auto it = view->unit.find(u->second->unitType);
                            const int o = u->second->owner;
                            ImU32 ring = IM_COL32(200, 200, 200, 255);
                            if (o >= 0 && (size_t)o < g_player_colors.size() && g_player_colors[(size_t)o].valid)
                                ring = IM_COL32(g_player_colors[(size_t)o].primaryR, g_player_colors[(size_t)o].primaryG, g_player_colors[(size_t)o].primaryB, 255);
                            if (it != view->unit.end()) cv4engine::liveHudDrawMapIcon(it->second, c.x, c.y - wide * 0.62f, size, ring);
                        }
                    }
                }
            }
            cv4engine::liveHudRender(W, H, (float)mouse_x, (float)mouse_y);
            if (cv4engine::liveHudQuit()) { running = false; leaving = "the game asked to quit"; }
for (std::string act; !scenePath && cv4engine::liveHudScreenHover(act); ) engine_post_action(act.c_str());
        }

        imguiEndFrame();

        /* --shot: models and textures load during the first frame, so take the
         * picture a few frames in, then wait for the GPU to return it. */
        if (shotPath) {
            ++shotFrame;
            if (shotFrame == 5) cv4engine::shotRequest(shotPath);
            if (cv4engine::shotsWritten() > 0) { running = false; leaving = "the picture asked for is written"; }
            else if (cv4engine::shotsFailed() > 0 || shotFrame > 120) {
                fprintf(stderr, "[shot] no image after %d frames\n", shotFrame);
                running = false; exitCode = 3; leaving = "the host is gone";
            }
        }

        bgfx::touch(0);
        bgfx::frame();
    }

    audio.stop();
    /* Said always: without it the log of a crash and of a closed window end the same way. */
    fprintf(stderr, "[engine] leaving the main loop: %s\n", *leaving ? leaving : "no reason noted"); fflush(stderr);
    /* GPU objects must go before bgfx::shutdown(); these otherwise outlive it. */
    if (scenePath) {
        /* Oversized models hide the map; name them. Extents here are for the
         * pose on screen, not the bind pose logged at load time. */
        for (auto& kv : nifCache)
            if (kv.second && kv.second->poseExtent() > 3.0f)
                fprintf(stderr, "[scene] very large model: %.1f plots across: %s\n",
                        kv.second->poseExtent(), kv.first.c_str());
    }
    figurePoses.clear(); fidgets.clear();
    modelPictures.clear();
    menuScene.reset();
    nifCache.clear();
    waterRenderer.release();
    plotRenderer.release();
    cityRenderer.release();
    cv4engine::NifModel::releaseGround();
    worldRenderer.release();
    g_fog.release();
    imguiDestroy();
    bgfx::shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();

    /* The IPC thread is detached and may be blocked in accept(); process exit
     * reaps it. */
    g_ipc_running.store(false);
    return exitCode;
}
