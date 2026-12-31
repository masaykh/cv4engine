#include "world_renderer.h"
#include "nif_model.h"

#define BGFX_PLATFORM_SUPPORTS_WGSL  0
#define BGFX_PLATFORM_SUPPORTS_ESSL  0
#define BGFX_PLATFORM_SUPPORTS_METAL 0
#define BGFX_PLATFORM_SUPPORTS_DXIL  0
#define BGFX_PLATFORM_SUPPORTS_PSSL  0
#define BGFX_PLATFORM_SUPPORTS_NVN   0
#include <bgfx/embedded_shader.h>
#include <bx/math.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "shaders/build/vs_terrain.bin.h"
#include "shaders/build/fs_terrain.bin.h"

static const bgfx::EmbeddedShader s_embeddedShaders[] = {
    BGFX_EMBEDDED_SHADER(vs_terrain),
    BGFX_EMBEDDED_SHADER(fs_terrain),
    BGFX_EMBEDDED_SHADER_END()
};

namespace cv4engine {

struct WorldVertex
{
    float    x, y, z;
    float    nx, ny, nz;
    /* Color1: 4 uint8 corner-plot terrain indices (NW, NE, SE, SW),
     * normalized so the shader recovers them as floor(v_color1.* * 255 + 0.5).
     * Flat varying (see varying.def.sc) — all 4 verts of an intersection
     * quad carry the same values; the FS samples from the provoking vertex. */
    uint8_t  corners[4];
    /* The atlas piece (`piece << 2 | rot`) for the terrain of each corner, and
     * for the hill and peak rock (x, y). */
    uint8_t  pieces[4], rock[4];
    /* Intersection-local UV — [0,1] across this quad. Drives mask-piece UV. */
    float    u, v;
    /* World UV — continuous across adjacent quads. Drives detail-texture tiling. */
    float    wu, wv;
};

WorldRenderer::WorldRenderer()
{
    memset(mBlendUniform,       0, sizeof mBlendUniform);
    memset(mLayerOrderUniform,  0, sizeof mLayerOrderUniform);
    memset(mTerrainTintUniform, 0, sizeof mTerrainTintUniform);
    /* Default tint = 0.5 grey so terrains without a registered tint still
     * read something visible from the mask atlas's pattern-15 average. */
    for (int i = 0; i < kMaxTerrains; ++i) {
        mTerrainTintUniform[i*4 + 0] = 0.5f;
        mTerrainTintUniform[i*4 + 1] = 0.5f;
        mTerrainTintUniform[i*4 + 2] = 0.5f;
        mTerrainTintUniform[i*4 + 3] = 1.0f;
    }
}

WorldRenderer::~WorldRenderer()
{
    release();
}

void WorldRenderer::release()
{
    auto drop = [](auto& h) {
        if (bgfx::isValid(h)) bgfx::destroy(h);
        h = BGFX_INVALID_HANDLE;
    };
    drop(mVbh);          drop(mIbh);         drop(mProgram);
    drop(mSamplerMask);  drop(mSamplerDet);  drop(mUBlend);
    drop(mULayerOrder);  drop(mUTerrainTint); drop(mUAtlasRows); drop(mURaised);
    drop(mMaskArr);      drop(mDetailArr);   drop(mHeightTex);
    drop(mEmptyArr);
    mNumIndices = 0;
}

void WorldRenderer::setTerrainMaskArray(bgfx::TextureHandle arr)
{
    if (bgfx::isValid(mMaskArr)) bgfx::destroy(mMaskArr);
    mMaskArr = arr;
}

void WorldRenderer::setTerrainDetailArray(bgfx::TextureHandle arr)
{
    if (bgfx::isValid(mDetailArr)) bgfx::destroy(mDetailArr);
    mDetailArr = arr;
}

void WorldRenderer::setTerrainMaskPixels(const std::vector<uint8_t>& rgba, int w, int h)
{
    const size_t layer = (size_t)w * h * 4;
    mEdges.assign(mMetas.size() * 132, Edges());
    for (size_t t = 0; t < mMetas.size() && (t + 1) * layer <= rgba.size(); ++t) {
        const int rows = mMetas[t].atlasRows > 0 ? mMetas[t].atlasRows : 8;
        for (const auto& list : mMetas[t].variants)
            for (const uint8_t enc : list) {
                Edges& e = mEdges[t * 132 + enc];
                const int p = enc / 4 - 1, rot = enc & 3;
                for (int side = 0; side < 4; ++side)
                    for (int k = 0; k < kEdge * 8; ++k) {
                        const float a = (k + 0.5f) / (kEdge * 8), in = 0.012f;
                        float x = side == 1 ? 1 - in : side == 3 ? in : a, y = side == 0 ? in : side == 2 ? 1 - in : a;
                        const float ox = x, oy = y;                 /* as rotMuv in fs_terrain */
                        if (rot == 1) { x = oy; y = 1 - ox; } else if (rot == 2) { x = 1 - ox; y = 1 - oy; } else if (rot == 3) { x = 1 - oy; y = ox; }
                        const int px = std::min(w - 1, (int)((p % 4 + x) * 0.25f * w)), py = std::min(h - 1, (int)((p / 4 + y) / rows * h));
                        const uint8_t* s = &rgba[t * layer + ((size_t)py * w + px) * 4];
                        float* o = e.c[side][k / 8];
                        for (int c = 0; c < 3; ++c) o[c] += s[c] * s[3] / 255.0f / 8;
                        o[3] += s[3] / 8.0f;
                    }
            }
    }
    mMeshKey.clear();
}

void WorldRenderer::setRaisedTerrainIndices(int peakIdx, int hillIdx)
{
    mPeakIdx = peakIdx;
    mHillIdx = hillIdx;
}

void WorldRenderer::setTerrainTints(const std::vector<float>& tints)
{
    size_t copyFloats = std::min(tints.size(), (size_t)(kMaxTerrains * 4));
    memcpy(mTerrainTintUniform, tints.data(), copyFloats * sizeof(float));
}

void WorldRenderer::setTerrainMetadata(const std::vector<TerrainMeta>& metas)
{
    memset(mBlendUniform,      0, sizeof mBlendUniform);
    memset(mLayerOrderUniform, 0, sizeof mLayerOrderUniform);
    memset(mAtlasRowsUniform,  0, sizeof mAtlasRowsUniform);
    mMetas = metas; mEdges.clear(); mMeshKey.clear();
    int n = (int)std::min<size_t>(metas.size(), kMaxTerrains);
    for (int t = 0; t < n; ++t) {
        /* LayerOrder packed 4-per-vec4. Slot [t/4 * 4 + t%4]. */
        mLayerOrderUniform[(t / 4) * 4 + (t % 4)] = (float)metas[t].layerOrder;
        /* AtlasRows packed same as LayerOrder. Default 8 (4×8 grid) if zero. */
        int rows = metas[t].atlasRows > 0 ? metas[t].atlasRows : 8;
        mAtlasRowsUniform[(t / 4) * 4 + (t % 4)] = (float)rows;
        /* Blend: 4 vec4s per terrain, each vec4 holds 4 patterns. Slot
         * [t * 4 * 4 + (pattern/4) * 4 + (pattern%4)] = piece index. */
        for (int pattern = 1; pattern <= 15; ++pattern) {
            int idx = t * 16 + (pattern / 4) * 4 + (pattern % 4);
            mBlendUniform[idx] = (float)metas[t].blend[pattern];
        }
    }
}

bool WorldRenderer::init()
{
    mLayout.begin()
        .add(bgfx::Attrib::Position,  3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Normal,    3, bgfx::AttribType::Float)
        .add(bgfx::Attrib::Color1,    4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::Color2,    4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::Color3,    4, bgfx::AttribType::Uint8, true)
        .add(bgfx::Attrib::TexCoord0, 2, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 2, bgfx::AttribType::Float)
        .end();

    bgfx::RendererType::Enum rt = bgfx::getRendererType();
    bgfx::ShaderHandle vs = bgfx::createEmbeddedShader(s_embeddedShaders, rt, "vs_terrain");
    bgfx::ShaderHandle fs = bgfx::createEmbeddedShader(s_embeddedShaders, rt, "fs_terrain");
    if (!bgfx::isValid(vs) || !bgfx::isValid(fs)) {
        fprintf(stderr, "[wr] failed to create embedded shaders\n");
        return false;
    }
    mProgram = bgfx::createProgram(vs, fs, /*destroyShaders=*/true);
    if (!bgfx::isValid(mProgram)) {
        fprintf(stderr, "[wr] failed to link program\n");
        return false;
    }

    mVbh = bgfx::createDynamicVertexBuffer(1, mLayout, BGFX_BUFFER_ALLOW_RESIZE);
    mIbh = bgfx::createDynamicIndexBuffer(1, BGFX_BUFFER_ALLOW_RESIZE | BGFX_BUFFER_INDEX32);
    if (!bgfx::isValid(mVbh) || !bgfx::isValid(mIbh)) {
        fprintf(stderr, "[wr] failed to create dynamic buffers\n");
        return false;
    }

    mSamplerMask = bgfx::createUniform("s_masks",   bgfx::UniformType::Sampler);
    mSamplerDet  = bgfx::createUniform("s_details", bgfx::UniformType::Sampler);
    mUBlend      = bgfx::createUniform("u_terrainBlend",
                                       bgfx::UniformType::Vec4,
                                       kMaxTerrains * 4);
    mULayerOrder = bgfx::createUniform("u_terrainLO",
                                       bgfx::UniformType::Vec4,
                                       kMaxTerrains / 4);
    mUTerrainTint = bgfx::createUniform("u_terrainTint",
                                        bgfx::UniformType::Vec4,
                                        kMaxTerrains);
    mURaised     = bgfx::createUniform("u_raised", bgfx::UniformType::Vec4);
    mUAtlasRows  = bgfx::createUniform("u_terrainAtlasRows",
                                        bgfx::UniformType::Vec4,
                                        kMaxTerrains / 4);

    fprintf(stderr, "[wr] initialized (program=%u)\n", mProgram.idx);
    return true;
}

void WorldRenderer::buildMesh(uint16_t gridWidth, uint16_t gridHeight,
                              const cv4_plot_snap* plots, uint32_t numPlots)
{
    if (!plots || numPlots == 0 || gridWidth == 0 || gridHeight == 0) {
        mNumIndices = 0;
        return;
    }

    auto plotAt = [&](int gx, int gy) -> const cv4_plot_snap& {
        /* Clamp out-of-grid intersections to the nearest existing plot —
         * the boundary intersection quads extrapolate the edge plot's
         * terrain outward so every plot's full area is covered. */
        int cx = std::max(0, std::min((int)gridWidth  - 1, gx));
        int cy = std::max(0, std::min((int)gridHeight - 1, gy));
        return plots[cy * gridWidth + cx];
    };

    /* Cell layout: plot (px, py) center at (worldOffX + (px+0.5), _, worldOffZ + (py+0.5)).
     * Intersection (ix, iy) where ix ∈ [-1, W-1], iy ∈ [-1, H-1] sits at
     * world (worldOffX + (ix+1), worldOffZ + (iy+1)). The intersection quad
     * spans ±0.5 cellSize and its 4 verts coincide with the 4 surrounding
     * plot centers (NW=ix,iy  NE=ix+1,iy  SE=ix+1,iy+1  SW=ix,iy+1). */
    const float cellSize  = 1.0f;
    /* Detail tiling: 1 detail-texture period covers `detailPlots` plots. */
    const float detailPlots = 4.0f;
    const float detailScale = 1.0f / (detailPlots * cellSize);

    /* The host re-sends the whole map every few seconds; only terrain and
     * plot type matter here, so skip the rebuild when neither changed. */
    std::vector<uint8_t> key;
    key.reserve((size_t)gridWidth * gridHeight * 2 + 2);
    key.push_back((uint8_t)mPeakIdx); key.push_back((uint8_t)mHillIdx);
    for (int i = 0; i < gridWidth * gridHeight; ++i) {
        key.push_back(plots[i].terrain); key.push_back(plots[i].plotType);
    }
    if (mNumIndices > 0 && key == mMeshKey) return;
    mMeshKey.swap(key);

    const bool newShape = mHeight.build(gridWidth, gridHeight, plots);
    const TerrainHeight& H = mHeight;
    const int sub = H.sub();
    if (newShape) {
        /* Surface normal per node, scaled by how much sun reaches it. */
        mNodeNormal.resize((size_t)H.nodesX() * H.nodesZ() * 3);
        const float step = 1.0f / sub;
        const float sx = 0.567f, sy = 0.700f, sz = -0.434f;   /* towards the sun */
        for (int j = 0; j < H.nodesZ(); ++j)
            for (int i = 0; i < H.nodesX(); ++i) {
                float nx = -(H.node(i+1, j) - H.node(i-1, j)) / (2 * step);
                float nz = -(H.node(i, j+1) - H.node(i, j-1)) / (2 * step);
                float il = 1.0f / sqrtf(nx*nx + 1.0f + nz*nz);
                float vis = 1.0f;
                const float y0 = H.node(i, j) + 0.015f;
                for (int k = 1; k <= 14; ++k) {
                    const float t = 0.09f * k;
                    const float over = H.at(H.originX() + i*step + sx*t,
                                            H.originZ() + j*step + sz*t) - (y0 + sy*t);
                    if (over > 0.0f) vis = std::min(vis, 1.0f - std::min(1.0f, over / 0.08f));
                }
                vis = 0.35f + 0.65f * vis;
                float* o = &mNodeNormal[((size_t)j * H.nodesX() + i) * 3];
                o[0] = nx*il*vis; o[1] = il*vis; o[2] = nz*il*vis;
            }
        /* For things that follow the ground: they float where there is water. */
        std::vector<float> stand(H.nodes());
        for (float& y : stand) y = std::max(y, TerrainHeight::kWater);
        if (bgfx::isValid(mHeightTex)) bgfx::destroy(mHeightTex);
        mHeightTex = bgfx::createTexture2D((uint16_t)H.nodesX(), (uint16_t)H.nodesZ(), false, 1,
            bgfx::TextureFormat::R32F, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP,
            bgfx::copy(stand.data(), (uint32_t)(stand.size() * sizeof(float))));
    }

    /* Which atlas piece shows terrain `t` in a corner pattern: the variant that
     * fits best beside the western and southern neighbours, chosen by chance
     * among about equals. */
    struct Picks { uint8_t t[6], enc[6]; int n = 0; };
    std::vector<Picks> below((size_t)gridWidth + 1), row((size_t)gridWidth + 1);
    auto pick = [&](int col, int iy, int t, int pattern) -> uint8_t {
        if (t < 0 || t >= (int)mMetas.size()) return 60;
        const std::vector<uint8_t>& list = mMetas[t].variants[pattern];
        uint8_t best = list.empty() ? mMetas[t].blend[pattern] : list[0];
        if (list.size() > 1 && !mEdges.empty()) {
            auto edge = [&](const Picks& p, int side) -> const float* {
                for (int k = 0; k < p.n; ++k) if (p.t[k] == t) return &mEdges[(size_t)t * 132 + p.enc[k]].c[side][0][0];
                return nullptr;
            };
            const float* west  = col > 0 ? edge(row[col - 1], 1) : nullptr;
            const float* south = edge(below[col], 0);
            float least = 1e30f;
            for (const uint8_t enc : list) {
                const Edges& e = mEdges[(size_t)t * 132 + enc];
                uint32_t h = (uint32_t)(col * 7349 + iy * 9151 + enc * 3571 + t * 131) * 2654435761u; h ^= h >> 15;
                float cost = (h & 1023) / 1023.0f * 2.0f;
                for (int k = 0; k < kEdge * 4; ++k) {
                    if (west)  cost += fabsf(west[k]  - e.c[3][0][k]) / (kEdge * 4);
                    if (south) cost += fabsf(south[k] - e.c[2][0][k]) / (kEdge * 4);
                }
                if (cost < least) { least = cost; best = enc; }
            }
        }
        Picks& p = row[col];
        if (p.n < 6) { p.t[p.n] = (uint8_t)t; p.enc[p.n++] = best; }
        return best;
    };

    mShores.clear();
    std::vector<WorldVertex> verts;
    std::vector<uint32_t>    inds;
    /* (W+1) x (H+1) intersection quads, each split into sub x sub cells. */
    const size_t nQuads = (size_t)(gridWidth + 1) * (gridHeight + 1);
    verts.reserve(nQuads * (sub + 1) * (sub + 1));
    inds.reserve(nQuads * sub * sub * 6);

    for (int iy = -1; iy < gridHeight; ++iy) {
        below.swap(row); std::fill(row.begin(), row.end(), Picks());
        for (int ix = -1; ix < gridWidth; ++ix) {
            /* North is up the map, +z; the pictures are drawn with north on top. */
            const cv4_plot_snap& pNW = plotAt(ix,   iy+1);
            const cv4_plot_snap& pNE = plotAt(ix+1, iy+1);
            const cv4_plot_snap& pSE = plotAt(ix+1, iy);
            const cv4_plot_snap& pSW = plotAt(ix,   iy);

            /* Hills and peaks are translucent rock painted over the plot's own
             * terrain, so a corner carries both: terrain in the low 6 bits,
             * raised kind (1 hill, 2 peak) in the top 2. */
            auto cornerIdx = [this](const cv4_plot_snap& p) -> uint8_t {
                uint8_t c = mLayerOf.size() == 256 ? mLayerOf[p.terrain] : p.terrain;
                if (c >= kMaxTerrains) c = 0;
                if (p.plotType == 0 && mPeakIdx >= 0) c |= 2 << 6;
                if (p.plotType == 1 && mHillIdx >= 0) c |= 1 << 6;
                return c;
            };
            uint8_t corners[4] = {
                cornerIdx(pNW), cornerIdx(pNE), cornerIdx(pSE), cornerIdx(pSW),
            };

            /* Every vertex carries the quad's 4 corner terrains; muv runs 0..1
             * across the quad so the blend pieces map as before. */
            const uint32_t base = (uint32_t)verts.size();
            const int i0 = (ix + 1) * sub, j0 = (iy + 1) * sub;
            WorldVertex v;
            memcpy(v.corners, corners, 4);
            memset(v.pieces, 0, 4); memset(v.rock, 0, 4);
            {
                /* The lowest layer covers the whole quad; the others only their corners. */
                int lowest = corners[0] & 63;
                auto order = [&](int t) { return t < (int)mMetas.size() ? mMetas[t].layerOrder : 0; };
                for (int k = 1; k < 4; ++k) if (order(corners[k] & 63) < order(lowest)) lowest = corners[k] & 63;
                for (int k = 0; k < 4; ++k) {
                    const int t = corners[k] & 63;
                    int pattern = 0, first = k;
                    for (int q = 3; q >= 0; --q) if ((corners[q] & 63) == t) { pattern |= 1 << q; first = q; }
                    v.pieces[k] = first < k ? v.pieces[first] : pick(ix + 1, iy, t, t == lowest ? 15 : pattern);
                }
                const cv4_plot_snap* around[4] = { &pNW, &pNE, &pSE, &pSW };
                int wet = 0, water = -1; bool one = true;
                for (int k = 0; k < 4; ++k) if (around[k]->plotType == 3) {
                    wet |= 1 << k;
                    if (water >= 0 && water != (corners[k] & 63)) one = false;
                    water = corners[k] & 63;
                }
                if (wet && wet != 15 && one && water < (int)mMetas.size() && ix >= 0 && iy >= 0 && ix + 1 < gridWidth && iy + 1 < gridHeight) {
                    static const uint8_t kinds[4] = { 1, 3, 5, 7 };
                    for (const uint8_t kind : kinds)
                        for (int turn = 0, p = kind; turn < (kind == 5 ? 2 : 4); ++turn, p = ((p << 1) | (p >> 3)) & 15)
                            if (p == (wet ^ 15)) {
                                int k = 0, variant = 0;
                                while (!(wet & (1 << k))) ++k;
                                const auto& list = mMetas[water].variants[wet];
                                for (size_t q = 0; q < list.size(); ++q) if (list[q] == v.pieces[k]) variant = (int)q;
                                mShores.push_back({ H.originX() + ix + 1.5f, H.originZ() + iy + 1.5f, iy * gridWidth + ix, kind, variant, turn });
                            }
                }
                for (int kind = 1; kind <= 2; ++kind) {
                    int pattern = 0;
                    for (int q = 0; q < 4; ++q) if ((corners[q] >> 6) == kind) pattern |= 1 << q;
                    if (pattern) v.rock[kind - 1] = pick(ix + 1, iy, kind == 1 ? mHillIdx : mPeakIdx, pattern);
                }
            }
            for (int b = 0; b <= sub; ++b)
                for (int a = 0; a <= sub; ++a) {
                    const int ni = i0 + a, nj = j0 + b;
                    v.x = H.originX() + (float)ni / sub;
                    v.z = H.originZ() + (float)nj / sub;
                    v.y = H.node(ni, nj);
                    const float* n = &mNodeNormal[((size_t)nj * H.nodesX() + ni) * 3];
                    v.nx = n[0]; v.ny = n[1]; v.nz = n[2];
                    v.u = (float)a / sub; v.v = 1.0f - (float)b / sub;
                    v.wu = v.x * detailScale; v.wv = -v.z * detailScale;
                    verts.push_back(v);
                }
            for (int b = 0; b < sub; ++b)
                for (int a = 0; a < sub; ++a) {
                    /* Diagonal (a,b)-(a+1,b+1); TerrainHeight::at() relies on it. */
                    const uint32_t p0 = base + b * (sub + 1) + a;
                    const uint32_t p1 = p0 + 1, p3 = p0 + sub + 1, p2 = p3 + 1;
                    inds.insert(inds.end(), { p0, p2, p1, p0, p3, p2 });
                }
        }
    }

    bgfx::update(mVbh, 0, bgfx::copy(verts.data(),
                 (uint32_t)(verts.size() * sizeof(WorldVertex))));
    bgfx::update(mIbh, 0, bgfx::copy(inds.data(),
                 (uint32_t)(inds.size() * sizeof(uint32_t))));
    mNumIndices = (uint32_t)inds.size();
    mGridW = gridWidth;
    mGridH = gridHeight;

    fprintf(stderr, "[wr] buildMesh: %ux%u plots -> %zu intersection verts, %zu indices\n",
            gridWidth, gridHeight, verts.size(), inds.size());
}

void WorldRenderer::setCameraMatrices(const float* view, const float* proj)
{
    for (int i = 0; i < 16; ++i) {
        mCameraView[i] = view[i];
        mCameraProj[i] = proj[i];
    }
    mHaveCameraOverride = true;
}

void WorldRenderer::render(int viewportWidth, int viewportHeight)
{
    if (mNumIndices == 0 || !bgfx::isValid(mProgram)) return;

    float view[16], proj[16];
    if (mHaveCameraOverride) {
        for (int i = 0; i < 16; ++i) { view[i] = mCameraView[i]; proj[i] = mCameraProj[i]; }
    } else {
        float gridDiag = (float)((mGridW + mGridH) ? (mGridW + mGridH) : 32);
        bx::Vec3 eye  = {gridDiag * 0.5f, gridDiag * 0.7f, gridDiag * 0.6f};
        bx::Vec3 at   = {0.0f, 0.0f, 0.0f};
        bx::Vec3 up   = {0.0f, 1.0f, 0.0f};
        bx::mtxLookAt(view, eye, at, up);
        float aspect = (float)viewportWidth / (float)(viewportHeight ? viewportHeight : 1);
        bx::mtxProj(proj, 50.0f, aspect, 0.1f, 500.0f,
                    bgfx::getCaps()->homogeneousDepth);
    }
    bgfx::setViewTransform(0, view, proj);
    bgfx::setViewRect(0, 0, 0, uint16_t(viewportWidth), uint16_t(viewportHeight));

    const uint64_t state = BGFX_STATE_WRITE_RGB | BGFX_STATE_WRITE_A
                         | BGFX_STATE_WRITE_Z   | BGFX_STATE_DEPTH_TEST_LESS
                         | BGFX_STATE_MSAA;

    /* Per-terrain uniforms uploaded each frame (cheap; tiny). */
    bgfx::setUniform(mUBlend,       mBlendUniform,       kMaxTerrains * 4);
    bgfx::setUniform(mULayerOrder,  mLayerOrderUniform,  kMaxTerrains / 4);
    bgfx::setUniform(mUTerrainTint, mTerrainTintUniform, kMaxTerrains);
    const float raised[4] = { (float)std::max(mHillIdx, 0), (float)std::max(mPeakIdx, 0), 0, 0 };
    bgfx::setUniform(mURaised, raised);
    bgfx::setUniform(mUAtlasRows,   mAtlasRowsUniform,   kMaxTerrains / 4);

    /* Log the first render where both arrays are bound. (Previously this
     * was a plain "first render" log that fired before texture binding,
     * making it look like the textures were missing.) */
    static bool s_loggedBound   = false;
    static bool s_loggedMissing = false;
    if (!s_loggedBound && bgfx::isValid(mMaskArr) && bgfx::isValid(mDetailArr)) {
        fprintf(stderr, "[wr] first render with bound arrays: mask=%u detail=%u indices=%u\n",
                mMaskArr.idx, mDetailArr.idx, mNumIndices);
        s_loggedBound = true;
    } else if (!s_loggedMissing && (!bgfx::isValid(mMaskArr) || !bgfx::isValid(mDetailArr))) {
        fprintf(stderr, "[wr] WARNING: rendering with unbound arrays mask=%s detail=%s indices=%u\n",
                bgfx::isValid(mMaskArr)   ? "OK" : "INVALID",
                bgfx::isValid(mDetailArr) ? "OK" : "INVALID",
                mNumIndices);
        s_loggedMissing = true;
    }

    /* Until the terrain's pictures are there, an empty one stands in: Direct3D reads
     * nothing from a sampler without a texture, Mesa's software Vulkan crashes. */
    if (!bgfx::isValid(mMaskArr) || !bgfx::isValid(mDetailArr)) {
        if (!bgfx::isValid(mEmptyArr)) {
            const uint8_t none[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };      /* two layers: only then is it an array */
            mEmptyArr = bgfx::createTexture2D(1, 1, false, 2, bgfx::TextureFormat::RGBA8, BGFX_TEXTURE_NONE, bgfx::copy(none, sizeof none));
        }
    }
    bgfx::setTexture(0, mSamplerMask, bgfx::isValid(mMaskArr)   ? mMaskArr   : mEmptyArr);
    bgfx::setTexture(1, mSamplerDet,  bgfx::isValid(mDetailArr) ? mDetailArr : mEmptyArr);

    NifModel::bindFog();
    bgfx::setVertexBuffer(0, mVbh);
    bgfx::setIndexBuffer(mIbh, 0, mNumIndices);
    bgfx::setState(state);
    bgfx::submit(0, mProgram);
}

} /* namespace cv4engine */
