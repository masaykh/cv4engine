// hud_renderer.cpp — finds and loads the interface's pictures for live_hud.cpp.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <sys/stat.h>

#include <bgfx/bgfx.h>
#include "fpk_archive.h"
#include "asset_roots.h"

// texture_loader.cpp
extern bgfx::TextureHandle load_texture_from_file(const char* path, uint32_t* w, uint32_t* h);
extern bgfx::TextureHandle load_texture_from_memory(const void* data, uint32_t size, uint32_t* w, uint32_t* h);
extern bgfx::TextureHandle load_texture_crop(const char* path, int cols, int rows, int col, int row,
                                             uint32_t* w, uint32_t* h, bool additive);

namespace {
std::unordered_map<std::string, bgfx::TextureHandle> g_texCache;
std::unordered_map<std::string, std::pair<float, float>> g_texSizes;
std::vector<cv4engine::FpkArchive*> g_fpks;
bool g_fpksInit = false;

void initFpks() {
    if (g_fpksInit) return;
    g_fpksInit = true;
    for (const std::string& root : cv4engine::defaultAssetRoots()) {
        for (int i = 0; i < 6; ++i) {
            const char* exts[2] = {"FPK", "fpk"};
            for (int e = 0; e < 2; ++e) {
                char p[1024];
                snprintf(p, sizeof p, "%s/Assets/Art%d.%s", root.c_str(), i, exts[e]);
                auto* a = new cv4engine::FpkArchive();
                if (a->open(p)) {
                    g_fpks.push_back(a);
                    fprintf(stderr, "[hud] opened FPK %s (%zu entries)\n", p, a->entries().size());
                } else delete a;
            }
        }
    }
    fprintf(stderr, "[hud] %zu FPK archive(s) indexed\n", g_fpks.size());
}


// Try to load a Civ4 texture from the FPK archives by relative path.
bgfx::TextureHandle fpkTexture(const std::string& relPath) {
    initFpks();
    for (cv4engine::FpkArchive* a : g_fpks) {
        const cv4engine::FpkArchive::Entry* e = a->find(relPath);
        if (!e) continue;
        std::vector<uint8_t> bytes;
        if (a->readEntry(*e, bytes) && !bytes.empty()) {
            uint32_t tw = 0, th = 0;
            bgfx::TextureHandle h =
                load_texture_from_memory(bytes.data(), (uint32_t)bytes.size(), &tw, &th);
            if (!bgfx::isValid(h)) {
                static std::set<std::string> warned;
                if (warned.insert(relPath).second)
                    fprintf(stderr, "[fpk] DECODE-FAIL %s (%zu bytes)\n",
                            relPath.c_str(), bytes.size());
            }
            return h;
        }
    }
    // not in any FPK and (caller already tried loose) -> log the miss once
    static std::set<std::string> missed;
    if (missed.insert(relPath).second)
        fprintf(stderr, "[fpk] MISS %s\n", relPath.c_str());
    return BGFX_INVALID_HANDLE;
}
} // namespace

namespace cv4engine {

/* "path", "path|cols|rows|col|row" for one cell, "...|+" for a cell to be added. */
bgfx::TextureHandle interfaceTexture(const std::string& ref)
{
    auto it = g_texCache.find(ref);
    if (it != g_texCache.end()) return it->second;
    const size_t bar = ref.find('|');
    const std::string path = ref.substr(0, bar);
    int cols = 0, rows = 0, col = 0, row = 0;
    const bool add = ref.size() > 2 && ref.compare(ref.size() - 2, 2, "|+") == 0;
    const bool cell = bar != std::string::npos &&
        sscanf(ref.c_str() + bar, "|%d|%d|%d|%d", &cols, &rows, &col, &row) == 4;
    bgfx::TextureHandle h = BGFX_INVALID_HANDLE;
    uint32_t tw = 0, th = 0;
    auto tryFile = [&](const std::string& p) {
        struct stat st;
        if (stat(p.c_str(), &st) != 0) return false;
        h = cell ? load_texture_crop(p.c_str(), cols, rows, col, row, &tw, &th, add)
                 : load_texture_from_file(p.c_str(), &tw, &th);
        return bgfx::isValid(h);
    };
    if (!path.empty() && !tryFile(path)) {
        bool found = false;
        for (const std::string& root : defaultAssetRoots())
            if (tryFile(root + "/" + path) || tryFile(root + "/Assets/" + path)) { found = true; break; }
        if (!found) h = fpkTexture(path);
    }
    g_texSizes[ref] = { (float)tw, (float)th };
    return g_texCache[ref] = h;
}

bool interfaceTextureSize(const std::string& ref, float& w, float& h)
{
    const auto i = g_texSizes.find(ref);
    if (i == g_texSizes.end() || i->second.first < 1 || i->second.second < 1) return false;
    w = i->second.first; h = i->second.second;
    return true;
}

} // namespace cv4engine
