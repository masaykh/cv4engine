#include "art_db.h"
#include "platform.h"
#include "nif_model.h"

#include "pugixml.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <unordered_map>
#include "nif_release.h"
#include <niflib.h>
#include <obj/NiBillboardNode.h>
#include <obj/NiTriBasedGeom.h>
#include <obj/NiAlphaProperty.h>
#include <functional>
#include <map>
#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#else
#  include <filesystem>
#  include <vector>
#endif

namespace cv4engine {

void ArtDb::addSearchRoot(const std::string& path)
{
    mRoots.push_back(path);
    archivesOf(path);
}

/* What a mod's archives hold is kept apart from the base game's and from other
 * mods': "_fpk_cache/@Caveman2Cosmos/Art/...". */
static std::string cacheFolderOf(const std::string& root)
{
    std::string p = root;
    std::replace(p.begin(), p.end(), '\\', '/');
    const size_t m = p.find("/Mods/");
    return m == std::string::npos ? std::string() : "/@" + p.substr(p.find_last_of('/') + 1);
}

std::string assetRelative(std::string path)
{
    std::replace(path.begin(), path.end(), '\\', '/');
    std::string low = path;
    for (char& c : low) if (c >= 'A' && c <= 'Z') c += 32;
    size_t at = low.find("_fpk_cache/");
    if (at != std::string::npos) {
        at += 11;
        if (at < path.size() && path[at] == '@') at = path.find('/', at) + 1;
        return path.substr(at);
    }
    at = low.find("/assets/");
    return at == std::string::npos ? std::string() : path.substr(at + 8);
}

std::string ArtDb::resolve(const std::string& rel, bool archivedOnly) const
{
    if (rel.empty()) return std::string();
    /* Folder by folder: loose files, then the folder's archives. */
    /* Archives. Civ4 XML paths are 'Art/...' or 'art/...'; FPK keys
     * normalize to forward-slash. Extract on first miss into a cache dir
     * next to the engine binary, then return the cache path so callers
     * fopen() it as if it were a loose file.
     *
     * Cache root is anchored to the engine's executable directory (NOT
     * CWD), because modhost spawns the engine without resetting CWD —
     * users launching modhost from arbitrary working directories would
     * otherwise scatter caches all over the filesystem. */
    static const std::string cacheRoot = []() {
        std::string s;
#if defined(_WIN32)
        char buf[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, buf, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::string p(buf, n);
            std::replace(p.begin(), p.end(), '\\', '/');
            size_t slash = p.find_last_of('/');
            if (slash != std::string::npos) p.resize(slash);
            s = p + "/_fpk_cache";
        } else {
            s = "./_fpk_cache";
        }
#else
        /* Linux: the user's cache folder; the program's own folder may be read only. */
        const char* x = getenv("XDG_CACHE_HOME");
        const char* h = getenv("HOME");
        if (x && *x)      s = std::string(x) + "/cv4engine/_fpk_cache";
        else if (h && *h) s = std::string(h) + "/.cache/cv4engine/_fpk_cache";
        else              s = "./_fpk_cache";
#endif
        return s;
    }();

#if defined(_WIN32)
    auto winMkdir = [](const std::string& dir) {
        std::string w = dir;
        std::replace(w.begin(), w.end(), '/', '\\');
        _mkdir(w.c_str());   /* errno=EEXIST is fine */
    };
    winMkdir(cacheRoot);
#else
    {
        static bool tried = false;
        if (!tried) {
            tried = true;
            std::error_code ec;
            std::filesystem::create_directories(cacheRoot, ec);
            if (ec) fprintf(stderr, "[artdb] cannot make the cache folder %s: %s\n", cacheRoot.c_str(), ec.message().c_str());
            else    fprintf(stderr, "[artdb] files from archives are kept in %s\n", cacheRoot.c_str());
        }
    }
#endif
    for (const std::string& root : mRoots) {
    if (!archivedOnly) for (const char* sub : { "/", "/Assets/" }) {
        const std::string c = nativePath(root + sub + rel);     /* Linux: the mod's careless case and backslashes */
        if (FILE* fp = fopen(c.c_str(), "rb")) { fclose(fp); return c; }
    }
    const std::string cacheDir = cacheRoot + cacheFolderOf(root);
    for (const FpkArchive* a : archivesOf(root)) {
        const FpkArchive::Entry* e = a->find(rel);
        if (!e) continue;
        /* Cache path mirrors the archive entry's relative path. */
        std::string normRel = rel;
        std::replace(normRel.begin(), normRel.end(), '\\', '/');
        std::string out = cacheDir + "/" + normRel;
        /* Already extracted? */
        FILE* check = fopen(out.c_str(), "rb");
        if (check) { fclose(check); return out; }
        /* Create parent dirs incrementally. */
        size_t slash = out.find_last_of('/');
        if (slash != std::string::npos) {
            std::string parent = out.substr(0, slash);
#if defined(_WIN32)
            for (size_t i = cacheRoot.size() + 1; i <= parent.size(); ++i) {
                if (i == parent.size() || parent[i] == '/')
                    winMkdir(parent.substr(0, i));
            }
#else
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
#endif
        }
        std::vector<uint8_t> bytes;
        if (!a->readEntry(*e, bytes)) {
            fprintf(stderr, "[artdb] FPK extract failed: %s\n", rel.c_str());
            continue;
        }
        FILE* wp = fopen(out.c_str(), "wb");
        if (!wp) {
            fprintf(stderr, "[artdb] cannot write cache: %s (errno=%d %s)\n",
                    out.c_str(), errno, strerror(errno));
            continue;
        }
        fwrite(bytes.data(), 1, bytes.size(), wp);
        fclose(wp);
        fprintf(stderr, "[artdb] FPK extracted: %s -> %s\n", rel.c_str(), out.c_str());
        return out;
    }
    }
    return std::string();
}

/* Forward declarations for helpers defined later in this TU but referenced
 * from ArtDb::load (route-model parsing). */
static uint8_t parseConnectionsMask(const std::string& s);
static uint8_t parseRotationsMask(const std::string& s);
static uint8_t rotMask90CW(uint8_t m, int times90);

/* Recursive walk of a directory, calling `cb` with each file's full path.
 * Defined at the cv4engine namespace scope so both the anonymous-namespace
 * helpers (openModularXml) and the class members (buildTextureIndex) can
 * use it without symbol-collision games. */
static void walkDir(const std::string& dir,
                    const std::function<void(const std::string&)>& cb)
{
#if defined(_WIN32)
    std::string pat = dir; std::replace(pat.begin(), pat.end(), '/', '\\');
    if (!pat.empty() && pat.back() != '\\') pat += '\\';
    pat += "*";
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        std::string child = dir;
        if (!child.empty() && child.back() != '/' && child.back() != '\\') child += '/';
        child += fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) walkDir(child, cb);
        else cb(child);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    /* In name order without regard to case, as Windows lists an NTFS folder: files that
     * add to one another (modules) are then read in the same order on both systems. */
    std::error_code ec;
    std::vector<std::filesystem::directory_entry> all;
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) all.push_back(*it);
    auto upper = [](std::string n) { for (char& c : n) if (c >= 'a' && c <= 'z') c -= 32; return n; };
    std::sort(all.begin(), all.end(), [&](const std::filesystem::directory_entry& a, const std::filesystem::directory_entry& b) {
        return upper(a.path().filename().string()) < upper(b.path().filename().string()); });
    for (const std::filesystem::directory_entry& e : all) {
        std::string child = dir;
        if (!child.empty() && child.back() != '/') child += '/';
        child += e.path().filename().string();
        if (e.is_directory(ec)) walkDir(child, cb);
        else cb(child);
    }
#endif
}

namespace {

/* Open the first XML matching <root>/Assets/XML/<relPath> across all roots.
 * Returns true on success. */
static bool openXml(const std::vector<std::string>& roots,
                    const std::string& relPath,
                    pugi::xml_document& doc)
{
    for (const std::string& root : roots) {
        std::string full = root + "/Assets/XML/" + relPath;
        if (doc.load_file(full.c_str())) {
            fprintf(stderr, "[artdb] loaded %s\n", full.c_str());
            return true;
        }
    }
    fprintf(stderr, "[artdb] missing XML: Assets/XML/%s in any search root\n",
            relPath.c_str());
    return false;
}

/* Civ4 modular XML loader: also reads files matching `*<basename>` under each
 * root's Assets/Modules/ tree, in addition to the base XML. Modules
 * extend the base table — additional ImprovementInfo / ArtInfo entries get
 * appended to the in-memory array, growing the index space past the base
 * count. This mirrors what the retail DLL's MLFEnumerateFiles does. Returns a list of loaded documents in
 * (base, module1, module2, ...) order, owned by the caller. */
static std::vector<std::unique_ptr<pugi::xml_document>> openModularXml(
    const std::vector<std::string>& roots,
    const std::string& relPath)
{
    std::vector<std::unique_ptr<pugi::xml_document>> docs;
    /* Base XML — same lookup as openXml. */
    for (const std::string& root : roots) {
        std::string full = root + "/Assets/XML/" + relPath;
        auto d = std::make_unique<pugi::xml_document>();
        if (d->load_file(full.c_str())) {
            fprintf(stderr, "[artdb] loaded base %s\n", full.c_str());
            docs.push_back(std::move(d));
            break;   /* base comes from first root with the file */
        }
    }
    /* Find the basename of the relative path — modules match by suffix. */
    std::string baseName = relPath;
    size_t s = baseName.find_last_of("/\\");
    if (s != std::string::npos) baseName = baseName.substr(s + 1);
    /* Walk every root's Assets/Modules/ tree for `*<baseName>` files. */
    int moduleCount = 0;
    for (const std::string& root : roots) for (const char* tree : { "/Assets/XML", "/Assets/Modules" }) {
        const bool beside = !strcmp(tree, "/Assets/XML");      /* zAnimals_CIV4ArtDefines_Unit.xml next to the base file */
        walkDir(root + tree, [&](const std::string& full) {
            std::string fn = full;
            size_t fs = fn.find_last_of("/\\");
            if (fs != std::string::npos) fn = fn.substr(fs + 1);
            /* Match suffix `_<baseName>` or exactly `<baseName>` — Civ4
             * convention is `<prefix>_<basename>` but tolerate either. */
            if (fn.size() < baseName.size()) return;
            std::string tail = fn.substr(fn.size() - baseName.size());
            for (char& c : tail) if (c >= 'A' && c <= 'Z') c += 32;
            std::string lcBase = baseName;
            for (char& c : lcBase) if (c >= 'A' && c <= 'Z') c += 32;
            if (tail != lcBase) return;
            if (beside && (fn.size() == baseName.size() || fn[fn.size() - baseName.size() - 1] != '_')) return;
            auto d = std::make_unique<pugi::xml_document>();
            if (d->load_file(full.c_str())) {
                fprintf(stderr, "[artdb] loaded module %s\n", full.c_str());
                docs.push_back(std::move(d));
                ++moduleCount;
            }
        });
    }
    if (moduleCount > 0) {
        fprintf(stderr, "[artdb]   + %d module XML(s) for %s\n",
                moduleCount, baseName.c_str());
    }
    return docs;
}

/* Read an array of (Type, ArtDefineTag) from CIV4{Feature,Bonus,Terrain}Infos.xml.
 * The order is the integer index used in plot snapshots. */
struct InfoEntry { std::string type; std::string artDefTag; };

static std::vector<InfoEntry> readInfoArray(const pugi::xml_document& doc,
                                            const char* parentNodeName,
                                            const char* childNodeName)
{
    std::vector<InfoEntry> out;
    /* Civ4 XMLs typically have either <Civ4XInfos><XInfos><XInfo>...
     * or just <XInfos><XInfo>... — be tolerant. */
    pugi::xml_node root = doc.first_child();
    pugi::xml_node infos = root.child(parentNodeName);
    if (!infos) infos = root;  /* fallback */
    for (pugi::xml_node n = infos.child(childNodeName); n; n = n.next_sibling(childNodeName)) {
        InfoEntry e;
        e.type      = n.child_value("Type");
        e.artDefTag = n.child_value("ArtDefineTag");
        out.push_back(std::move(e));
    }
    return out;
}

/* Units carry their art tag nested in UnitMeshGroups/UnitMeshGroup, split by
 * era: <EarlyArtDefineTag>/<MiddleArtDefineTag>/<LateArtDefineTag>. We use the
 * Early tag as the default (matches a fresh game's Ancient era); fall back to
 * Middle/Late if Early is absent. Type order defines the CyUnit.getUnitType
 * index space, so this mirrors the DLL's CIV4UnitInfos load order. */
static std::vector<InfoEntry> readUnitInfoArray(const pugi::xml_document& doc)
{
    std::vector<InfoEntry> out;
    pugi::xml_node root  = doc.first_child();
    pugi::xml_node infos = root.child("UnitInfos");
    if (!infos) infos = root;
    for (pugi::xml_node n = infos.child("UnitInfo"); n; n = n.next_sibling("UnitInfo")) {
        InfoEntry e;
        e.type = n.child_value("Type");
        pugi::xml_node grps = n.child("UnitMeshGroups");
        pugi::xml_node g    = grps ? grps.child("UnitMeshGroup") : pugi::xml_node();
        if (g) {
            e.artDefTag = g.child_value("EarlyArtDefineTag");
            if (e.artDefTag.empty()) e.artDefTag = g.child_value("MiddleArtDefineTag");
            if (e.artDefTag.empty()) e.artDefTag = g.child_value("LateArtDefineTag");
        }
        out.push_back(std::move(e));
    }
    return out;
}

/* Read ART_DEF_X → ArtInfo (without paths resolved). */
struct RawArt
{
    std::string nif, kfm, shaderNif, shadowAttachNode, shadowNif;
    float shadowScale = 1.0f;
    std::string runLoop, runEnd, patrolSound;
    /* For features: first ModelFile is taken as the "default" nif. */
    float fScale = 1.0f;
    /* Terrain-only carriers. */
    std::string detail;
    int         layerOrder  = 0;
    bool        alphaShader = false;
    uint8_t     blend[16]   = {0};
    std::vector<uint8_t> variants[16];
    std::vector<std::string> tiles[16];     /* features that tile on plot corners */
    std::vector<ArtInfo::Pieces> trees;     /* features of trees: the same for each variety */
    bool played = false;                    /* features: <bAnimated> and no tile art */
    bool symbol = false;                    /* features: one model on the plot (no tile art, not river art) */
};

static std::map<std::string, RawArt> readBonusArtDefs(const pugi::xml_document& doc)
{
    std::map<std::string, RawArt> out;
    pugi::xml_node root = doc.first_child();
    pugi::xml_node arr  = root.child("BonusArtInfos");
    if (!arr) arr = root;
    for (pugi::xml_node n = arr.child("BonusArtInfo"); n; n = n.next_sibling("BonusArtInfo")) {
        RawArt a;
        std::string type = n.child_value("Type");
        a.nif        = n.child_value("NIF");
        a.kfm        = n.child_value("KFM");
        a.shaderNif  = n.child_value("SHADERNIF");
        a.fScale     = (float)atof(n.child_value("fScale"));
        if (a.fScale == 0.0f) a.fScale = 1.0f;
        if (!type.empty()) out[type] = a;
    }
    return out;
}

static std::map<std::string, RawArt> readFeatureArtDefs(const pugi::xml_document& doc)
{
    std::map<std::string, RawArt> out;
    pugi::xml_node root = doc.first_child();
    pugi::xml_node arr  = root.child("FeatureArtInfos");
    if (!arr) arr = root;
    for (pugi::xml_node n = arr.child("FeatureArtInfo"); n; n = n.next_sibling("FeatureArtInfo")) {
        RawArt a;
        std::string type = n.child_value("Type");
        a.fScale = (float)atof(n.child_value("fScale"));
        if (a.fScale == 0.0f) a.fScale = 1.0f;
        /* Forest etc.: walk FeatureVariety/FeatureArtPieces/FeatureArtPiece,
         * take the first ModelFile as the default geometry. */
        pugi::xml_node variety = n.child("FeatureVariety");
        if (!variety) variety = n;
        pugi::xml_node pieces  = variety.child("FeatureArtPieces");
        if (!pieces) pieces = variety;
        pugi::xml_node first   = pieces.child("FeatureArtPiece");
        if (first) a.nif = first.child_value("ModelFile");
        if (a.nif.empty()) a.nif = n.child_value("Model");
        a.played = atoi(n.child_value("bAnimated")) != 0 && !strcmp(n.child_value("TileArtType"), "TILE_ART_TYPE_NONE");
        a.symbol = !strcmp(n.child_value("TileArtType"), "TILE_ART_TYPE_NONE") && atoi(n.child_value("bRiverArt")) == 0;
        /* Ice: a piece for every set of plots round a corner that have it. */
        if (!strcmp(n.child_value("TileArtType"), "TILE_ART_TYPE_HALF_TILING")) {
            for (pugi::xml_node p : pieces.children("FeatureArtPiece")) {
                int mask = 0;
                std::istringstream words(p.child_value("Connections"));
                for (std::string w; words >> w; )
                    mask |= w == "NW" ? 1 : w == "NE" ? 2 : w == "SE" ? 4 : w == "SW" ? 8 : 0;
                if (!mask) continue;
                for (pugi::xml_node f : p.children("ModelFile"))
                    if (*f.child_value()) a.tiles[mask].push_back(f.child_value());
            }
            bool any = false;
            for (const auto& t : a.tiles) any |= !t.empty();
            if (any) a.nif.clear();
        }
        /* Trees: the same pieces, and a set of them for each variety. */
        if (!strcmp(n.child_value("TileArtType"), "TILE_ART_TYPE_TREES")) {
            bool any = false;
            for (pugi::xml_node v : n.children("FeatureVariety")) {
                ArtInfo::Pieces set;
                for (pugi::xml_node p : v.child("FeatureArtPieces").children("FeatureArtPiece")) {
                    int mask = 0;
                    std::istringstream words(p.child_value("Connections"));
                    for (std::string w; words >> w; )
                        mask |= w == "NW" ? 1 : w == "NE" ? 2 : w == "SE" ? 4 : w == "SW" ? 8 : 0;
                    if (!mask) continue;
                    for (pugi::xml_node f : p.children("ModelFile"))
                        if (*f.child_value()) { set.of[mask].push_back(f.child_value()); any = true; }
                }
                a.trees.push_back(set);
            }
            if (!any) a.trees.clear();      /* no piece names a quarter: one model on the plot, as before */
        }
        if (!type.empty()) out[type] = a;
    }
    return out;
}

static std::map<std::string, RawArt> readTerrainArtDefs(const pugi::xml_document& doc)
{
    /* Terrain stores <Path> in the `nif` slot (the mask atlas — 4 cols × 8
     * rows of 128×128 corner-mask pieces)
     * and <Detail> as the tiled base texture. <LayerOrder> + <TextureBlend01..15>
     * drive the alpha-over composite. */
    std::map<std::string, RawArt> out;
    pugi::xml_node root = doc.first_child();
    pugi::xml_node arr  = root.child("TerrainArtInfos");
    if (!arr) arr = root;
    for (pugi::xml_node n = arr.child("TerrainArtInfo"); n; n = n.next_sibling("TerrainArtInfo")) {
        std::string type = n.child_value("Type");
        if (type.empty()) continue;
        RawArt a;
        a.nif         = n.child_value("Path");           /* mask atlas DDS */
        a.detail      = n.child_value("Detail");         /* tiled base DDS */
        a.layerOrder  = atoi(n.child_value("LayerOrder"));
        a.alphaShader = atoi(n.child_value("AlphaShader")) != 0;
        /* TextureBlend01..15: each is one or more "<piece>,<rotation>" pairs.
         * The pairs are variants to choose from. The XML tag name's
         * trailing decimal IS the 4-bit corner pattern (1..15). Rotation is
         * 0/90/180/270 degrees CCW, packed as `(piece << 2) | rotIdx`. */
        for (int pattern = 1; pattern <= 15; ++pattern) {
            char tag[24];
            snprintf(tag, sizeof tag, "TextureBlend%02d", pattern);
            const char* v = n.child_value(tag);
            if (!v || !*v) continue;
            int piece = 0, rotDeg = 0, used = 0;
            for (; sscanf(v, "%d,%d%n", &piece, &rotDeg, &used) == 2; v += used) {
                if (piece < 1 || piece > 32) continue;
                int rotIdx = ((rotDeg % 360) + 360) % 360 / 90; /* 0..3 */
                a.variants[pattern].push_back((uint8_t)((piece << 2) | (rotIdx & 3)));
                a.blend[pattern] = a.variants[pattern][0];
            }
        }
        out[type] = a;
    }
    return out;
}

} /* anonymous namespace */

const EffectArt* ArtDb::effect(const std::string& type)
{
    auto it = mEffects.find(type);
    if (it == mEffects.end()) return nullptr;
    EffectArt& a = it->second;
    if (!mEffectsFound[type]) {
        mEffectsFound[type] = true;
        std::string rel = a.nif;
        for (char& c : rel) if (c == '\\') c = '/';
        const bool kfm = rel.size() > 4 && (rel[rel.size()-1] | 32) == 'm';
        if (kfm) {
            const std::string file = resolve(rel);
            a.kf = unitClip(file, 0, 0);
            const std::string end = clipNamed(file, "explode");
            /* What a rock or grenade does where it lands is a note in its last clip. */
            if (a.missile && !end.empty()) for (const NifModel::Note& n : NifModel::readNotes(end.c_str()))
                if (mEffects.count(n.effect) && n.effect != type) { a.impact = n.effect; break; }
            rel = rel.substr(0, rel.size() - 4) + ".nif";
        }
        a.nif = resolve(rel);
        if (a.nif.empty()) fprintf(stderr, "[fx] %s: no file %s\n", type.c_str(), rel.c_str());
    }
    return a.nif.empty() ? nullptr : &a;
}

const EffectArt* ArtDb::featureEffect(int index) const
{
    auto it = mFeatureEffects.find(index);
    return it == mFeatureEffects.end() ? nullptr : &it->second;
}

const EffectArt* ArtDb::plotEffect(const std::string& type) const
{
    auto it = mPlotEffects.find(type);
    return it == mPlotEffects.end() ? nullptr : &it->second;
}

const EffectArt* ArtDb::layerArt(const std::string& xml, const std::string& type, const std::string& kind, const std::string& tag)
{
    const std::string key = xml + '|' + type + '|' + kind + '|' + tag;
    auto made = mLayerArt.find(key);
    if (made != mLayerArt.end()) return made->second.nif.empty() ? nullptr : &made->second;
    EffectArt& a = mLayerArt[key];
    auto file = mLayerXml.find(xml);
    if (file == mLayerXml.end()) {
        /* <Civ4XInfos><XInfos><XInfo><Type>..</Type><TAG>..</TAG>: every entry's own tags. */
        file = mLayerXml.emplace(xml, std::map<std::string, std::map<std::string, std::string>>()).first;
        for (const auto& d : openModularXml(mRoots, xml))
            for (pugi::xml_node list : d->document_element().children())
                for (pugi::xml_node e : list.children()) {
                    const std::string t = e.child_value("Type");
                    if (t.empty()) continue;
                    for (pugi::xml_node c : e.children()) if (*c.child_value()) file->second[t][c.name()] = c.child_value();
                }
    }
    std::string names;
    auto entry = file->second.find(type);
    if (entry != file->second.end()) { auto v = entry->second.find(tag); if (v != entry->second.end()) names = v->second; }
    if (names.empty()) names = tag;          /* not a tag of the entry: the name itself (feature:FEATURE_X) */
    if (kind == "effect") { if (const EffectArt* e = effect(names)) a = *e; }
    else if (kind == "feature" || kind == "improvement") {
        const std::map<std::string, EffectArt>& looks = kind == "feature" ? mFeatureLooks : mImprovementLooks;
        auto l = looks.find(names);
        if (l != looks.end()) a = l->second;
    }
    if (a.nif.empty()) fprintf(stderr, "[layers] %s: <%s> names %s, which is no %s with a model\n", type.c_str(), tag.c_str(), names.c_str(), kind.c_str());
    return a.nif.empty() ? nullptr : &a;
}

const EffectArt* ArtDb::attachable(const std::string& type)
{
    auto it = mAttachables.find(type);
    return it == mAttachables.end() || it->second.nif.empty() ? nullptr : &it->second;
}

std::string ArtDb::clipNamed(const std::string& kfm, const char* word)
{
    if (kfm.empty()) return std::string();
    unitClip(kfm, 0, 0);                         /* reads the list */
    auto it = mKfm.find(kfm);
    if (it == mKfm.end()) return std::string();
    for (auto& kv : it->second) {
        std::string low = kv.second;
        for (char& c : low) c = (char)tolower((unsigned char)c);
        if (low.find(word, low.find_last_of('/') == std::string::npos ? 0 : low.find_last_of('/')) != std::string::npos) return resolve(kv.second);
    }
    return std::string();
}

bool ArtDb::load()
{
    for (const auto& d : openModularXml(mRoots, "Misc/CIV4EffectInfos.xml"))
        for (pugi::xml_node e : d->first_child().child("EffectInfos").children("EffectInfo")) {
            EffectArt a;
            a.nif = e.child_value("Path");
            a.scale = (float)atof(e.child_value("fScale")); a.rate = (float)atof(e.child_value("fUpdateRate"));
            a.missile = atoi(e.child_value("bIsProjectile")) != 0;
            a.speed = (float)atof(e.child_value("fSpeed")); a.arc = (float)atof(e.child_value("fArcValue"));
            if (a.scale <= 0) a.scale = 1;
            mEffects[e.child_value("Type")] = a;
        }
    for (const auto& d : openModularXml(mRoots, "Misc/CIV4AttachableInfos.xml"))
        for (pugi::xml_node e : d->first_child().child("AttachableInfos").children("AttachableInfo")) {
            EffectArt a;
            std::string rel = e.child_value("Path");
            for (char& c : rel) if (c == '\\') c = '/';
            a.nif = resolve(rel);
            a.scale = (float)atof(e.child_value("fScale"));
            if (a.scale <= 0) a.scale = 1;
            mAttachables[e.child_value("Type")] = a;
        }
    fprintf(stderr, "[artdb] effects: %zu, attachables: %zu\n", mEffects.size(), mAttachables.size());
    /* All XMLs are loaded modularly — base file from Assets/XML/<rel> plus
     * any matching `*_<basename>` files under Assets/Modules/. Entries get
     * concatenated in load order so module-added Types extend the index
     * space past the base count. Mirrors retail BTS's MLFEnumerateFiles. */
    auto featInfoDocs   = openModularXml(mRoots, "Terrain/CIV4FeatureInfos.xml");
    auto bonusInfoDocs  = openModularXml(mRoots, "Terrain/CIV4BonusInfos.xml");
    auto terrInfoDocs   = openModularXml(mRoots, "Terrain/CIV4TerrainInfos.xml");
    auto featArtDocs    = openModularXml(mRoots, "Art/CIV4ArtDefines_Feature.xml");
    auto bonusArtDocs   = openModularXml(mRoots, "Art/CIV4ArtDefines_Bonus.xml");
    auto terrArtDocs    = openModularXml(mRoots, "Art/CIV4ArtDefines_Terrain.xml");
    auto impInfoDocs    = openModularXml(mRoots, "Terrain/CIV4ImprovementInfos.xml");
    auto routeInfoDocs  = openModularXml(mRoots, "Misc/CIV4RouteInfos.xml");
    auto impArtDocs     = openModularXml(mRoots, "Art/CIV4ArtDefines_Improvement.xml");
    auto routeArtDocs   = openModularXml(mRoots, "Art/CIV4ArtDefines_Route.xml");
    if (featInfoDocs.empty() || bonusInfoDocs.empty() || terrInfoDocs.empty()
        || featArtDocs.empty() || bonusArtDocs.empty() || terrArtDocs.empty()) {
        fprintf(stderr, "[artdb] fatal: required base XML missing\n");
        return false;
    }
    /* Concat all modular docs' Infos arrays in load order. */
    auto readInfoArrayMulti = [](const std::vector<std::unique_ptr<pugi::xml_document>>& docs,
                                 const char* parent, const char* child) {
        std::vector<InfoEntry> out;
        for (const auto& d : docs) {
            auto piece = readInfoArray(*d, parent, child);
            out.insert(out.end(), piece.begin(), piece.end());
        }
        return out;
    };
    auto featInfos  = readInfoArrayMulti(featInfoDocs,  "FeatureInfos", "FeatureInfo");
    auto bonusInfos = readInfoArrayMulti(bonusInfoDocs, "BonusInfos",   "BonusInfo");
    auto terrInfos  = readInfoArrayMulti(terrInfoDocs,  "TerrainInfos", "TerrainInfo");
    auto impInfos   = readInfoArrayMulti(impInfoDocs,   "ImprovementInfos", "ImprovementInfo");
    auto routeInfos = readInfoArrayMulti(routeInfoDocs, "RouteInfos",       "RouteInfo");
    /* Merge feature/bonus/terrain art-defs across modular docs. */
    auto mergeArtMaps = [&](const std::vector<std::unique_ptr<pugi::xml_document>>& docs,
                            std::map<std::string, RawArt>(*reader)(const pugi::xml_document&)) {
        std::map<std::string, RawArt> out;
        for (const auto& d : docs) {
            auto piece = reader(*d);
            for (auto& kv : piece) out[kv.first] = kv.second;
        }
        return out;
    };
    auto featArt = mergeArtMaps(featArtDocs,  readFeatureArtDefs);
    auto bonusArt= mergeArtMaps(bonusArtDocs, readBonusArtDefs);
    auto terrArt = mergeArtMaps(terrArtDocs,  readTerrainArtDefs);

    /* Improvement / Route art-defs share the same simple NIF/KFM/fScale
     * layout as bonuses. Merge across modular docs (later docs override
     * by Type — but typically each Type lives in only one doc). */
    auto readSimpleArt = [](const pugi::xml_document& doc,
                            const char* arrName, const char* itemName) {
        std::map<std::string, RawArt> out;
        pugi::xml_node root = doc.first_child();
        pugi::xml_node arr  = root.child(arrName);
        if (!arr) arr = root;
        for (pugi::xml_node n = arr.child(itemName); n; n = n.next_sibling(itemName)) {
            RawArt a;
            std::string type = n.child_value("Type");
            a.nif        = n.child_value("NIF");
            a.kfm        = n.child_value("KFM");
            a.shaderNif  = n.child_value("SHADERNIF");
            a.fScale     = (float)atof(n.child_value("fScale"));
            if (a.fScale == 0.0f) a.fScale = 1.0f;
            a.runLoop    = n.child("AudioRunSounds").child_value("AudioRunTypeLoop");
            a.runEnd     = n.child("AudioRunSounds").child_value("AudioRunTypeEnd");
            a.patrolSound = n.child_value("PatrolSound");
            if (pugi::xml_node sh = n.child("ShadowDef")) {
                a.shadowNif   = sh.child_value("ShadowNIF");
                a.shadowScale = (float)atof(sh.child_value("fShadowScale"));
            }
            if (!type.empty()) out[type] = a;
        }
        return out;
    };
    auto readSimpleArtMulti = [&](const std::vector<std::unique_ptr<pugi::xml_document>>& docs,
                                  const char* arrName, const char* itemName) {
        std::map<std::string, RawArt> out;
        for (const auto& d : docs) {
            auto piece = readSimpleArt(*d, arrName, itemName);
            for (auto& kv : piece) out[kv.first] = kv.second;  /* later wins by Type */
        }
        return out;
    };
    auto impArt   = readSimpleArtMulti(impArtDocs,   "ImprovementArtInfos", "ImprovementArtInfo");
    auto routeArt = readSimpleArtMulti(routeArtDocs, "RouteArtInfos",       "RouteArtInfo");

    /* In the rules' order, if they told it. A module may repeat a type to change it. */
    auto ordered = [this](std::vector<InfoEntry> infos, const char* kind) {
        const std::vector<std::string> types = order ? order(kind) : std::vector<std::string>();
        if (types.empty()) return infos;
        std::unordered_map<std::string, std::string> tags;
        for (const InfoEntry& e : infos) { std::string& t = tags[e.type]; if (!e.artDefTag.empty()) t = e.artDefTag; }
        std::vector<InfoEntry> out;
        for (const std::string& t : types) { InfoEntry e; e.type = t; e.artDefTag = tags[t]; out.push_back(e); }
        return out;
    };
    featInfos  = ordered(featInfos,  "FEATURETYPE");
    bonusInfos = ordered(bonusInfos, "BONUSTYPE");
    terrInfos  = ordered(terrInfos,  "TERRAINTYPE");
    impInfos   = ordered(impInfos,   "IMPROVEMENTTYPE");
    routeInfos = ordered(routeInfos, "ROUTETYPE");

    auto merge = [this](const std::vector<InfoEntry>& infos,
                        const std::map<std::string, RawArt>& art,
                        std::vector<ArtInfo>& out) {
        out.clear();
        out.reserve(infos.size());
        for (const InfoEntry& e : infos) {
            ArtInfo ai;
            /* For info types that don't carry an ArtDefineTag (routes), fall
             * back to the raw Type (e.g. "ROUTE_ROAD") so downstream lookup
             * code has a non-empty name to match on. */
            ai.typeName = e.artDefTag.empty() ? e.type : e.artDefTag;
            auto it = art.find(e.artDefTag);
            if (it != art.end()) {
                const RawArt& r = it->second;
                ai.nif         = resolve(r.nif);
                ai.shaderNif   = resolve(r.shaderNif);
                ai.kfm         = resolve(r.kfm);
                ai.fScale      = r.fScale;
                for (int k = 0; k < 16; ++k) ai.tiles[k] = r.tiles[k];
                ai.trees       = r.trees;
                ai.shadowNif   = resolve(r.shadowNif);
                ai.shadowScale = r.shadowScale;
                ai.detail      = resolve(r.detail);
                ai.layerOrder  = r.layerOrder;
                ai.alphaShader = r.alphaShader;
                memcpy(ai.blend, r.blend, sizeof ai.blend);
                for (int k = 0; k < 16; ++k) ai.variants[k] = r.variants[k];
            }
            out.push_back(std::move(ai));
        }
    };
    merge(featInfos,   featArt,   mFeatures);
    /* Animated features the plain model drawing cannot show: shapes that turn to
     * the camera, or no shapes at all. The effect player takes them. */
    mFeatureEffects.clear();
    mFeatureSymbol.assign(mFeatures.size(), 0);
    std::vector<uint8_t> featureStill(mFeatures.size(), 0);
    for (size_t i = 0; i < featInfos.size() && i < mFeatures.size(); ++i) {
        auto raw = featArt.find(featInfos[i].artDefTag);
        ArtInfo& f = mFeatures[i];
        if (raw != featArt.end()) { mFeatureSymbol[i] = raw->second.symbol; featureStill[i] = raw->second.symbol && !raw->second.played; }
        /* One that is not animated is shown the same way, standing still, if it is
         * all see-through shapes turned to the camera (blessed lands). */
        const bool still = featureStill[i] != 0;
        if (raw == featArt.end() || !(raw->second.played || still) || f.nif.empty() || !f.shaderNif.empty()) continue;
        /* A solid body (a ruin with smoke over it) stays a lit model. */
        bool turns = false, shapes = false, solid = false;
        try {
            std::vector<Niflib::NiObjectRef> blocks = Niflib::ReadNifList(f.nif);
            const NifRelease release(blocks);
            for (const Niflib::NiObjectRef& o : blocks) {
                turns |= Niflib::DynamicCast<Niflib::NiBillboardNode>(o) != nullptr;
                Niflib::NiTriBasedGeomRef g = Niflib::DynamicCast<Niflib::NiTriBasedGeom>(o);
                if (!g) continue;
                shapes = true;
                Niflib::NiAlphaPropertyRef a = Niflib::DynamicCast<Niflib::NiAlphaProperty>(
                    g->GetPropertyByType(Niflib::NiAlphaProperty::TYPE));
                solid |= !a || !(a->GetFlags() & 1);
            }
        } catch (...) { continue; }
        if (shapes && (!turns || solid)) continue;
        if (still && !shapes) continue;
        EffectArt a;
        a.nif = f.nif; a.scale = f.fScale > 0 ? f.fScale : 1.0f; a.still = still;
        mFeatureEffects[(int)i] = a;
        fprintf(stderr, "[artdb] feature %s is played as an effect (%s)\n", featInfos[i].type.c_str(), turns ? "faces the camera" : "no shapes");
        f.nif.clear();
    }
    /* Every feature by its type, for a map layer's art="feature:TAG" (layerArt). */
    mFeatureLooks.clear(); mImprovementLooks.clear(); mLayerArt.clear(); mLayerXml.clear();
    for (size_t i = 0; i < featInfos.size() && i < mFeatures.size(); ++i) {
        EffectArt a;
        a.nif = !mFeatures[i].shaderNif.empty() ? mFeatures[i].shaderNif : mFeatures[i].nif;
        if (mFeatureEffects.count((int)i)) a.nif = mFeatureEffects[(int)i].nif;
        a.scale = mFeatures[i].fScale > 0 ? mFeatures[i].fScale : 1.0f;
        a.still = featureStill[i] != 0;
        if (!a.nif.empty()) mFeatureLooks[featInfos[i].type] = a;
    }
    /* A plot effect is drawn as the feature its <DefaultFeatureGraphics> names
     * (CvPlot::updateFeatureSymbol in the mod's DLL). */
    mPlotEffects.clear();
    for (const auto& d : openModularXml(mRoots, "Terrain/CIV4PlotEffectInfos.xml"))
        for (pugi::xml_node e : d->first_child().child("PlotEffectInfos").children("PlotEffectInfo")) {
            const std::string type = e.child_value("Type"), as = e.child_value("DefaultFeatureGraphics");
            if (type.empty() || as.empty()) continue;
            for (size_t i = 0; i < featInfos.size() && i < mFeatures.size(); ++i) {
                if (featInfos[i].type != as) continue;
                EffectArt a;
                a.nif = !mFeatures[i].shaderNif.empty() ? mFeatures[i].shaderNif : mFeatures[i].nif;
                if (mFeatureEffects.count((int)i)) a.nif = mFeatureEffects[(int)i].nif;
                a.scale = mFeatures[i].fScale > 0 ? mFeatures[i].fScale : 1.0f;
                a.still = featureStill[i] != 0;
                if (!a.nif.empty()) mPlotEffects[type] = a;
                break;
            }
        }
    if (!mPlotEffects.empty()) fprintf(stderr, "[artdb] plot effects: %zu\n", mPlotEffects.size());
    merge(bonusInfos,  bonusArt,  mBonuses);
    merge(terrInfos,   terrArt,   mTerrains);
    merge(impInfos,    impArt,    mImprovements);
    for (size_t i = 0; i < impInfos.size() && i < mImprovements.size(); ++i) {       /* for layerArt */
        EffectArt a;
        a.nif = !mImprovements[i].shaderNif.empty() ? mImprovements[i].shaderNif : mImprovements[i].nif;
        a.scale = mImprovements[i].fScale > 0 ? mImprovements[i].fScale : 1.0f;
        if (!a.nif.empty()) mImprovementLooks[impInfos[i].type] = a;
    }
    merge(routeInfos,  routeArt,  mRoutes);

    /* Units: CIV4UnitInfos.xml (Type + nested Early/Middle/LateArtDefineTag) →
     * CIV4ArtDefines_Unit.xml (UnitArtInfo NIF/KFM/fScale). Modular-merged in
     * load order so the index space matches CyUnit.getUnitType. */
    auto unitInfoDocs = openModularXml(mRoots, "Units/CIV4UnitInfos.xml");
    auto unitArtDocs  = openModularXml(mRoots, "Art/CIV4ArtDefines_Unit.xml");
    std::vector<InfoEntry> unitInfos;
    for (const auto& d : unitInfoDocs) {
        auto piece = readUnitInfoArray(*d);
        unitInfos.insert(unitInfos.end(), piece.begin(), piece.end());
    }
    unitInfos = ordered(unitInfos, "UNITTYPE");
    auto unitArt = readSimpleArtMulti(unitArtDocs, "UnitArtInfos", "UnitArtInfo");
    merge(unitInfos, unitArt, mUnits);
    for (const InfoEntry& e : unitInfos) if (!e.artDefTag.empty()) mUnitFirst[e.type] = e.artDefTag;
    for (const auto& kv : unitArt) {
        ArtInfo a;
        a.typeName = kv.first;
        a.nif = kv.second.nif;             a.shaderNif = kv.second.shaderNif;
        a.kfm = kv.second.kfm;             a.fScale    = kv.second.fScale;
        a.shadowNif = kv.second.shadowNif; a.shadowScale = kv.second.shadowScale;
        a.runLoop = kv.second.runLoop;     a.runEnd = kv.second.runEnd;
        a.patrolSound = kv.second.patrolSound;
        mUnitArt[kv.first] = a;
    }
    for (const auto& d : unitInfoDocs) {
        pugi::xml_node infos = d->first_child().child("UnitInfos");
        for (pugi::xml_node n = infos.child("UnitInfo"); n; n = n.next_sibling("UnitInfo"))
            mUnitFormation[n.child_value("Type")] = n.child_value("FormationType");
    }
    for (const auto& d : openModularXml(mRoots, "Units/CIV4FormationInfos.xml")) {
        for (pugi::xml_node n = d->first_child().child("UnitFormation"); n; n = n.next_sibling("UnitFormation")) {
            bool idle = false, battle = false;
            for (pugi::xml_node e = n.child("EventMaskList").child("EventType"); e; e = e.next_sibling("EventType")) {
                idle   |= !strcmp(e.child_value(), "ENTITY_EVENT_IDLE");
                battle |= !strcmp(e.child_value(), "ENTITY_EVENT_BEGIN_COMBAT");
            }
            if (!idle && !battle) continue;
            std::vector<FormationSlot> slots;
            for (pugi::xml_node e = n.child("UnitEntry"); e; e = e.next_sibling("UnitEntry")) {
                if (strcmp(e.child_value("UnitEntryType"), "UNIT") != 0) continue;
                auto num = [](const char* t) { return (float)atof(t); };
                slots.push_back({ num(e.child("Position").child_value("x")),
                                  num(e.child("Position").child_value("y")),
                                  num(e.child_value("PositionRadius")),
                                  num(e.child_value("Direction")),
                                  num(e.child_value("DirVariation")) });
            }
            const std::string type = n.child_value("FormationType"), count = std::to_string(slots.size());
            if (battle) mFormations.emplace(type + "/battle" + count, slots);   /* first row wins */
            if (idle)   mFormations.emplace(type + "/" + count, slots);
        }
    }
    fprintf(stderr, "[artdb] unit art=%zu idle formations=%zu\n", mUnitArt.size(), mFormations.size());

    fprintf(stderr, "[artdb] features=%zu bonuses=%zu terrains=%zu improvements=%zu routes=%zu units=%zu\n",
            mFeatures.size(), mBonuses.size(), mTerrains.size(),
            mImprovements.size(), mRoutes.size(), mUnits.size());
    /* Build the bare-filename texture index across all asset roots so NifModel
     * texture lookups behave like retail Civ4 (find by filename, not by full
     * relative path). */
    buildTextureIndex();

    /* RouteModelInfos — neighbour-pattern-driven road NIF table (per
     * CIV4RouteModelInfos.xml). Loaded last so resolve() is fully primed. */
    auto routeModelDocs = openModularXml(mRoots, "Art/CIV4RouteModelInfos.xml");
    mRouteModels.clear();
    for (const auto& d : routeModelDocs) {
        pugi::xml_node root = d->first_child();
        pugi::xml_node arr  = root.child("RouteModelInfos");
        if (!arr) arr = root;
        for (pugi::xml_node n = arr.child("RouteModelInfo"); n; n = n.next_sibling("RouteModelInfo")) {
            RouteModel rm;
            rm.routeType       = n.child_value("RouteType");
            rm.modelFileKey    = n.child_value("ModelFileKey");
            const std::string file = n.child_value("ModelFile");
            rm.nifPath         = resolve(file);
            rm.connectionMask  = parseConnectionsMask(n.child_value("Connections"));
            rm.rotationsMask   = parseRotationsMask(n.child_value("Rotations"));
            if (!rm.nifPath.empty()) mRouteModels.push_back(rm);
            /* The commonest shapes (straights, gentle bends) ship only as
             * numbered variants, RoadB03-000.nif and up; the picker chooses
             * among them per plot. */
            const size_t dot = file.rfind('.');
            if (dot == std::string::npos) continue;
            for (int v = 0; v < 10; ++v) {
                char num[8];
                snprintf(num, sizeof num, "-%03d", v);
                rm.nifPath = resolve(file.substr(0, dot) + num + file.substr(dot));
                if (rm.nifPath.empty()) break;
                mRouteModels.push_back(rm);
            }
        }
    }
    fprintf(stderr, "[artdb] route models loaded: %zu entries (from %zu docs)\n",
            mRouteModels.size(), routeModelDocs.size());
    /* Spot-check: print first resolved feature + bonus. */
    for (size_t i = 0; i < mFeatures.size(); ++i) {
        if (!mFeatures[i].nif.empty()) {
            fprintf(stderr, "[artdb]   feature[%zu] %s -> %s\n",
                    i, mFeatures[i].typeName.c_str(), mFeatures[i].nif.c_str());
            break;
        }
    }
    for (size_t i = 0; i < mBonuses.size(); ++i) {
        if (!mBonuses[i].nif.empty() || !mBonuses[i].shaderNif.empty()) {
            const std::string& p = !mBonuses[i].shaderNif.empty() ? mBonuses[i].shaderNif : mBonuses[i].nif;
            fprintf(stderr, "[artdb]   bonus[%zu] %s -> %s\n",
                    i, mBonuses[i].typeName.c_str(), p.c_str());
            break;
        }
    }
    return true;
}

const ArtInfo* ArtDb::feature(int index) const
{
    if (index < 0 || (size_t)index >= mFeatures.size()) return nullptr;
    return &mFeatures[index];
}
const ArtInfo* ArtDb::bonus(int index) const
{
    if (index < 0 || (size_t)index >= mBonuses.size()) return nullptr;
    return &mBonuses[index];
}
static bool isTextureExt(const std::string& path)
{
    auto ends = [&](const char* suf) {
        size_t n = strlen(suf), m = path.size();
        if (m < n) return false;
        for (size_t i = 0; i < n; ++i) {
            char a = path[m - n + i]; if (a >= 'A' && a <= 'Z') a += 32;
            char b = suf[i];          if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) return false;
        }
        return true;
    };
    return ends(".dds") || ends(".tga") || ends(".bmp");
}

static std::string lowercase(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

static std::string baseNameOf(const std::string& path)
{
    size_t s = path.find_last_of("/\\");
    return s == std::string::npos ? path : path.substr(s + 1);
}

/* "C:/.../Assets/Art/Terrain/X/y.nif" or "art/terrain/x/y.dds" -> "art/terrain/x" */
static std::string artFolderOf(const std::string& path)
{
    std::string p = lowercase(path);
    for (char& c : p) if (c == '\\') c = '/';
    size_t art = p.rfind("/art/");
    if (art != std::string::npos) p.erase(0, art + 1);
    const size_t s = p.find_last_of('/');
    return s == std::string::npos ? std::string() : p.substr(0, s);
}

void ArtDb::buildTextureIndex()
{
    /* Walk every search root's Assets/Art/ tree, plus FPK contents, and
     * index by lowercased basename. Search-root order matters: the first is
     * preferred (mod → BTS → Warlords → vanilla — same as resolve()). */
    mTextureIndex.clear();
    /* Entries of archives are kept by their name there, behind "fpk:"; resolve()
     * extracts them when asked. */
    for (const std::string& root : mRoots) {
        walkDir(root + "/Assets/Art", [this](const std::string& full) {
            if (isTextureExt(full))
                mTextureIndex[lowercase(baseNameOf(full))].push_back(full);
        });
        for (const FpkArchive* a : archivesOf(root))
            for (const auto& kv : a->entries())
                if (isTextureExt(kv.first))
                    mTextureIndex[lowercase(baseNameOf(kv.first))].push_back("fpk:" + kv.first);
    }
    int rescued = 0;
    for (auto& kv : mTextureIndex) {
        const std::string first = kv.second.front();
        std::stable_partition(kv.second.begin(), kv.second.end(), [](const std::string& p) {
            return lowercase(p).find("art/interface/") == std::string::npos;
        });
        rescued += first != kv.second.front();
    }
    fprintf(stderr, "[artdb] texture index: %zu unique filenames (%d also used by a button)\n",
            mTextureIndex.size(), rescued);
}

std::string ArtDb::findTexture(const std::string& filename, const std::string& nifPath) const
{
    if (filename.empty()) return std::string();
    auto it = mTextureIndex.find(lowercase(baseNameOf(filename)));
    if (it == mTextureIndex.end()) return std::string();
    const std::string* pick = &it->second.front();
    if (it->second.size() > 1 && !nifPath.empty()) {
        /* The model's own folder, then the shared one, then wherever. */
        const std::string want[2] = { artFolderOf(nifPath), artFolderOf("Assets/Art/Shared/x") };
        bool found = false;
        for (int k = 0; k < 2 && !found; ++k)
            for (const std::string& p : it->second)
                if (artFolderOf(p.compare(0, 4, "fpk:") == 0 ? p.substr(4) : p) == want[k]) { pick = &p; found = true; break; }
    }
    /* FPK entry — translate to extracted path via resolve(). */
    if (pick->compare(0, 4, "fpk:") == 0)
        return resolve(pick->substr(4));
    return *pick;
}

/* Parse a "Connections" string from CIV4RouteModelInfos into an 8-bit mask.
 * "-" → 0; otherwise space-separated tokens in {N, NE, E, SE, S, SW, W, NW}. */
static uint8_t parseConnectionsMask(const std::string& s)
{
    if (s.empty() || s == "-") return 0;
    static const struct { const char* tok; uint8_t bit; } kDirs[] = {
        {"NE", 1}, {"NW", 7}, {"SE", 3}, {"SW", 5},  /* match 2-char first */
        {"N", 0},  {"E", 2},  {"S", 4},  {"W", 6},
    };
    uint8_t mask = 0;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        bool matched = false;
        for (auto& d : kDirs) {
            size_t n = strlen(d.tok);
            if (i + n <= s.size() && strncmp(s.c_str() + i, d.tok, n) == 0
                && (i + n == s.size() || s[i+n] == ' ' || s[i+n] == '\t')) {
                mask |= (1 << d.bit);
                i += n;
                matched = true;
                break;
            }
        }
        if (!matched) { ++i; }  /* skip junk char */
    }
    return mask;
}

/* Parse "0 90 180 270" → bitmask {bit0=0°, bit1=90°, bit2=180°, bit3=270°}. */
static uint8_t parseRotationsMask(const std::string& s)
{
    uint8_t mask = 0;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        if (i >= s.size()) break;
        int v = atoi(s.c_str() + i);
        if (v == 0)   mask |= 0x01;
        if (v == 90)  mask |= 0x02;
        if (v == 180) mask |= 0x04;
        if (v == 270) mask |= 0x08;
        while (i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;
    }
    return mask;
}

/* Rotate 8-bit cyclic mask CW by k*45° steps (each bit covers 45° because
 * we have 8 directions). For our compass-bit layout (N=0, NE=1, E=2, ...),
 * one 90° CW rotation moves N→E = 2 bit positions. So rot90 = shift by 2. */
static uint8_t rotMask90CW(uint8_t m, int times90)
{
    times90 = ((times90 % 4) + 4) % 4;
    for (int k = 0; k < times90; ++k)
        m = (uint8_t)(((m << 2) | (m >> 6)) & 0xff);
    return m;
}

const RouteModel* ArtDb::findRouteModel(int routeIdx, uint8_t plotMask,
                                        uint32_t variantSeed,
                                        int& outRotationDeg) const
{
    outRotationDeg = 0;
    if (routeIdx < 0 || (size_t)routeIdx >= mRoutes.size()) return nullptr;
    const std::string& wantType = mRoutes[routeIdx].typeName;
    if (wantType.empty()) return nullptr;
    /* Walk through valid rotation angles checking if any model+rotation
     * combo turns the model's native pattern into the plot's pattern.
     * Prefer rotation 0 when possible — fewer transformation surprises. */
    std::vector<const RouteModel*> matches;
    int bestRot = 0;
    for (int rotIdx = 0; rotIdx < 4; ++rotIdx) {
        int rotDeg = rotIdx * 90;
        uint8_t rotBit = (uint8_t)(1 << rotIdx);
        for (const RouteModel& rm : mRouteModels) {
            if (rm.routeType != wantType) continue;
            if ((rm.rotationsMask & rotBit) == 0) continue;
            if (rotMask90CW(rm.connectionMask, rotIdx) != plotMask) continue;
            matches.push_back(&rm);
        }
        if (!matches.empty()) { bestRot = rotDeg; break; }
    }
    if (matches.empty()) return nullptr;
    outRotationDeg = bestRot;
    /* Deterministic variant pick — same plot picks same NIF every load. */
    return matches[variantSeed % matches.size()];
}

const ArtInfo* ArtDb::improvement(int index) const
{
    if (index < 0 || (size_t)index >= mImprovements.size()) return nullptr;
    return &mImprovements[index];
}
const ArtInfo* ArtDb::route(int index) const
{
    if (index < 0 || (size_t)index >= mRoutes.size()) return nullptr;
    return &mRoutes[index];
}
const ArtInfo* ArtDb::terrain(int index) const
{
    if (index < 0 || (size_t)index >= mTerrains.size()) return nullptr;
    return &mTerrains[index];
}
const ArtInfo* ArtDb::unit(int index) const
{
    if (index < 0 || (size_t)index >= mUnits.size()) return nullptr;
    return &mUnits[index];
}

const ArtInfo* ArtDb::unitArt(const std::string& tag)
{
    auto it = mUnitArt.find(tag);
    if (it == mUnitArt.end()) return nullptr;
    ArtInfo& a = it->second;
    bool& ready = mUnitArtReady[tag];
    if (!ready) {
        ready = true;
        a.nif = resolve(a.nif);  a.shaderNif = resolve(a.shaderNif);
        a.kfm = resolve(a.kfm);  a.shadowNif = resolve(a.shadowNif);
    }
    return &a;
}

const std::vector<ArtDb::FormationSlot>&
ArtDb::idleFormation(const std::string& unitType, int count) const
{
    return formation(unitType, "/" + std::to_string(count));
}

const std::vector<ArtDb::FormationSlot>&
ArtDb::battleFormation(const std::string& unitType, int count) const
{
    return formation(unitType, "/battle" + std::to_string(count));
}

/* KFM layout (Gamebryo 2.0.0.0b), worked out from the game's files: a header
 * line, one byte, then length-prefixed strings and 32-bit numbers. */
static std::map<int, std::string> readKfm(const std::string& path)
{
    std::map<int, std::string> out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    std::vector<char> d;
    char buf[8192];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0; ) d.insert(d.end(), buf, buf + n);
    fclose(f);
    size_t i = 0;
    while (i < d.size() && d[i] != '\n') ++i;
    /* 1.2.4b (cottage to town) lacks the byte and names each clip. */
    const bool old = std::string(d.data(), i).find("Version 1.") != std::string::npos;
    i += old ? 1 : 2;
    bool ok = true;
    auto num = [&]() -> uint32_t {
        uint32_t v = 0;
        if (i + 4 > d.size()) { ok = false; return 0; }
        memcpy(&v, d.data() + i, 4); i += 4;
        return v;
    };
    auto str = [&]() -> std::string {
        const uint32_t n = num();
        if (!ok || n > d.size() - i) { ok = false; return std::string(); }
        std::string s(d.data() + i, n); i += n;
        return s;
    };
    str(); str();                                  /* NIF, master node */
    for (int k = 0; k < 4; ++k) num();             /* default transitions */
    const uint32_t clips = num();
    for (uint32_t c = 0; ok && c < clips; ++c) {
        const int code = (int)(num() & 0xffff);    /* some files set higher bits */
        if (old) str();
        const std::string kf = str();
        num();
        const uint32_t links = num();
        for (uint32_t l = 0; ok && l < links; ++l) {
            num();
            if (num() == 5) continue;
            num();
            for (uint32_t k = num(); ok && k > 0; --k) { str(); str(); }
            for (uint32_t k = num(); ok && k > 0; --k) { num(); num(); }
        }
        if (ok) out.emplace(code, kf);
    }
    if (!ok) fprintf(stderr, "[artdb] KFM ends early: %s (%zu clips read)\n", path.c_str(), out.size());
    return out;
}

/* Where a clip's file is. Looking for a file goes through the folders and archives, and the
 * clip of every figure on the screen is asked for in every frame (a sixth of the frame's
 * time, profile of 2027-01-01): each is looked for once. */
static const std::string& clipFile(const ArtDb& db, const std::string& rel)
{
    static std::unordered_map<std::string, std::string> found;
    auto it = found.find(rel);
    if (it == found.end()) it = found.emplace(rel, db.resolve(rel)).first;
    return it->second;
}

std::string ArtDb::unitClip(const std::string& kfm, int category, int variant)
{
    if (kfm.empty()) return std::string();
    auto it = mKfm.find(kfm);
    if (it == mKfm.end()) {
        /* Clips are named relative to the KFM, which may sit in an archive: go
         * through resolve() with a path relative to Assets. */
        std::string rel = assetRelative(kfm);
        if (rel.empty()) rel = kfm;
        const std::string dir = rel.substr(0, rel.find_last_of('/') + 1);
        std::map<int, std::string> codes = readKfm(kfm);
        for (auto& kv : codes) {
            std::string p = dir + kv.second;
            for (char& c : p) if (c == '\\') c = '/';
            for (size_t k; (k = p.find("/./")) != std::string::npos; ) p.erase(k, 2);
            for (size_t k; (k = p.find("/../")) != std::string::npos && k > 0; ) {
                const size_t b = p.rfind('/', k - 1);
                p.erase(b == std::string::npos ? 0 : b, k + 3 - (b == std::string::npos ? 0 : b));
            }
            kv.second = p;                         /* resolved on first use */
        }
        it = mKfm.emplace(kfm, std::move(codes)).first;
    }
    /* <DefaultTo> in Civ4AnimationInfos.xml; -1 ends in the idle animation. */
    static const std::map<int, int> next = {
        {20,30},{21,31},{22,32},{24,33},{25,34},{12,24},{30,20},{31,21},{32,22},{33,24},{34,25},
        {50,51},{52,51},{53,54},{55,54},{56,57},{58,57},{59,60},{61,60},{62,63},{64,63},
        {65,62},{66,63},{67,64},{70,10},{71,10},{72,10},{42,32},
    };
    for (int hop = 0; hop < 4; ++hop) {
        std::vector<std::string*> have;
        for (auto& kv : it->second) if (kv.first >= 1000 && kv.first % 1000 == category) have.push_back(&kv.second);
        for (size_t k = 0; k < have.size(); ++k) {
            const std::string& p = clipFile(*this, *have[(k + (size_t)std::max(0, variant)) % have.size()]);
            if (!p.empty()) return p;
        }
        auto n = next.find(category);
        if (n == next.end()) break;
        category = n->second;
    }
    return std::string();
}

std::string ArtDb::landClip(const std::string& kfm, int state)
{
    if (kfm.empty()) return std::string();
    unitClip(kfm, 0, 0);                         /* reads the list */
    auto it = mKfm.find(kfm);
    if (it == mKfm.end()) return std::string();
    for (int s : { state, 1, 0 }) {              /* oil has only the first two */
        auto c = it->second.find(s);
        if (c == it->second.end()) continue;
        const std::string& p = clipFile(*this, c->second);
        if (!p.empty()) return p;
    }
    return std::string();
}

const std::vector<ArtDb::FormationSlot>&
ArtDb::formation(const std::string& unitType, const std::string& key) const
{
    static const std::vector<FormationSlot> none;
    auto f = mUnitFormation.find(unitType);
    if (f != mUnitFormation.end()) {
        auto it = mFormations.find(f->second + key);
        if (it != mFormations.end()) return it->second;
    }
    auto it = mFormations.find("FORMATION_TYPE_DEFAULT" + key);
    return it != mFormations.end() ? it->second : none;
}

const ArtInfo* ArtDb::unitOfType(const std::string& type)
{
    auto it = mUnitFirst.find(type);
    return it == mUnitFirst.end() ? nullptr : unitArt(it->second);
}

const ArtDb::BuildingArt* ArtDb::building(const std::string& type)
{
    if (mBuildings.empty()) {
        mBuildings[""];                          /* read once, even if it fails */
        std::unordered_map<std::string, BuildingArt> art;
        for (const auto& d : openModularXml(mRoots, "Art/CIV4ArtDefines_Building.xml"))
            for (pugi::xml_node n : d->document_element().child("BuildingArtInfos").children("BuildingArtInfo")) {
                BuildingArt a;
                a.nif = n.child_value("NIF");
                a.lsystem = n.child_value("LSystem");
                a.fScale = n.child("fScale").text().as_float(1.0f);
                art[n.child_value("Type")] = a;
            }
        int order = 0;
        for (const auto& d : openModularXml(mRoots, "Buildings/CIV4BuildingInfos.xml"))
            for (pugi::xml_node n : d->document_element().child("BuildingInfos").children("BuildingInfo")) {
                auto it = art.find(n.child_value("ArtDefineTag"));
                BuildingArt a = it != art.end() ? it->second : BuildingArt();
                a.priority = n.child("fVisibilityPriority").text().as_float(0.0f);
                a.order = order++;
                mBuildings[n.child_value("Type")] = a;
            }
        fprintf(stderr, "[artdb] %zu buildings, %zu building art entries\n", mBuildings.size() - 1, art.size());
    }
    auto it = mBuildings.find(type);
    if (it == mBuildings.end() || type.empty()) return nullptr;
    BuildingArt& a = it->second;
    if (!a.nif.empty() && a.nif.find(':') == std::string::npos) a.nif = resolve(a.nif);
    return &a;
}

} // namespace cv4engine
