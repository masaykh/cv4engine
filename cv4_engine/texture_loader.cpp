/* texture_loader.cpp — load a DDS/PNG/JPG/KTX file from disk into a
 * bgfx::TextureHandle. Uses bimg for image format decode.
 *
 * Civ4 BTS ships its main-menu art as DDS (BC1/BC3 compressed) — bimg
 * decodes those directly. Loose textures end up here too.
 */
#include <bgfx/bgfx.h>
#include <bimg/bimg.h>
#include <bimg/decode.h>
#include <bx/allocator.h>
#include <bx/file.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include "platform.h"

static bx::DefaultAllocator g_alloc;

/* bgfx takes a picture with all its smaller sizes, down to one pixel, or none.
 * Some of the game's files stop early (Great_Wall_256.dds has 3 of 9); the
 * rest would be whatever lies behind it. Returns the picture completed, or as it was. */
/* A picture that is there but cannot be turned into a texture is shown purple, as
 * the original shows what it could not draw: the fault is seen, on the right shape,
 * and the log names the file. Only for what is a picture by its first bytes; a file
 * of another kind, or none, gives no texture as before. Each call makes a texture
 * of its own, for the caller to free like any other. */
bgfx::TextureHandle unreadable_picture(const void* data, size_t size, const char* name, uint32_t* out_w, uint32_t* out_h)
{
    const uint8_t* b = (const uint8_t*)data;
    const bool picture = data && size >= 8 && (memcmp(b, "DDS ", 4) == 0 || memcmp(b, "\x89PNG", 4) == 0);
    if (!picture) return BGFX_INVALID_HANDLE;
    static int told = 0;
    if (told++ < 200) fprintf(stderr, "[tex] %s was found but cannot be drawn (%u bytes): shown purple\n", name && *name ? name : "a picture", (unsigned)size);
    enum { N = 8 };
    const bgfx::Memory* mem = bgfx::alloc(N * N * 4);
    for (int i = 0; i < N * N; ++i) { mem->data[i * 4] = 0xff; mem->data[i * 4 + 1] = 0x00; mem->data[i * 4 + 2] = 0xff; mem->data[i * 4 + 3] = 0xff; }
    if (out_w) *out_w = N;
    if (out_h) *out_h = N;
    return bgfx::createTexture2D(N, N, false, 1, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE, mem);
}

bimg::ImageContainer* complete_mips(bimg::ImageContainer* ic, const void* file, size_t size)
{
    /* For tests: every Nth picture counts as one that cannot be read. */
    static const int bad = getenv("CV4_BAD_TEXTURE") ? atoi(getenv("CV4_BAD_TEXTURE")) : 0;
    static int seen = 0;
    if (bad > 0 && ic && ++seen % bad == 0) { bimg::imageFree(ic); return nullptr; }
    /* bimg always reports the whole set; the file's header has the truth. */
    uint32_t stored = 0;
    if (size > 128 && memcmp(file, "DDS ", 4) == 0) memcpy(&stored, (const uint8_t*)file + 28, 4);
    if (stored < 1) return ic;
    if (!ic || ic->m_numMips <= 1 || ic->m_numLayers != 1 || ic->m_cubeMap || ic->m_depth > 1) return ic;
    uint32_t all = 1;
    for (uint32_t s = ic->m_width > ic->m_height ? ic->m_width : ic->m_height; s > 1; s >>= 1) ++all;
    if (stored >= all) return ic;
    bimg::ImageContainer* out = bimg::imageAlloc(&g_alloc, bimg::TextureFormat::RGBA8,
        (uint16_t)ic->m_width, (uint16_t)ic->m_height, 1, 1, false, true);
    if (!out) return ic;
    bimg::ImageMip to, from, last = {};
    for (uint8_t lod = 0; lod < out->m_numMips; ++lod) {
        if (!bimg::imageGetRawData(*out, 0, lod, out->m_data, out->m_size, to)) break;
        uint8_t* d = (uint8_t*)to.m_data;
        if (lod < stored && to.m_width >= 4 && to.m_height >= 4
            && bimg::imageGetRawData(*ic, 0, lod, ic->m_data, ic->m_size, from)) {
            bimg::imageDecodeToRgba8(&g_alloc, d, from.m_data, to.m_width, to.m_height, to.m_width * 4, from.m_format);
        } else {
            const uint8_t* s = last.m_data;
            for (uint32_t y = 0; y < to.m_height; ++y)
                for (uint32_t x = 0; x < to.m_width; ++x)
                    for (int c = 0; c < 4; ++c) {
                        const uint32_t x0 = bx::min(2 * x, last.m_width - 1), x1 = bx::min(2 * x + 1, last.m_width - 1);
                        const uint32_t y0 = bx::min(2 * y, last.m_height - 1), y1 = bx::min(2 * y + 1, last.m_height - 1);
                        d[(y * to.m_width + x) * 4 + c] = (uint8_t)((s[(y0 * last.m_width + x0) * 4 + c] + s[(y0 * last.m_width + x1) * 4 + c]
                                                                   + s[(y1 * last.m_width + x0) * 4 + c] + s[(y1 * last.m_width + x1) * 4 + c] + 2) / 4);
                    }
        }
        last = to;
    }
    static int told = 0;
    if (told++ < 40) fprintf(stderr, "[tex] completed a %ux%u picture that has %d of %u sizes\n", ic->m_width, ic->m_height, (int)stored, all);
    bimg::imageFree(ic);
    return out;
}

/* Decode an in-memory image (DDS/PNG/...) into a bgfx texture. Used for HUD
 * icons extracted from Civ4 .FPK archives (see hud_renderer.cpp). */
bgfx::TextureHandle load_texture_from_memory(const void* data, uint32_t size,
                                             uint32_t* out_w, uint32_t* out_h)
{
    if (!data || !size) return BGFX_INVALID_HANDLE;
    bimg::ImageContainer* ic = complete_mips(bimg::imageParse(&g_alloc, data, size), data, size);
    if (!ic) return unreadable_picture(data, size, "a picture from an archive", out_w, out_h);
    const bgfx::Memory* mem = bgfx::makeRef(ic->m_data, ic->m_size,
        [](void*, void* userData) {
            bimg::imageFree((bimg::ImageContainer*)userData);
        }, ic);
    bgfx::TextureHandle h = bgfx::createTexture2D(
        (uint16_t)ic->m_width, (uint16_t)ic->m_height,
        ic->m_numMips > 1, ic->m_numLayers,
        (bgfx::TextureFormat::Enum)ic->m_format,
        BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE, mem);
    if (out_w) *out_w = ic->m_width;
    if (out_h) *out_h = ic->m_height;
    return h;
}

/* Load an atlas image and crop one cell of a cols×rows grid (col,row 0-based).
 * Used for Civ4 .thm styled icons (advisor bar etc.) and atlas-packed buttons. */
/* The full-size picture as RGBA8, without its smaller copies: bimg::imageConvert()
 * writes past its buffer when those get narrower than a block of four pixels. */
bimg::ImageContainer* picture_rgba8(bx::AllocatorI* alloc, const bimg::ImageContainer& from)
{
    bimg::ImageMip mip;
    if (!bimg::imageGetRawData(from, 0, 0, from.m_data, from.m_size, mip)) return nullptr;
    const uint32_t w = (from.m_width + 3) & ~3u, h = (from.m_height + 3) & ~3u;     /* whole blocks */
    bimg::ImageContainer* out = bimg::imageAlloc(alloc, bimg::TextureFormat::RGBA8, (uint16_t)from.m_width, (uint16_t)from.m_height, 0, 1, false, false);
    if (!out) return nullptr;
    if (w == from.m_width && h == from.m_height) {
        bimg::imageDecodeToRgba8(alloc, out->m_data, mip.m_data, w, h, w * 4, mip.m_format);
        return out;
    }
    if (!bimg::isCompressed(mip.m_format)) {
        bimg::imageDecodeToRgba8(alloc, out->m_data, mip.m_data, from.m_width, from.m_height, from.m_width * 4, mip.m_format);
        return out;
    }
    std::vector<uint8_t> whole((size_t)w * h * 4);
    bimg::imageDecodeToRgba8(alloc, whole.data(), mip.m_data, w, h, w * 4, mip.m_format);
    for (uint32_t y = 0; y < from.m_height; ++y)
        memcpy((uint8_t*)out->m_data + (size_t)y * from.m_width * 4, &whole[(size_t)y * w * 4], (size_t)from.m_width * 4);
    return out;
}

bgfx::TextureHandle load_texture_crop_from_memory(const void* data, uint32_t size, int cols, int rows,
    int col, int row, uint32_t* out_w, uint32_t* out_h, bool additive);
bgfx::TextureHandle load_texture_crop(const char* path, int cols, int rows,
                                      int col, int row, uint32_t* out_w, uint32_t* out_h, bool additive)
{
    if (cols <= 0 || rows <= 0) return BGFX_INVALID_HANDLE;
    FILE* f = fopen(cv4engine::nativePath(path).c_str(), "rb");
    if (!f) return BGFX_INVALID_HANDLE;
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return BGFX_INVALID_HANDLE; }
    void* data = malloc((size_t)sz);
    if (!data) { fclose(f); return BGFX_INVALID_HANDLE; }
    fread(data, 1, (size_t)sz, f); fclose(f);

    bgfx::TextureHandle h = load_texture_crop_from_memory(data, (uint32_t)sz, cols, rows, col, row, out_w, out_h, additive);
    free(data);
    return h;
}

bgfx::TextureHandle load_texture_crop_from_memory(const void* data, uint32_t size, int cols, int rows,
                                                  int col, int row, uint32_t* out_w, uint32_t* out_h, bool additive)
{
    if (cols <= 0 || rows <= 0) return BGFX_INVALID_HANDLE;
    bimg::ImageContainer* ic = bimg::imageParse(&g_alloc, data, size);
    if (!ic) return unreadable_picture(data, size, "a sheet of pictures", out_w, out_h);
    bimg::ImageContainer* rgba = ic;
    if (ic->m_format != bimg::TextureFormat::RGBA8) {
        rgba = picture_rgba8(&g_alloc, *ic);
        bimg::imageFree(ic);
        if (!rgba) return BGFX_INVALID_HANDLE;
    }
    uint32_t W = rgba->m_width, H = rgba->m_height;
    uint32_t cw = W / (uint32_t)cols, ch = H / (uint32_t)rows;
    if (cw == 0 || ch == 0) { bimg::imageFree(rgba); return BGFX_INVALID_HANDLE; }
    if (col < 0 || col >= cols) col = 0;
    if (row < 0 || row >= rows) row = 0;
    uint32_t ox = (uint32_t)col * cw, oy = (uint32_t)row * ch;
    const bgfx::Memory* mem = bgfx::alloc(cw * ch * 4);
    const uint8_t* src = (const uint8_t*)rgba->m_data;
    for (uint32_t y = 0; y < ch; ++y)
        memcpy(mem->data + (size_t)y * cw * 4,
               src + ((size_t)(oy + y) * W + ox) * 4, (size_t)cw * 4);
    /* The interface is only drawn with alpha blending. A picture made to be
     * added comes close when its brightness is its opacity. */
    if (additive) for (uint32_t i = 0; i < cw * ch; ++i) {
        uint8_t* q = mem->data + (size_t)i * 4;
        const int m = q[0] > q[1] ? (q[0] > q[2] ? q[0] : q[2]) : (q[1] > q[2] ? q[1] : q[2]);
        if (m) for (int k = 0; k < 3; ++k) q[k] = (uint8_t)(q[k] * 255 / m);
        q[3] = (uint8_t)(m * q[3] / 255);
    }
    bimg::imageFree(rgba);
    bgfx::TextureHandle h = bgfx::createTexture2D((uint16_t)cw, (uint16_t)ch, false, 1,
        bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE, mem);
    if (out_w) *out_w = cw;
    if (out_h) *out_h = ch;
    return h;
}

bgfx::TextureHandle load_texture_from_file(const char* path,
                                           uint32_t* out_w, uint32_t* out_h)
{
    FILE* f = fopen(cv4engine::nativePath(path).c_str(), "rb");
    if (!f) {
        fprintf(stderr, "[tex] open failed: %s\n", path);
        return BGFX_INVALID_HANDLE;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return BGFX_INVALID_HANDLE; }

    void* data = malloc((size_t)sz);
    if (!data) { fclose(f); return BGFX_INVALID_HANDLE; }
    fread(data, 1, (size_t)sz, f);
    fclose(f);

    bimg::ImageContainer* ic = complete_mips(bimg::imageParse(&g_alloc, data, (uint32_t)sz), data, (size_t)sz);
    if (!ic) {
        const bgfx::TextureHandle purple = unreadable_picture(data, (size_t)sz, path, out_w, out_h);
        free(data);
        if (!bgfx::isValid(purple)) fprintf(stderr, "[tex] parse failed: %s\n", path);
        return purple;
    }
    free(data);

    const bgfx::Memory* mem = bgfx::makeRef(ic->m_data, ic->m_size,
        [](void*, void* userData) {
            bimg::imageFree((bimg::ImageContainer*)userData);
        }, ic);

    bgfx::TextureHandle h = bgfx::createTexture2D(
        (uint16_t)ic->m_width, (uint16_t)ic->m_height,
        ic->m_numMips > 1, ic->m_numLayers,
        (bgfx::TextureFormat::Enum)ic->m_format,
        BGFX_TEXTURE_NONE | BGFX_SAMPLER_NONE,
        mem);

    if (out_w) *out_w = ic->m_width;
    if (out_h) *out_h = ic->m_height;
    fprintf(stderr, "[tex] loaded %s (%ux%u, %d mips, fmt=%d)\n",
            path, ic->m_width, ic->m_height, ic->m_numMips, (int)ic->m_format);
    return h;
}
