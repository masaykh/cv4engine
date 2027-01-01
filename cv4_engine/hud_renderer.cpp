// hud_renderer.cpp — finds and loads the interface's pictures for live_hud.cpp.
#include <cstdint>
#include "platform.h"
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <future>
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
extern bgfx::TextureHandle load_texture_crop_from_memory(const void* data, uint32_t size, int cols, int rows,
    int col, int row, uint32_t* w, uint32_t* h, bool additive);
extern bgfx::TextureHandle load_texture_crop(const char* path, int cols, int rows, int col, int row,
                                             uint32_t* w, uint32_t* h, bool additive);

namespace {
std::unordered_map<std::string, bgfx::TextureHandle> g_texCache;
std::unordered_map<std::string, std::pair<float, float>> g_texSizes;

std::string lowered(std::string s)
{
    for (char& c : s) c = c == '\\' ? '/' : (char)tolower((unsigned char)c);
    return s;
}
bool isPicture(const std::string& lowerName)
{
    const size_t dot = lowerName.find_last_of('.');
    if (dot == std::string::npos) return false;
    const std::string e = lowerName.substr(dot);
    return e == ".dds" || e == ".tga" || e == ".png" || e == ".bmp" || e == ".jpg";
}

/* The art's pictures by bare file name, for a button whose folder is wrong in the
 * rules (the original finds those too). Where: a loose file's path, or the root
 * and the name of an archive's entry. The first root wins, in it a loose file,
 * among several the first by path. Made when first asked for. */
struct Elsewhere { std::string file, root, entry; };
/* The loose pictures of each root, sorted by lower-case path. Walking the folders
 * takes seconds (over 10000 files), so it is started when the program starts. */
typedef std::vector<std::vector<std::pair<std::string, std::string>>> LooseList;
LooseList looseWalk(std::vector<std::string> roots)
{
    namespace fs = std::filesystem;
    LooseList all;
    for (const std::string& root : roots) {
        std::vector<std::pair<std::string, std::string>> found;      /* lower-case path, path */
        std::error_code ec;
        for (fs::recursive_directory_iterator it(fs::path(root + "/Assets/Art"), fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end; it.increment(ec)) {
            try {
                if (!it->is_regular_file(ec)) continue;
                const std::string full = it->path().generic_string(), low = lowered(full);
                if (isPicture(low)) found.push_back({low, full});
            } catch (...) {}                 /* a name this code page can't spell */
        }
        std::sort(found.begin(), found.end());
        all.push_back(std::move(found));
    }
    return all;
}
std::future<LooseList>& looseAhead() { static std::future<LooseList> f; return f; }
const Elsewhere* sameNameElsewhere(const std::string& path)
{
    static std::unordered_map<std::string, Elsewhere> index;
    static bool made = false;
    if (!made) {
        made = true;
        const std::vector<std::string> roots = cv4engine::defaultAssetRoots();
        const LooseList loose = looseAhead().valid() ? looseAhead().get() : looseWalk(roots);
        for (size_t r = 0; r < roots.size(); ++r) {
            const std::string& root = roots[r];
            if (r < loose.size())
                for (const auto& f : loose[r]) index.emplace(f.first.substr(f.first.find_last_of('/') + 1), Elsewhere{f.second, "", ""});
            for (const cv4engine::FpkArchive* a : cv4engine::archivesOf(root)) {
                std::vector<std::pair<std::string, std::string>> in;
                for (const auto& kv : a->entries()) { const std::string low = lowered(kv.first); if (isPicture(low)) in.push_back({low, kv.first}); }
                std::sort(in.begin(), in.end());
                for (const auto& f : in) index.emplace(f.first.substr(f.first.find_last_of('/') + 1), Elsewhere{"", root, f.second});
            }
        }
        fprintf(stderr, "[hud] pictures by name: %zu\n", index.size());
    }
    const std::string low = lowered(path);
    if (low.compare(0, 4, "art/") != 0 || !isPicture(low)) return nullptr;
    const auto i = index.find(low.substr(low.find_last_of('/') + 1));
    return i == index.end() ? nullptr : &i->second;
}
} // namespace

namespace cv4engine {

void interfacePicturesAhead()
{
    if (!looseAhead().valid()) looseAhead() = std::async(std::launch::async, looseWalk, defaultAssetRoots());
}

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
    auto tryFile = [&](const std::string& asGiven) {
        const std::string p = nativePath(asGiven);       /* Linux: a Windows path from the host, any case */
        struct stat st;
        if (stat(p.c_str(), &st) != 0) return false;
        h = cell ? load_texture_crop(p.c_str(), cols, rows, col, row, &tw, &th, add)
                 : load_texture_from_file(p.c_str(), &tw, &th);
        return bgfx::isValid(h);
    };
    auto tryArchives = [&](const std::string& root, const std::string& path) {
        for (const FpkArchive* a : archivesOf(root)) {
            const FpkArchive::Entry* e = a->find(path);
            std::vector<uint8_t> bytes;
            if (!e || !a->readEntry(*e, bytes) || bytes.empty()) continue;
            h = cell ? load_texture_crop_from_memory(bytes.data(), (uint32_t)bytes.size(), cols, rows, col, row, &tw, &th, add)
                     : load_texture_from_memory(bytes.data(), (uint32_t)bytes.size(), &tw, &th);
            return bgfx::isValid(h);
        }
        return false;
    };
    if (!path.empty() && !tryFile(path)) {
        bool found = false;
        for (const std::string& root : defaultAssetRoots())
            if (tryFile(root + "/" + path) || tryFile(root + "/Assets/" + path) || tryArchives(root, path)) { found = true; break; }
        /* Not where the rules say: a picture of that name somewhere else in the art. */
        if (!found) if (const Elsewhere* e = sameNameElsewhere(path)) {
            found = e->file.empty() ? tryArchives(e->root, e->entry) : tryFile(e->file);
            if (found) fprintf(stderr, "[hud] picture %s is not there: using %s\n", path.c_str(), (e->file.empty() ? e->entry : e->file).c_str());
        }
        if (!found) fprintf(stderr, "[hud] no picture %s\n", path.c_str());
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
