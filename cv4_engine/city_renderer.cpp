#include "city_renderer.h"
#include "nif_release.h"
#include "live_hud.h"
#include "asset_roots.h"
#include "view_math.h"
#include <bx/math.h>
#include <dear-imgui/imgui.h>
#include "imgui/imgui.h"
#include <algorithm>
#include <atomic>
#include <mutex>
#include <functional>
#include <math.h>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <niflib.h>
#include <obj/NiAlphaProperty.h>
#include <obj/NiMaterialProperty.h>
#include <obj/NiNode.h>
#include <obj/NiSourceTexture.h>
#include <obj/NiTexturingProperty.h>
#include <obj/NiTriBasedGeom.h>
#include <obj/NiTriBasedGeomData.h>

extern bgfx::TextureHandle load_texture_from_file(const char* path, uint32_t* out_w, uint32_t* out_h);

namespace cv4engine {

/* CIV4DetailManager.xml and the EXE (cities.md section 1). */
static constexpr float kCityTwist     = -45.0f;
static constexpr float kCellSize      = 0.72f * 2.0f / 16.0f;     /* plots per layout unit */
static constexpr float kBuildingScale = 0.33f / kUnitsPerPlot;
/* Paving is authored about 33.6 model units per layout unit. That it fills its
 * cell exactly is an assumption; retail's scale for it is not known. */
static constexpr float kLotScale      = kCellSize / 33.6f;
static constexpr float kWaterBelow    = -0.06f;                   /* TerrainHeight of a shore */

/* Walls: art at full size; the outline runs through the middle of the border
 * cells (a sixth of a unit in) and is then pushed out by WALL_OFFSET_AMOUNT. */
static constexpr float kWallScale     = 1.0f / kUnitsPerPlot;
static constexpr float kWallOffset    = 8.0f / kUnitsPerPlot / kCellSize - 1.0f / 6.0f;
/* Length a one-unit piece should cover. The EXE measures the diagonal of a cell. */
static constexpr float kWallUnit      = kCellSize * 1.41421356f;
/* Shore search: CITY_LAYOUT_COAST_FINDER_*. */
static constexpr float kShoreRadius   = 1.5f * 8.0f * 1.41421356f * kCellSize;
static constexpr float kShoreApart    = 60.0f / kUnitsPerPlot;
static constexpr float kWaterApart    = 80.0f / kUnitsPerPlot;
/* Our sea is painted on its bed, so quays sit between that and the land. */
static constexpr float kQuayHeight    = -0.08f;

static std::string lower(std::string s)
{
    for (char& c : s) { if (c >= 'A' && c <= 'Z') c += 32; if (c == '\\') c = '/'; }
    return s;
}

static std::vector<std::string> split(const std::string& s, char sep)
{
    std::vector<std::string> out(1);
    for (char c : s) if (c == sep) out.emplace_back(); else out.back() += c;
    return out;
}

/* What the snapshot says besides the cities; read by the drawing thread. */
static std::mutex gBarMu;
static std::map<std::string, std::string> gBarArt;       /* INTERFACE_CITY_BAR_... -> game path */
static std::atomic<unsigned> gBarArtSeq{0};
static std::atomic<uint64_t> gBarbarians{0};             /* one bit per player */

bool cityBarbarian(int player) { return player >= 0 && player < 64 && (gBarbarians.load() >> player & 1) != 0; }

std::vector<CityInfo> parseCities(const char* text, size_t len)
{
    std::vector<CityInfo> out;
    std::map<std::string, std::string> types, art;
    uint64_t barbarians = 0;
    bool told = false;
    std::vector<std::pair<int, int>> walls;
    for (const std::string& line : split(std::string(text, len), '\n')) {
        const std::vector<std::string> f = split(line, '\t');
        if (f[0] == "B" && f.size() >= 3) { types[f[1]] = f[2]; continue; }
        if (f[0] == "W" && f.size() >= 3) { walls.push_back({atoi(f[1].c_str()), atoi(f[2].c_str())}); continue; }
        if (f[0] == "A" && f.size() >= 3) { art[f[1]] = f[2]; told = true; continue; }
        if (f[0] == "K" && f.size() >= 2) {
            told = true;
            for (const std::string& p : split(f[1], ',')) if (!p.empty() && atoi(p.c_str()) >= 0 && atoi(p.c_str()) < 64) barbarians |= 1ull << atoi(p.c_str());
            continue;
        }
        if (f[0] != "C" || f.size() < 16) continue;
        CityInfo c;
        c.x = atoi(f[1].c_str());     c.y = atoi(f[2].c_str());
        c.owner = atoi(f[3].c_str()); c.id = atoi(f[4].c_str());
        c.pop = atoi(f[5].c_str());
        const int fl = atoi(f[6].c_str());
        c.own = fl & 1; c.capital = fl & 2; c.atWar = fl & 4; c.greatWall = fl & 8;
        c.star = fl & 16; c.selected = fl & 32;
        if (f.size() > 16) c.icons = f[16]; else c.star = c.capital;      /* an old scene file */
        c.growth = atoi(f[7].c_str());
        c.era = f[8]; c.style = f[9];
        int a[3];
        if (sscanf(f[10].c_str(), "%d,%d,%d", a, a+1, a+2) == 3) for (int k = 0; k < 3; ++k) c.food[k] = a[k] / 1000.0f;
        if (sscanf(f[11].c_str(), "%d,%d,%d", a, a+1, a+2) == 3) for (int k = 0; k < 3; ++k) c.prod[k] = a[k] / 1000.0f;
        c.name = f[12]; c.production = f[13]; c.button = f[14];
        for (const std::string& b : split(f[15], ',')) {
            auto it = types.find(b);
            if (it != types.end()) c.buildings.push_back(it->second);
        }
        out.push_back(std::move(c));
    }
    for (const auto& w : walls) for (CityInfo& c : out) if (c.x == w.first && c.y == w.second) c.greatWall = true;
    if (told) {
        gBarbarians = barbarians;
        std::lock_guard<std::mutex> lk(gBarMu);
        if (art != gBarArt) { gBarArt = art; ++gBarArtSeq; }
    }
    return out;
}

bool CityRenderer::init(ArtDb& art)
{
    mArt = &art;
    mFont = interfaceFont();
    for (const std::string& root : defaultAssetRoots()) {
        const std::string p = root + "/Assets/XML/Buildings/CIV4CityLSystem.xml";
        FILE* f = fopen(p.c_str(), "rb");
        if (!f) continue;
        fclose(f);
        return mLayout.load(p);
    }
    fprintf(stderr, "[city] CIV4CityLSystem.xml not found: no houses\n");
    return false;
}

const CityRenderer::Model* CityRenderer::model(const std::string& file, const std::string& node)
{
    using namespace Niflib;
    const std::string base = lower(file) + "::", key = base + lower(node);
    if (!mFiles.count(base)) {
        mFiles[base] = true;
        const std::string path = mArt->resolve(base.compare(0, 4, "art/") == 0 ? file : "Art/Structures/Cities/" + file);
        if (path.empty()) { fprintf(stderr, "[city] missing model %s\n", file.c_str()); return nullptr; }
        try {
            std::vector<NiObjectRef> blocks = ReadNifList(path);
            const NifRelease release(blocks);
            NiAVObjectRef root;
            for (const NiObjectRef& o : blocks) {
                NiAVObjectRef av = DynamicCast<NiAVObject>(o);
                if (av && !av->GetParent()) { root = av; break; }
            }
            /* Models sit side by side on a sheet: measure each part from its own node. */
            std::function<void(NiAVObjectRef, const Vector3&, Model&)> gather =
                [&](NiAVObjectRef o, const Vector3& at, Model& out) {
                if (NiNodeRef n = DynamicCast<NiNode>(o)) {
                    /* The part asked for may itself be marked hidden; what is
                     * hidden inside it stays so. */
                    for (NiAVObjectRef k : n->GetChildren()) if (k && !(k->GetFlags() & 1)) gather(k, at, out);
                    return;
                }
                NiTriBasedGeomRef g = DynamicCast<NiTriBasedGeom>(o);
                if (!g || (g->GetFlags() & 1) || !g->GetData()) return;
                NiTriBasedGeomDataRef d = DynamicCast<NiTriBasedGeomData>(g->GetData());
                NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(
                    g->GetPropertyByType(NiTexturingProperty::TYPE));
                if (!d || d->GetUVSetCount() < 1 || !tp || !tp->HasTexture(BASE_MAP)
                    || !tp->GetTexture(BASE_MAP).source) return;
                PMesh m;
                std::string t = tp->GetTexture(BASE_MAP).source->GetTextureFileName();
                std::replace(t.begin(), t.end(), '\\', '/');
                if (t.find('/') != std::string::npos) m.texture = mArt->resolve(t);
                if (m.texture.empty()) m.texture = mArt->findTexture(t.substr(t.find_last_of('/') + 1), path);
                if (m.texture.empty()) {
                    fprintf(stderr, "[city] %s: missing texture %s\n", file.c_str(), t.c_str());
                    return;
                }
                if (NiAlphaPropertyRef a = DynamicCast<NiAlphaProperty>(g->GetPropertyByType(NiAlphaProperty::TYPE))) {
                    m.blend = a->GetFlags() & 1;
                    if (a->GetFlags() & 0x200) m.alphaRef = a->GetTestThreshold() / 255.0f;
                }
                float alpha = 1;
                if (NiMaterialPropertyRef mp = DynamicCast<NiMaterialProperty>(g->GetPropertyByType(NiMaterialProperty::TYPE)))
                    alpha = mp->GetTransparency();
                const Matrix44 w = g->GetWorldTransform();
                const Vector3 origin = w * Vector3(0, 0, 0);
                const std::vector<Vector3>  p  = d->GetVertices(), nn = d->GetNormals();
                const std::vector<TexCoord> uv = d->GetUVSet(0);
                const std::vector<Color4>   cl = d->GetColors();
                for (size_t i = 0; i < p.size(); ++i) {
                    const Vector3 q = w * p[i] - at;
                    const Vector3 n = i < nn.size() ? w * nn[i] - origin : Vector3(0, 0, 1);
                    const float v[8] = { q.x, q.y, q.z, n.x, n.y, n.z, uv[i].u, uv[i].v };
                    m.v.insert(m.v.end(), v, v + 8);
                    const Color4 c = i < cl.size() ? cl[i] : Color4(1, 1, 1, 1);
                    auto b = [](float f) { return (uint32_t)(255.0f * std::max(0.0f, std::min(1.0f, f)) + 0.5f); };
                    m.colour.push_back(b(c.a * alpha) << 24 | b(c.b) << 16 | b(c.g) << 8 | b(c.r));
                }
                float lo = 1e9f, hi = -1e9f;
                for (size_t i = 2; i < m.v.size(); i += 8) { lo = std::min(lo, m.v[i]); hi = std::max(hi, m.v[i]); }
                m.height = hi - lo;
                for (const Triangle& t3 : d->GetTriangles())
                    for (int k = 0; k < 3; ++k) m.idx.push_back((uint32_t)t3[k]);
                out.push_back(std::move(m));
            };
            std::function<void(NiAVObjectRef)> walk = [&](NiAVObjectRef o) {
                const std::string name = lower(o->GetName());
                const std::string k = base + name;
                if (!name.empty() && !mModels.count(k)) {
                    Model m;
                    gather(o, o->GetWorldTransform().GetTranslation(), m);
                    if (!m.empty()) mModels[k] = std::move(m);
                }
                if (NiNodeRef n = DynamicCast<NiNode>(o))
                    for (NiAVObjectRef c : n->GetChildren()) if (c) walk(c);
            };
            if (root) {
                walk(root);
                gather(root, Vector3(0, 0, 0), mModels[base]);
            }
        } catch (const std::exception& e) {
            fprintf(stderr, "[city] %s: %s\n", path.c_str(), e.what());
        }
    }
    auto it = mModels.find(key);
    if (it != mModels.end()) return &it->second;
    static std::set<std::string> told;
    if (told.insert(key).second) fprintf(stderr, "[city] no part %s\n", key.c_str());
    return nullptr;
}

bgfx::TextureHandle CityRenderer::texture(const std::string& path)
{
    auto it = mTextures.find(path);
    if (it != mTextures.end()) return it->second;
    uint32_t w = 0, h = 0;
    bgfx::TextureHandle t = path.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE)
                                         : load_texture_from_file(path.c_str(), &w, &h);
    mTextures[path] = t;
    return t;
}

bool CityRenderer::add(Bake& b, const std::string& file, const std::string& node, float ox, float oz,
                       float rot, float s, Bake::How how, const TerrainHeight& ground, float length, float tall)
{
    const Model* mod = model(file, node);
    if (!mod) return false;
    const float gy = ground.at(ox, oz), sz = tall > 0 ? tall : s;
    const float cr = cosf(rot * kPi / 180.0f), sr = sinf(rot * kPi / 180.0f);
    float lo = 1e9f, hi = -1e9f;
    if (length > 0)
        for (const PMesh& pm : *mod)
            for (size_t i = 0; i < pm.v.size(); i += 8) { lo = std::min(lo, pm.v[i]); hi = std::max(hi, pm.v[i]); }
    const float sx = hi > lo ? length / (hi - lo) : s, mid = hi > lo ? 0.5f * (lo + hi) : 0.0f;
    for (const PMesh& pm : *mod) {
        /* Houses, vines and stalks are marked as blended too (nearly every city
         * model is), but only shadows lie flat. A house taken for a shadow is
         * drawn without depth, and its real shadow then lands on top of it. */
        const bool shadow = pm.blend && (how == Bake::Upright || how == Bake::Bend) && pm.height < 6.0f;
        const int kind = how == Bake::Paving || how == Bake::Flat ? 0 : shadow ? 1 : 2;
        Bake::Group& grp = b.groups[{ kind, pm.texture }];
        grp.ref = std::max(grp.ref, kind == 2 && pm.blend ? std::max(0.4f, pm.alphaRef) : pm.alphaRef);
        const uint32_t at = (uint32_t)grp.v.size();
        for (size_t i = 0; i < pm.colour.size(); ++i) {
            const float* q = &pm.v[i * 8];
            Bake::V v;
            const float lx = (q[0] - mid) * sx, ly = q[1] * s;
            v.x = ox + lx * cr - ly * sr;
            v.z = oz + lx * sr + ly * cr;
            /* Ice is modelled round height 0, its skirt reaching under the sea. */
            v.y = (how == Bake::Afloat ? 0.0f
                   : how == Bake::Upright && !shadow ? gy : ground.at(v.x, v.z)) + q[2] * sz;
            v.nx = q[3] * cr - q[4] * sr; v.nz = q[3] * sr + q[4] * cr; v.ny = q[5];
            v.abgr = pm.colour[i]; v.u = q[6]; v.v = q[7];
            grp.v.push_back(v);
        }
        for (uint32_t i : pm.idx) grp.i.push_back(at + i);
        b.vertices += pm.colour.size();
    }
    return true;
}

/* A post at every corner; each side is cut into pieces of 4, 2 and 1 units,
 * longest first, stretched together to fit. */
void CityRenderer::addWalls(Bake& b, const CityLayout::Special& s, const std::string& era,
                            const std::vector<CityLayout::Corner>& p, const TerrainHeight& ground)
{
    const std::string suffix = era == "ERA_ANCIENT" || era == "ERA_CLASSICAL" ? "eu_an" : "eu_med";
    std::string post = s.postFile, wall = s.wallFile;
    if (post.empty()) post = "Art/Structures/Buildings/Walls/post01_" + suffix + ".nif";
    if (wall.empty()) wall = "Art/Structures/Buildings/Walls/wall%1_" + suffix + ".nif";
    const size_t at = wall.find("%1");
    for (size_t i = 0; i < p.size(); ++i) {
        const CityLayout::Corner& a = p[i], &c = p[(i + 1) % p.size()];
        const float dx = c.x - a.x, dz = c.y - a.y, len = sqrtf(dx * dx + dz * dz);
        const float rot = atan2f(dz, dx) * 180.0f / kPi;
        add(b, post, "", a.x, a.y, rot, kWallScale, Bake::Upright, ground);
        const int units = std::max(1, (int)lroundf(len / kWallUnit));
        for (int done = 0, n; done < units; done += n) {
            n = units - done >= 4 ? 4 : units - done >= 2 ? 2 : 1;
            const float t = (done + 0.5f * n) / units;
            std::string file = wall;
            if (at != std::string::npos) file.replace(at, 2, "0" + std::to_string(n));
            add(b, file, "", a.x + dx * t, a.y + dz * t, rot, kWallScale, Bake::Bend, ground, len * n / units);
        }
    }
}

/* Points on the shore and out on the water, nearest to the city first, as the
 * EXE finds them (0x43cad0). */
static void findShore(float wx, float wz, const std::function<bool(float, float)>& wet,
                      std::vector<CityLayout::Corner>& shore, std::vector<CityLayout::Corner>& water)
{
    const float step = kShoreRadius / 20, reach = kShoreRadius / 40;
    std::vector<CityLayout::Corner> s, w;
    for (int j = -20; j <= 20; ++j)
        for (int i = -20; i <= 20; ++i) {
            const float x = wx + i * step, z = wz + j * step;
            const int n = wet(x - reach, z) + wet(x + reach, z) + wet(x, z - reach) + wet(x, z + reach);
            if (n == 4) w.push_back({ x, z }); else if (n >= 2) s.push_back({ x, z });
        }
    auto far2 = [](const CityLayout::Corner& a, float x, float z) {
        return (a.x - x) * (a.x - x) + (a.y - z) * (a.y - z); };
    auto thin = [&](std::vector<CityLayout::Corner>& from, std::vector<CityLayout::Corner>& to, float apart) {
        std::stable_sort(from.begin(), from.end(), [&](const auto& a, const auto& b) {
            return far2(a, wx, wz) < far2(b, wx, wz); });
        for (const auto& p : from) {
            bool ok = true;
            for (const auto* v : { &shore, &water }) for (const auto& q : *v) ok &= far2(q, p.x, p.y) >= apart * apart;
            if (ok) to.push_back(p);
        }
    };
    thin(s, shore, kShoreApart);
    thin(w, water, kWaterApart);
}

/* The line of an aqueduct from its water to the city, as the EXE's
 * AqueductBuilder draws it (0x418f20), with the AQUEDUCT_* numbers of
 * CIV4DetailManager.xml. World units (plots). */
static std::vector<CityLayout::Corner> aqueductLine(float wx, float wz, unsigned seed,
    const CityRenderer::SourceWeight& source, const std::function<bool(float, float)>& wet, const TerrainHeight& ground)
{
    typedef CityLayout::Corner P;
    const float U = 1.0f / kUnitsPerPlot;
    auto rnd = [&](float lo, float hi) {
        seed = seed * 0x343fdu + 0x269ec3u;
        return lo + (hi - lo) * (float)(seed / 4294967296.0); };
    auto turned = [](P d, float a) { return P{ d.x * cosf(a) - d.y * sinf(a), d.x * sinf(a) + d.y * cosf(a) }; };

    int sx = 0, sy = 0; float best = 1e9f;
    for (int dy = -2; source && dy <= 2; ++dy)
        for (int dx = -2; dx <= 2; ++dx) {
            const float w = dx || dy ? source(dx, dy) : 0.0f;
            if (w < 0.0078125f) continue;
            const float score = (sqrtf((float)(dx * dx + dy * dy)) + rnd(0, 0.1f)) / w;
            if (score < best) { best = score; sx = dx; sy = dy; }
        }
    P from{ wx, wz };
    if (best < 1e9f) {                                       /* out of the lake, towards the city */
        const float l = sqrtf((float)(sx * sx + sy * sy));
        const P d = turned({ -sx / l, -sy / l }, rnd(-0.15f, 0.15f));
        for (float t = 0; t < 180.0f; t += 5.0f) {
            from = { wx + sx + d.x * t * U, wz + sy + d.y * t * U };
            if (!wet(from.x, from.y)) break;
        }
    } else
        for (int k = 0; k < 100; ++k) {
            const P d = turned({ rnd(180, 256) * U, 0 }, rnd(0, 2 * kPi));
            from = { wx + d.x, wz + d.y };
            if (!wet(from.x, from.y)) break;
        }
    const float far = std::max(1e-4f, hypotf(from.x - wx, from.y - wz)), in = rnd(50, 80) * U;
    const P s = turned({ (from.x - wx) / far * in, (from.y - wz) / far * in }, rnd(-0.15f, 0.15f));
    const P to{ wx + s.x, wz + s.y };

    std::vector<P> line{ from };
    std::function<void(P, P, int)> split = [&](P a, P b, int depth) {
        const float len = hypotf(b.x - a.x, b.y - a.y), u = len / U;
        if (u <= 20.0f || depth > 8) { line.push_back(b); return; }
        auto ramp = [&](float x0, float x1, float top) { return top * std::max(0.0f, std::min(1.0f, (u - x0) / (x1 - x0))); };
        const float along = ramp(32, 128, 0.1f), aside = ramp(32, 90, 0.4f);
        P m{};
        for (int k = 0; k < 100; ++k) {
            const float t = 0.5f + rnd(-along, along), n = rnd(-aside, aside);
            m = { a.x + (b.x - a.x) * t - (b.y - a.y) * n, a.y + (b.y - a.y) * t + (b.x - a.x) * n };
            if (!wet(m.x, m.y)) break;
        }
        split(a, m, depth + 1); split(m, b, depth + 1);
    };
    split(from, to, 0);
    /* Not over high peaks, and no stubs. */
    std::vector<P> out;
    for (size_t i = 0; i < line.size(); ++i) {
        const bool last = i + 1 == line.size();
        if (!last && ground.at(line[i].x, line[i].y) > 100.0f * U) continue;
        if (!out.empty() && hypotf(out.back().x - line[i].x, out.back().y - line[i].y) < 10.0f * U) {
            if (!last) continue;
            out.pop_back();
        }
        out.push_back(line[i]);
    }
    return out;
}

/* One arch per stretch of the line; the last one spills into a well. */
void CityRenderer::addAqueduct(Bake& b, const std::vector<CityLayout::Corner>& p, const TerrainHeight& ground)
{
    static const char* file = "Art/Structures/Buildings/Aqueduct/Aqueduct.nif";
    const float s = 0.4f / kUnitsPerPlot, tall = 0.5f / kUnitsPerPlot;      /* AQUEDUCT_MAIN_SCALE, _HEIGHT_SCALE */
    for (size_t i = 0; i + 1 < p.size(); ++i) {
        const float dx = p[i+1].x - p[i].x, dz = p[i+1].y - p[i].y, len = hypotf(dx, dz);
        const float rot = atan2f(dz, dx) * 180.0f / kPi;
        const bool last = i + 2 == p.size();
        add(b, file, last ? "1x1_end" : "1x1_std", (p[i].x + p[i+1].x) / 2, (p[i].y + p[i+1].y) / 2, rot, s,
            Bake::Bend, ground, len + 0.5f / kUnitsPerPlot, tall);
        if (last) {
            const float on = 4.0f / kUnitsPerPlot / std::max(len, 1e-4f);
            add(b, file, "1x1_well", p[i+1].x + dx * on, p[i+1].y + dz * on, rot, s, Bake::Upright, ground, 0, tall);
        }
    }
}

void CityRenderer::upload(Bake& b, CityMesh& m)
{
    std::vector<Bake::V> vs; std::vector<uint32_t> is;
    if (bgfx::isValid(m.vb)) bgfx::destroy(m.vb);
    if (bgfx::isValid(m.ib)) bgfx::destroy(m.ib);
    m.vb = BGFX_INVALID_HANDLE; m.ib = BGFX_INVALID_HANDLE;
    m.ranges.clear();
    for (auto& kv : b.groups) {
        const uint32_t at = (uint32_t)vs.size(), first = (uint32_t)is.size();
        vs.insert(vs.end(), kv.second.v.begin(), kv.second.v.end());
        for (uint32_t i : kv.second.i) is.push_back(at + i);
        m.ranges.push_back({ kv.first.second, kv.first.first, kv.second.ref, first, (uint32_t)kv.second.i.size() });
    }
    if (is.empty()) return;
    m.vb = bgfx::createVertexBuffer(bgfx::copy(vs.data(), (uint32_t)(vs.size() * sizeof(Bake::V))), NifModel::vertexLayout());
    m.ib = bgfx::createIndexBuffer(bgfx::copy(is.data(), (uint32_t)(is.size() * 4)), BGFX_BUFFER_INDEX32);
}

void CityRenderer::destroy(CityMesh& m)
{
    if (bgfx::isValid(m.vb)) bgfx::destroy(m.vb);
    if (bgfx::isValid(m.ib)) bgfx::destroy(m.ib);
    m = CityMesh();
}

const CityRenderer::CityMesh* CityRenderer::mesh(const CityInfo& c, float wx, float wz, const TerrainHeight& ground,
                                                 const SourceWeight& source)
{
    if (!mLayout.loaded()) return nullptr;
    std::string key = std::to_string(c.pop) + '|' + c.era + '|' + c.style;
    for (const std::string& b : c.buildings) key += '|' + b;
    float g[9];
    for (int i = 0; i < 9; ++i) g[i] = ground.at(wx + 0.6f * (i % 3 - 1), wz + 0.6f * (i / 3 - 1));

    CityMesh& m = mMeshes[(uint64_t)(uint32_t)c.y << 32 | (uint32_t)c.x];
    if (m.key == key && !memcmp(m.ground, g, sizeof g)) return &m;
    destroy(m);
    m.key = key;
    memcpy(m.ground, g, sizeof g);

    /* CvCity::getVisibleBuildings: how many houses, how many real buildings. */
    std::vector<const ArtDb::BuildingArt*> real;
    for (const std::string& b : c.buildings)
        if (const ArtDb::BuildingArt* a = mArt->building(b)) real.push_back(a);
    std::stable_sort(real.begin(), real.end(), [](const ArtDb::BuildingArt* a, const ArtDb::BuildingArt* b) {
        return a->priority != b->priority ? a->priority > b->priority : a->order > b->order; });
    const int total = 10 + 2 * (int)powf((float)c.pop, 1.05f);
    const int unique = std::min((int)real.size(), (int)(0.7f * total));
    real.resize((size_t)unique);
    /* Big and important ones take their pick of the ground first. */
    auto area = [](const ArtDb::BuildingArt* a) {
        float w = 1, h = 1; sscanf(a->lsystem.c_str(), "LSYSTEM_%fx%f", &w, &h); return w * h; };
    std::stable_sort(real.begin(), real.end(), [&](const ArtDb::BuildingArt* a, const ArtDb::BuildingArt* b) {
        return area(a) * a->priority > area(b) * b->priority; });

    const float ca = cosf(kCityTwist * kPi / 180.0f), sa = sinf(kCityTwist * kPi / 180.0f);
    auto toWorld = [&](float x, float y, float& ox, float& oz) {
        ox = wx + (x * ca - y * sa) * kCellSize;
        oz = wz + (x * sa + y * ca) * kCellSize;
    };
    CityLayout::Request rq;
    rq.era = c.era; rq.style = c.style;
    rq.houses = total - unique;
    rq.seed = 7297u * (unsigned)c.x + 2909u * (unsigned)c.y;
    for (const ArtDb::BuildingArt* a : real) rq.buildings.push_back(a->lsystem);

    /* Harbours and lighthouses take their place first; walls go round the rest. */
    std::vector<CityLayout::Corner> shore, water;
    std::vector<Placed> keepOff;                              /* scale = radius */
    const CityLayout::Special* walls = nullptr;
    auto wet = [&](float x, float z) { return ground.at(x, z) < kWaterBelow; };
    bool searched = false;
    int nSpecial = 0;
    std::vector<CityLayout::Corner> aqueduct;
    for (const ArtDb::BuildingArt* a : real) {
        const CityLayout::Special* s = mLayout.special(a->lsystem, c.era);
        if (!s) continue;
        if (s->builder == "WallBuilder") {
            if (!walls || a->lsystem != "LSYSTEM_PALISADE") walls = s;      /* stone hides wood */
            continue;
        }
        if (s->builder == "AqueductBuilder") {
            if (aqueduct.empty()) aqueduct = aqueductLine(wx, wz, rq.seed, source, wet, ground);
            continue;
        }
        const bool coast = s->layout == "Coast";
        if (!s->builder.empty() || (!coast && s->layout != "Water")) continue;
        if (!searched) { findShore(wx, wz, wet, shore, water); searched = true; }
        std::vector<CityLayout::Corner>& from = coast ? shore : water;
        if (from.empty()) continue;
        const CityLayout::Corner p = from.front();
        from.erase(from.begin());
        float rot = 0, best = -1;
        for (int k = 0; coast && k < 20; ++k) {               /* the direction that fits the shore best */
            const float t = k * 0.1f * kPi, co = cosf(t), si = sinf(t);
            float sum = 0;
            for (const auto& q : s->probes) {
                const float x = q.x / kUnitsPerPlot, y = q.y / kUnitsPerPlot;
                if (wet(p.x + x * co - y * si, p.y + x * si + y * co) == q.wet) sum += q.weight;
            }
            if (sum > best) { best = sum; rot = t * 180.0f / kPi + 90.0f; }   /* piers point along -y */
        }
        const Placed at = { a, p.x, coast ? kQuayHeight : ground.at(p.x, p.y), p.y, rot,
                            s->scale * kBuildingScale * kUnitsPerPlot };
        m.buildings.push_back(at);
        keepOff.push_back(at);
        keepOff.back().scale = 0.05f + 0.06f * s->scale;
        ++nSpecial;
    }
    rq.blocked = [&](float x, float y) {
        float ox, oz; toWorld(x, y, ox, oz);
        for (const Placed& k : keepOff)
            if ((k.x - ox) * (k.x - ox) + (k.z - oz) * (k.z - oz) < k.scale * k.scale) return true;
        for (size_t i = 0; i + 1 < aqueduct.size(); ++i) {      /* houses leave room for it */
            const float ax = aqueduct[i].x, az = aqueduct[i].y, dx = aqueduct[i+1].x - ax, dz = aqueduct[i+1].y - az;
            const float t = std::max(0.0f, std::min(1.0f, ((ox - ax) * dx + (oz - az) * dz) / std::max(1e-9f, dx * dx + dz * dz)));
            if (hypotf(ax + dx * t - ox, az + dz * t - oz) < 9.0f / kUnitsPerPlot) return true;
        }
        return wet(ox, oz);
    };

    Bake bake;
    int nHouse = 0, nLot = 0;
    const std::vector<CityLayout::Piece> pieces = mLayout.build(rq);
    for (const CityLayout::Piece& p : pieces) {
        float ox, oz; toWorld(p.x, p.y, ox, oz);
        const float rot = p.rot + kCityTwist;
        if (p.kind == CityLayout::Piece::Building) {
            m.buildings.push_back({ real[(size_t)p.building], ox, ground.at(ox, oz), oz, rot,
                                    p.scale * kBuildingScale * kUnitsPerPlot });
            continue;
        }
        const bool lot = p.kind == CityLayout::Piece::Lot;
        if (add(bake, p.file, p.node, ox, oz, rot, p.scale * (lot ? kLotScale : kBuildingScale),
                lot ? Bake::Paving : Bake::Upright, ground)) ++(lot ? nLot : nHouse);
    }
    if (!aqueduct.empty()) {
        addAqueduct(bake, aqueduct, ground);
        fprintf(stderr, "[city] %s: aqueduct of %zu arches from (%.2f, %.2f)\n", c.name.c_str(),
                aqueduct.size() - 1, aqueduct[0].x - wx, aqueduct[0].y - wz);
    }
    size_t corners = 0;
    if (walls) {
        std::vector<CityLayout::Corner> line = CityLayout::outline(pieces, kWallOffset);
        for (CityLayout::Corner& p : line) toWorld(p.x, p.y, p.x, p.y);
        addWalls(bake, *walls, c.era, line, ground);
        corners = line.size();
    }
    /* CITY_TREECUT_*: half a plot round the centre, and each house further out
     * than 100 units clears its own ground. AQUEDUCT_CUT_*: 5 units, every 10. */
    m.cuts.push_back({ wx, wz, 0.5f });
    for (const CityLayout::Piece& p : pieces) {
        float ox, oz; toWorld(p.x, p.y, ox, oz);
        if (p.w > 0 && hypotf(ox - wx, oz - wz) > 100.0f / kUnitsPerPlot)
            m.cuts.push_back({ ox, oz, 0.5f * hypotf(p.w, p.h) * kCellSize });
    }
    for (size_t i = 0; i + 1 < aqueduct.size(); ++i) {
        const float dx = aqueduct[i+1].x - aqueduct[i].x, dz = aqueduct[i+1].y - aqueduct[i].y;
        const int n = std::max(1, (int)ceilf(hypotf(dx, dz) * kUnitsPerPlot / 10.0f));
        for (int k = 0; k <= n; ++k) m.cuts.push_back({ aqueduct[i].x + dx * k / n, aqueduct[i].y + dz * k / n, 5.0f / kUnitsPerPlot });
    }
    upload(bake, m);
    if (walls || nSpecial) fprintf(stderr, "[city] %s: wall corners %zu, on the water %d\n", c.name.c_str(), corners, nSpecial);
    fprintf(stderr, "[city] %s (%d,%d) size %d %s %s: %d houses, %d lots, %zu of %d buildings seated, %zu vertices\n",
            c.name.c_str(), c.x, c.y, c.pop, c.era.c_str(), c.style.c_str(), nHouse, nLot,
            m.buildings.size(), unique, bake.vertices);
    return &m;
}

void CityRenderer::draw(const CityMesh& m, bgfx::ProgramHandle prog, bgfx::UniformHandle sampler, uint32_t depth)
{
    if (!bgfx::isValid(m.vb)) return;
    static const float pull[3] = { 0.03f, 0.04f, 0.0f };
    for (const Range& r : m.ranges) {
        const bgfx::TextureHandle t = texture(r.texture);
        if (!bgfx::isValid(t)) continue;
        bgfx::setVertexBuffer(0, m.vb);
        bgfx::setIndexBuffer(m.ib, r.first, r.count);
        bgfx::setTexture(0, sampler, t);
        uint64_t st = BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA;
        st |= r.kind == 2 ? (BGFX_STATE_WRITE_A | BGFX_STATE_WRITE_Z)
                          : BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA);
        bgfx::setState(st);
        NifModel::Ground g;
        g.pull = pull[r.kind];
        g.alphaRef = r.kind == 2 ? r.alphaRef : 0.0f;
        if (r.kind == 1) g.light = NifModel::LightNone;
        NifModel::bindGround(g);
        bgfx::submit(0, prog, depth);
    }
}

void CityRenderer::release()
{
    for (auto& kv : mMeshes) destroy(kv.second);
    for (auto& kv : mTextures) if (bgfx::isValid(kv.second)) bgfx::destroy(kv.second);
    mMeshes.clear(); mTextures.clear(); mModels.clear(); mFiles.clear();
}

/* Measures of Art/Interface/CityBar/Strategy_Billboard.nif; its picture is a
 * solid frame around a 40 % middle. The strip is as wide as the text needs. */
void CityRenderer::drawSign(const std::string& s, const float* frame, float sx, float sy, float k)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float px = 12.5f * k;
    if (px < 6.0f) return;                           /* nobody could read it */
    const float half = std::max(20.0f * k, 0.5f * liveHudTextWidth(s, px) + 5.0f * k);
    const float y0 = sy - 29.54f * k, y1 = sy - 14.04f * k;
    auto ink = [&](float shade, float a) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(frame[0] * shade, frame[1] * shade, frame[2] * shade, a)); };
    dl->AddRectFilled(ImVec2(sx - half, y0), ImVec2(sx + half, y1), ink(0.3f, 0.55f));
    dl->AddRect(ImVec2(sx - half, y0), ImVec2(sx + half, y1), ink(1, 1), 0, 0, std::max(1.0f, k));
    dl->AddTriangleFilled(ImVec2(sx - 6.59f * k, y1), ImVec2(sx + 6.59f * k, y1), ImVec2(sx, sy), ink(1, 1));
    liveHudDrawText(s, sx, 0.5f * (y0 + y1), px);
}

/* Rectangles and text anchors are those of Art/Interface/CityBar/citybar.nif. */
void CityRenderer::drawBar(const CityInfo& c, const Colours& col, float sx, float sy, float k)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    auto pt = [&](float x, float y) { return ImVec2(sx + x * k, sy - y * k); };
    auto rgb = [](const float* f, float a) {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(f[0], f[1], f[2], a)); };
    auto image = [&](const char* file, float x0, float y0, float x1, float y1, ImU32 tint, float round = 0,
                     ImVec2 u0 = ImVec2(0, 0), ImVec2 u1 = ImVec2(1, 1)) {
        /* Finding a file searches the disk; do it once per picture. */
        auto known = mPictures.find(file);
        if (known == mPictures.end()) known = mPictures.emplace(file, mArt->resolve(file)).first;
        const bgfx::TextureHandle t = texture(known->second);
        if (!bgfx::isValid(t)) return;
        ImGui::TextureBgfx tx{};
        tx.handle = t; tx.flags = IMGUI_FLAGS_ALPHA_BLEND;
        const ImTextureID id = bx::bitCast<ImTextureID>(tx);
        if (round > 0) dl->AddImageRounded(id, pt(x0, y1), pt(x1, y0), u0, u1, tint, round * k);
        else           dl->AddImage(id, pt(x0, y1), pt(x1, y0), u0, u1, tint);
    };
    ImFont* font = mFont ? mFont : ImGui::GetFont();
    /* (x, y) is the middle of the text; shrinks to fit the width. Letters fill
     * the upper 0.84 of a line. */
    auto text = [&](const std::string& s, float x, float y, float size, float width, ImU32 ink, bool outline) {
        if (s.empty()) return;
        float px = size * k;
        ImVec2 sz = font->CalcTextSizeA(px, 1e9f, 0, s.c_str());
        if (sz.x > width * k) { px *= width * k / sz.x; sz = font->CalcTextSizeA(px, 1e9f, 0, s.c_str()); }
        ImVec2 p = pt(x, y);
        p.x = floorf(p.x - sz.x * 0.5f); p.y = floorf(p.y - 0.42f * px + 0.5f);
        if (outline) for (int d = 0; d < 4; ++d)
            dl->AddText(font, px, ImVec2(p.x + (d == 0) - (d == 1), p.y + (d == 2) - (d == 3)), IM_COL32(0, 0, 0, 200), s.c_str());
        dl->AddText(font, px, p, ink, s.c_str());
    };

    /* The pictures are those the mod's CIV4ArtDefines_Interface.xml names. */
    static std::map<std::string, std::string> art;
    static unsigned artSeq = ~0u;
    if (artSeq != gBarArtSeq.load()) { std::lock_guard<std::mutex> lk(gBarMu); art = gBarArt; artSeq = gBarArtSeq.load(); }
    auto artOf = [&](const char* key, const char* usual) {
        const auto it = art.find(key);
        return it != art.end() && !it->second.empty() ? it->second.c_str() : usual; };

    /* The glow marks the cities picked on the map (CvDLLInterfaceIFaceBase::isCitySelected);
     * otherwise the bar is plain. Its colour, the owner's, is a guess. */
    if (c.selected)
        image(c.star ? artOf("INTERFACE_CITY_BAR_CAPITAL_GLOW", "Art/Interface/CityBar/CityBar_Glow.dds")
                     : artOf("INTERFACE_CITY_BAR_REGULAR_GLOW", "Art/Interface/CityBar/CityBar_Glow_no_star.dds"),
              -110.5f, -54.6f, 140.0f, 24.7f, rgb(col.primary, 1));
    const float back[3] = { c.atWar ? 0.5f : 0.0f, 0, 0 };
    dl->AddRectFilled(pt(-70.6f, 0), pt(109.9f, -32), rgb(back, 0.5f));
    if (c.own) {
        const float x0 = -55.0f, x1 = 109.9f;            /* right of the size circle */
        auto bar = [&](const float (&share)[3], float top, float bottom, const float* rgbStored, ImU32 third) {
            float at = 0;
            const ImU32 ink[3] = { rgb(rgbStored, 1), rgb(rgbStored, 0.5f), third };
            for (int i = 0; i < 3; ++i) {
                const float to = std::min(1.0f, at + std::max(0.0f, share[i]));
                if (to > at) dl->AddRectFilled(pt(x0 + (x1 - x0) * at, top), pt(x0 + (x1 - x0) * to, bottom), ink[i]);
                at = to;
            }
        };
        const float food[3] = { 0.99f, 0.58f, 0.16f }, prod[3] = { 0.44f, 0.56f, 0.74f };
        bar(c.food, 0, -15, food, IM_COL32(255, 0, 0, 166));
        bar(c.prod, -15, -32, prod, rgb(food, 0.5f));
    }
    image("Art/Interface/CityBar/CityBar_Base.dds", -70.9f, -32, 112.2f, 0, IM_COL32_WHITE);

    /* CvCity::getCityBillboardSizeIconColors */
    static const float grow[3] = { 0.73f, 1, 0.73f }, shrink[3] = { 1, 0.73f, 0.73f }, still[3] = { 0.83f, 0.83f, 0.83f };
    const float* dot = !c.own ? col.primary : c.growth > 0 ? grow : c.growth < 0 ? shrink : still;
    /* A star city (the capital) has its size in a star instead of the circle. */
    image(c.star ? artOf("INTERFACE_CITY_BAR_CAPITAL_TEXTURE", "Art/Interface/CityBar/CityBar_Star.tga")
                 : artOf("INTERFACE_CITY_BAR_REGULAR_TEXTURE", "Art/Interface/CityBar/CityBar_Circle.tga"),
          -102.6f, -48, -38.6f, 16, rgb(dot, 1));
    text(std::to_string(c.pop), -70.6f, -15.5f, 23, 21, c.own ? IM_COL32(0, 0, 0, 255) : rgb(col.secondary, 1), false);

    /* The strips inside the black frame are 12.8 and 13.5 units high. */
    const float room = 136.0f;
    text(c.name, 20.0f, -8.3f, 12.5f, room, IM_COL32_WHITE, true);
    text(c.production, 20.0f, -23.4f, 12.5f, room, IM_COL32_WHITE, true);
    /* IconTextMarkerTop of the model, (-0.1, 20): the row of icons and numbers over
     * the bar (defence, trade, religions, ...), as the DLL wrote it. The markers
     * are 8.7 above the middle of their line. */
    if (!c.icons.empty() && 12.5f * k >= 6.0f) {
        const ImVec2 at = pt(1.6f, 11.3f);
        liveHudDrawText(c.icons, at.x, at.y, 12.5f * k);
    }
    if (c.own) {
        dl->AddCircleFilled(pt(109.6f, -15.9f), 15.0f * k, IM_COL32(20, 20, 28, 255), 32);
        /* ",picture,sheet,column,row": the sheet's 64 pixel cell counts, the
         * picture is often only a stand-in. */
        std::string b = c.button;
        if (!b.empty() && b[0] == ',') b.erase(0, 1);
        const std::vector<std::string> part = split(b, ',');
        ImVec2 u0(0, 0), u1(1, 1);
        b = part.empty() ? std::string() : part[0];
        if (part.size() == 4) {
            auto size = mSheets.find(part[1]);
            if (size == mSheets.end()) {
                uint32_t head[5] = {};
                if (FILE* f = fopen(mArt->resolve(part[1]).c_str(), "rb")) { if (fread(head, 4, 5, f) != 5) head[3] = 0; fclose(f); }
                size = mSheets.emplace(part[1], std::make_pair((int)(head[4] / 64), (int)(head[3] / 64))).first;
            }
            const int cols = size->second.first, rows = size->second.second, x = atoi(part[2].c_str()), y = atoi(part[3].c_str());
            if (x > 0 && y > 0 && x <= cols && y <= rows) {
                b = part[1];
                u0 = ImVec2((x - 1.f) / cols, (y - 1.f) / rows); u1 = ImVec2((float)x / cols, (float)y / rows);
            }
        }
        image(b.empty() ? artOf("INTERFACE_BUTTONS_NOPRODUCTION", "Art/Interface/Buttons/Builds/NO_PRODUCTION.dds") : b.c_str(),
              95.5f, -30.0f, 123.8f, -1.7f, IM_COL32_WHITE, 14.0f, u0, u1);
        image(artOf("INTERFACE_CITY_BAR_PRODUCTION_ICON_BEVEL", "Art/Interface/CityBar/ProductionIconBevel.tga"),
              93.3f, -32.2f, 126, 0.5f, IM_COL32_WHITE);
    }
}

} // namespace cv4engine
