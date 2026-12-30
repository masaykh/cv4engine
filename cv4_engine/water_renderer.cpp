#include "water_renderer.h"
#include "nif_model.h"
#include "view_math.h"

#define BGFX_PLATFORM_SUPPORTS_WGSL  0
#define BGFX_PLATFORM_SUPPORTS_ESSL  0
#define BGFX_PLATFORM_SUPPORTS_METAL 0
#define BGFX_PLATFORM_SUPPORTS_DXIL  0
#define BGFX_PLATFORM_SUPPORTS_PSSL  0
#define BGFX_PLATFORM_SUPPORTS_NVN   0
#include <bgfx/embedded_shader.h>
#include <pugixml.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

#include <niflib.h>
#include <obj/NiNode.h>
#include <obj/NiTriShape.h>
#include <obj/NiTriBasedGeomData.h>
#include <obj/NiTexturingProperty.h>
#include "nif_release.h"

#include "shaders/build/vs_water.bin.h"
#include "shaders/build/fs_water.bin.h"
#include "shaders/build/vs_wave.bin.h"
#include "shaders/build/fs_wave.bin.h"

static const bgfx::EmbeddedShader s_waterShaders[] = {
    BGFX_EMBEDDED_SHADER(vs_water), BGFX_EMBEDDED_SHADER(fs_water),
    BGFX_EMBEDDED_SHADER(vs_wave), BGFX_EMBEDDED_SHADER(fs_wave), BGFX_EMBEDDED_SHADER_END()
};

namespace cv4engine {

namespace {
struct SeaVertex   { float x, y, z; uint32_t abgr; };
struct RiverVertex { float x, y, z, nx, ny, nz; uint32_t abgr; float u, v; };   /* NifModel's layout */

bgfx::VertexLayout& seaLayout()
{
    static bgfx::VertexLayout l;
    if (!l.getStride())
        l.begin().add(bgfx::Attrib::Position, 3, bgfx::AttribType::Float)
                 .add(bgfx::Attrib::Color0, 4, bgfx::AttribType::Uint8, true).end();
    return l;
}
enum Mouth { NoMouth, Straight, Clockwise, CounterClockwise };

/* A quarter turn counter-clockwise takes north to west. */
int turned(int links, int quarters)
{
    for (int i = 0; i < quarters; ++i) links = (links >> 1) | ((links & 1) << 3);
    return links;
}
uint32_t hash(int x, int y)
{
    uint32_t n = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return n ^ (n >> 16);
}
} // namespace

void WaterRenderer::drop(Mesh& m)
{
    if (bgfx::isValid(m.vb)) bgfx::destroy(m.vb);
    if (bgfx::isValid(m.ib)) bgfx::destroy(m.ib);
    m = Mesh();
}

bool WaterRenderer::init(const std::string& riverXml, const std::function<bgfx::TextureHandle(const char*, bool)>& load)
{
    if (mTried) return mOk;
    mTried = true;
    const bgfx::RendererType::Enum rt = bgfx::getRendererType();
    mProg    = bgfx::createProgram(bgfx::createEmbeddedShader(s_waterShaders, rt, "vs_water"),
                                   bgfx::createEmbeddedShader(s_waterShaders, rt, "fs_water"), true);
    mSampler = bgfx::createUniform("s_texColor", bgfx::UniformType::Sampler);
    mParams  = bgfx::createUniform("u_water", bgfx::UniformType::Vec4);
    mWaveProg = bgfx::createProgram(bgfx::createEmbeddedShader(s_waterShaders, rt, "vs_wave"),
                                    bgfx::createEmbeddedShader(s_waterShaders, rt, "fs_wave"), true);
    mCrest    = bgfx::createUniform("s_crest", bgfx::UniformType::Sampler);
    mFoamTex  = load("Art/Terrain/Waves/wave_base.dds", false);
    mCrestTex = load("Art/Terrain/Waves/wave_crest.dds", false);
    /* Sea, rivers and flood plains look as in the base game, not as in the mod's copies. */
    mSeaTex   = load("Art/Terrain/Water/Water.dds", true);
    mRiverTex = load("Art/Terrain/Routes/Rivers/AllRivers.dds", true);
    mFloodTex = load("Art/Terrain/Features/Floodplain/FloodPlain_baseALL.dds", true);

    pugi::xml_document doc;
    if (!riverXml.empty() && doc.load_file(riverXml.c_str()))
        for (pugi::xml_node n : doc.first_child().child("RiverModelInfos").children("RiverModelInfo")) {
            Piece p{ atoi(n.child_value("TextureIndex")), 0, NoMouth, {} };
            std::istringstream links(n.child_value("Connections")), turns(n.child_value("Rotations"));
            for (std::string w; links >> w;) p.links |= w == "N" ? 1 : w == "E" ? 2 : w == "S" ? 4 : w == "W" ? 8 : 0;
            for (int deg; turns >> deg;) p.turns.push_back((deg / 90) & 3);
            const std::string delta = n.child_value("DeltaType");
            p.mouth = delta == "DELTA_STRAIGHT" ? Straight : delta == "DELTA_CLOCKWISE" ? Clockwise
                    : delta == "DELTA_COUNTER_CLOCKWISE" ? CounterClockwise : NoMouth;
            mPieces.push_back(p);
        }
    mOk = bgfx::isValid(mProg);
    fprintf(stderr, "[water] %zu river pieces, pictures: sea %d, rivers %d, flood plains %d\n", mPieces.size(),
            bgfx::isValid(mSeaTex), bgfx::isValid(mRiverTex), bgfx::isValid(mFloodTex));
    return mOk;
}

void WaterRenderer::build(int w, int h, const cv4_plot_snap* plots, const TerrainHeight& ground, int flood)
{
    if (!mOk || w <= 0 || h <= 0) return;
    std::vector<uint8_t> sea, river;
    sea.reserve((size_t)w * h); river.reserve((size_t)w * h);
    for (int i = 0; i < w * h; ++i) {
        sea.push_back(plots[i].plotType);
        river.push_back((uint8_t)((plots[i].flags & 0x0c) | (plots[i].plotType == 3) | (flood >= 0 && plots[i].feature == flood ? 2 : 0)));
    }
    const auto plot = [&](int x, int y) -> uint8_t {
        return river[(size_t)std::max(0, std::min(h - 1, y)) * w + std::max(0, std::min(w - 1, x))];
    };

    if (sea != mSeaKey) {
        mSeaKey = sea;
        drop(mSea);
        std::vector<SeaVertex> v; std::vector<uint32_t> idx;
        const int nx = ground.nodesX(), nz = ground.nodesZ();
        std::vector<uint32_t> at((size_t)nx * nz, UINT32_MAX);
        const auto depth = [&](int i, int j) { return TerrainHeight::kWater - ground.node(i, j); };
        const auto vert = [&](int i, int j) {
            uint32_t& k = at[(size_t)j * nx + i];
            if (k == UINT32_MAX) {
                k = (uint32_t)v.size();
                const float a = std::max(0.0f, std::min(1.0f, depth(i, j) / 0.075f));
                v.push_back({ ground.originX() + (float)i / ground.sub(), TerrainHeight::kWater,
                              ground.originZ() + (float)j / ground.sub(), (uint32_t)(a * 255.0f + 0.5f) << 24 | 0xffffffu });
            }
            return k;
        };
        for (int j = 0; j + 1 < nz; ++j)
            for (int i = 0; i + 1 < nx; ++i) {
                if (depth(i, j) <= 0 && depth(i+1, j) <= 0 && depth(i, j+1) <= 0 && depth(i+1, j+1) <= 0) continue;
                const uint32_t a = vert(i, j), b = vert(i+1, j), c = vert(i+1, j+1), d = vert(i, j+1);
                idx.insert(idx.end(), { a, c, b, a, d, c });
            }
        if (!idx.empty()) {
            mSea.vb = bgfx::createVertexBuffer(bgfx::copy(v.data(), (uint32_t)(v.size() * sizeof v[0])), seaLayout());
            mSea.ib = bgfx::createIndexBuffer(bgfx::copy(idx.data(), (uint32_t)(idx.size() * 4)), BGFX_BUFFER_INDEX32);
        }
    }

    if (river == mRiverKey) return;
    mRiverKey = river;
    drop(mRivers); drop(mFlood);
    std::vector<RiverVertex> v, fv; std::vector<uint32_t> idx;
    const int kCells = 16;
    int missing = 0;
    for (int cy = 0; cy <= h; ++cy)
        for (int cx = 0; cx <= w; ++cx) {
            /* The corner's four plots: SW (cx-1,cy-1), SE, NW, NE. A river on a
             * plot's south edge runs east from its lower left corner. */
            const auto has = [&](int x, int y, int bit) { return x >= 0 && y >= 0 && x < w && y < h && (plot(x, y) & bit); };
            const int links = (has(cx-1, cy, 8) ? 1 : 0) | (has(cx, cy, 4) ? 2 : 0) | (has(cx-1, cy-1, 8) ? 4 : 0) | (has(cx-1, cy, 4) ? 8 : 0);
            if (!links) continue;
            const bool wet[4] = { (plot(cx, cy) & 1) != 0, (plot(cx, cy-1) & 1) != 0, (plot(cx-1, cy-1) & 1) != 0, (plot(cx-1, cy) & 1) != 0 };   /* NE SE SW NW */
            struct Fit { const Piece* p; int turn; };
            std::vector<Fit> fits, plain;
            for (const Piece& p : mPieces)
                for (int t : p.turns) {
                    if (turned(p.links, t) != links) continue;
                    if (p.mouth == NoMouth) { plain.push_back({ &p, t }); continue; }
                    /* Drawn with the river coming from the north; the piece's own
                     * SE and SW, after its turn. */
                    const bool se = wet[(1 + 4 - t) & 3], sw = wet[(2 + 4 - t) & 3];
                    if (p.mouth == Straight ? (se && sw) : p.mouth == Clockwise ? (sw && !se) : (se && !sw)) fits.push_back({ &p, t });
                }
            if (fits.empty()) fits.swap(plain);
            if (fits.empty()) { ++missing; continue; }
            const Fit f = fits[hash(cx, cy) % fits.size()];
            const float x0 = ground.originX() + 0.5f + cx, z0 = ground.originZ() + 0.5f + cy;
            const float cu = (f.p->cell % 4) * 0.25f + 0.001f, cv = (f.p->cell / 4) * 0.125f + 0.0005f;
            const float co = f.turn == 0 ? 1.0f : f.turn == 2 ? -1.0f : 0.0f, si = f.turn == 1 ? 1.0f : f.turn == 3 ? -1.0f : 0.0f;
            const uint32_t base = (uint32_t)v.size();
            for (int j = 0; j <= kCells; ++j)
                for (int i = 0; i <= kCells; ++i) {
                    const float px = (float)i / kCells - 0.5f, pz = (float)j / kCells - 0.5f;
                    const float ox = px * co - pz * si, oz = px * si + pz * co;
                    RiverVertex r{ x0 + ox, 0, z0 + oz, 0, 1, 0, 0xffffffffu, cu + (px + 0.5f) * 0.248f, cv + (0.5f - pz) * 0.124f };
                    v.push_back(r);
                    /* Flood plain only on its own plots; the river hides the join. */
                    float a = 0;
                    const float e = std::max(0.0f, std::min(1.0f, ox / 0.12f + 0.5f)), n = std::max(0.0f, std::min(1.0f, oz / 0.12f + 0.5f));
                    if (plot(cx,   cy)   & 2) a += e * n;
                    if (plot(cx,   cy-1) & 2) a += e * (1 - n);
                    if (plot(cx-1, cy-1) & 2) a += (1 - e) * (1 - n);
                    if (plot(cx-1, cy)   & 2) a += (1 - e) * n;
                    r.abgr = (uint32_t)(a * 255.0f + 0.5f) << 24 | 0xffffffu;
                    fv.push_back(r);
                }
            for (int j = 0; j < kCells; ++j)
                for (int i = 0; i < kCells; ++i) {
                    const uint32_t a = base + j * (kCells + 1) + i, b = a + 1, d = a + kCells + 1, c = d + 1;
                    idx.insert(idx.end(), { a, c, b, a, d, c });
                }
        }
    if (!idx.empty()) {
        const bgfx::VertexLayout& nl = NifModel::vertexLayout();
        const auto fill = [&](Mesh& m, const std::vector<RiverVertex>& from) {
            m.vb = bgfx::createVertexBuffer(bgfx::copy(from.data(), (uint32_t)(from.size() * sizeof from[0])), nl);
            m.ib = bgfx::createIndexBuffer(bgfx::copy(idx.data(), (uint32_t)(idx.size() * 4)), BGFX_BUFFER_INDEX32);
        };
        fill(mRivers, v); fill(mFlood, fv);
    }
    fprintf(stderr, "[water] rivers: %zu corners, %d without a fitting piece\n", v.size() / ((kCells + 1) * (kCells + 1)), missing);
}

void WaterRenderer::drawRivers(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler, int floodDepth, int riverDepth)
{
    if (!bgfx::isValid(prog)) return;
    const auto one = [&](const Mesh& m, bgfx::TextureHandle tex, float pull, int depth) {
        if (!bgfx::isValid(m.vb) || !bgfx::isValid(tex) || depth < 0) return;
        bgfx::setVertexBuffer(0, m.vb); bgfx::setIndexBuffer(m.ib);
        bgfx::setTexture(0, sampler, tex);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_MSAA
                     | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
        NifModel::Ground g;
        g.conform = true; g.pull = pull; g.light = NifModel::LightNone;
        NifModel::bindGround(g);
        bgfx::submit(0, prog, (uint32_t)depth);
    };
    one(mFlood, mFloodTex, 0.02f, floodDepth);
    one(mRivers, mRiverTex, 0.025f, riverDepth);
}

void WaterRenderer::drawSea(double seconds)
{
    if (!mOk || !bgfx::isValid(mSea.vb) || !bgfx::isValid(mSeaTex)) return;
    /* CIV4WaterPlaneInfos.xml: scale 0.00208 per unit, and the ratio of the two
     * drift rates. In a recording of the game the drift is too slow to see; here
     * it is quicker on purpose, about a twelfth of a plot per second. */
    const double kDrift = 200.0;
    const float p[4] = { (float)fmod(seconds * 0.000150003 * kDrift, 1.0), (float)fmod(seconds * 0.000029169 * kDrift, 1.0), 0.0020822511f * 180.0f, 0 };
    bgfx::setUniform(mParams, p);
    NifModel::bindFog();
    bgfx::setTexture(0, mSampler, mSeaTex);
    bgfx::setVertexBuffer(0, mSea.vb); bgfx::setIndexBuffer(mSea.ib);
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_Z | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_MSAA
                 | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    bgfx::submit(0, mProg);
}

std::vector<WaterRenderer::Wave> WaterRenderer::loadWave(const std::string& nif)
{
    using namespace Niflib;
    std::vector<Wave> out;
    if (nif.empty()) return out;
    try {
        std::vector<NiObjectRef> all = ReadNifList(nif);
        NifRelease release(all);
        for (const NiObjectRef& o : all) {
            NiTriShapeRef s = DynamicCast<NiTriShape>(o);
            NiTriBasedGeomDataRef d = s ? DynamicCast<NiTriBasedGeomData>(s->GetData()) : nullptr;
            if (!d || d->GetUVSetCount() < 1) continue;
            const std::vector<Vector3> p = d->GetVertices(); const std::vector<Color4> c = d->GetColors();
            const std::vector<TexCoord> t = d->GetUVSet(0); const std::vector<Triangle> tri = d->GetTriangles();
            if (p.empty() || tri.empty() || t.size() != p.size()) continue;
            const Matrix44 at = s->GetWorldTransform();
            std::vector<RiverVertex> v; std::vector<uint32_t> idx;
            for (size_t i = 0; i < p.size(); ++i) {
                const Vector3 q = at * p[i];
                const float a = c.size() == p.size() ? std::max(0.0f, std::min(1.0f, c[i].a)) : 1.0f;
                v.push_back({ q.x / 180.0f, q.z / 180.0f, q.y / 180.0f, 0, 1, 0, (uint32_t)(a * 255.0f + 0.5f) << 24 | 0xffffffu, t[i].u, t[i].v });
            }
            for (const Triangle& k : tri) idx.insert(idx.end(), { k.v1, k.v2, k.v3 });
            Wave w;
            for (NiPropertyRef pr : s->GetProperties())
                if (NiTexturingPropertyRef tp = DynamicCast<NiTexturingProperty>(pr))
                    if (tp->HasTexture(DECAL_0_MAP)) {
                        const TexDesc e = tp->GetTexture(DECAL_0_MAP);
                        if (e.hasTextureTransform) { w.repeats = e.tiling.u; w.shift = e.translation.v; }
                    }
            w.mesh.vb = bgfx::createVertexBuffer(bgfx::copy(v.data(), (uint32_t)(v.size() * sizeof v[0])), NifModel::vertexLayout());
            w.mesh.ib = bgfx::createIndexBuffer(bgfx::copy(idx.data(), (uint32_t)(idx.size() * 4)), BGFX_BUFFER_INDEX32);
            out.push_back(w);
        }
    } catch (const std::exception& e) { fprintf(stderr, "[water] %s: %s\n", nif.c_str(), e.what()); }
    return out;
}

void WaterRenderer::drawWaves(const std::vector<WorldRenderer::Shore>& shores, double seconds,
                              const std::function<bool(const WorldRenderer::Shore&)>& visible,
                              const std::function<std::string(const char*)>& file)
{
    if (!mOk || !bgfx::isValid(mWaveProg) || !bgfx::isValid(mFoamTex) || !bgfx::isValid(mCrestTex)) return;
    const auto ease = [](float u) { u = std::max(0.0f, std::min(1.0f, u)); return u * u * (3 - 2 * u); };
    for (const WorldRenderer::Shore& s : shores) {
        if (!visible(s)) continue;
        const int key = s.kind * 16 + s.variant;
        auto it = mWaves.find(key);
        if (it == mWaves.end()) {
            char rel[80];
            snprintf(rel, sizeof rel, "Art/Terrain/Waves/CoastWave%d_%02d.nif", s.kind, s.variant + 1);
            it = mWaves.emplace(key, loadWave(file(rel))).first;
        }
        /* The models' own keys; every one has the same. */
        const float loop = 8.33333f;
        const float t = (float)fmod(seconds + (hash(s.plot, s.kind) & 1023) / 1023.0 * loop, loop);
        const float foam  = t < 3.1225f ? 0.00545171f * ease(t / 3.1225f) : 0.00545171f - 1.00545171f * ease((t - 3.1225f) / (loop - 3.1225f));
        const float crest = -0.648874f + 0.98f * ease(t / 5.14917f);
        const float a = s.turns * kPi * 0.5f, co = cosf(a), si = sinf(a);
        const float world[16] = { co, 0, -si, 0,  0, 1, 0, 0,  si, 0, co, 0,  s.x, 0, s.z, 1 };
        for (const Wave& w : it->second) {
            const float p[4] = { foam, crest, w.repeats, w.shift };
            bgfx::setTransform(world);
            bgfx::setUniform(mParams, p);
            NifModel::Ground g;
            g.conform = true; g.pull = 0.03f; g.light = NifModel::LightNone;
            NifModel::bindGround(g);
            bgfx::setTexture(0, mSampler, mFoamTex);
            bgfx::setTexture(2, mCrest, mCrestTex);
            bgfx::setVertexBuffer(0, w.mesh.vb); bgfx::setIndexBuffer(w.mesh.ib);
            bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LEQUAL | BGFX_STATE_MSAA
                         | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
            bgfx::submit(0, mWaveProg);
        }
    }
}

void WaterRenderer::release()
{
    for (auto& kv : mWaves) for (Wave& w : kv.second) drop(w.mesh);
    mWaves.clear();
    drop(mSea); drop(mRivers); drop(mFlood);
    const auto end = [](auto& h) { if (bgfx::isValid(h)) bgfx::destroy(h); h = BGFX_INVALID_HANDLE; };
    end(mProg); end(mSampler); end(mParams); end(mSeaTex); end(mRiverTex); end(mFloodTex);
    end(mWaveProg); end(mCrest); end(mFoamTex); end(mCrestTex);
    mOk = false;
}

} // namespace cv4engine
