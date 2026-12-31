/* world_renderer.h — bgfx renderer for Civ4-style terrain.
 *
 * Algorithm:
 *   - One quad per *intersection* (the 4-plot corner). Each quad's 4 verts
 *     sit at the centers of the 4 surrounding plots.
 *   - Each quad carries its 4 corner-plot terrain indices as a flat varying
 *     (NW, NE, SE, SW).
 *   - Fragment shader collects the unique terrains (max 4), sorts ascending
 *     by LayerOrder, composites alpha-over: lowest is the base layer drawn
 *     at full opacity; each higher layer samples a 128×128 piece from the
 *     terrain's 4-col × 8-row mask atlas, picked by the 4-bit corner
 *     pattern, and is alpha-over'd on top.
 */
#pragma once

#include <bgfx/bgfx.h>
#include <stdint.h>
#include <vector>
#include "cv4_ipc.h"
#include "terrain_height.h"

namespace cv4engine {

/* Must match MAX_TERRAINS in fs_terrain.sc. AoE has 28 terrains, vanilla has 7. */
static const int kMaxTerrains = 64;

struct TerrainMeta
{
    int     layerOrder = 0;
    /* Per-terrain atlas grid. Almost every terrain is 4×8 of 128×128 pieces,
     * but Peak/Hill use 4×4 of 256×256 (1024×1024 DDS). Detected at load
     * time from the source image's aspect ratio. cols is always 4. */
    int     atlasRows  = 8;
    uint8_t blend[16]  = {0};   /* blend[pattern] = piece index 1..32; 0=none */
    std::vector<uint8_t> variants[16];   /* pieces to choose from, same encoding */
};

class WorldRenderer
{
public:
    WorldRenderer();
    ~WorldRenderer();

    bool init();
    /* Free every GPU object. Call before bgfx::shutdown(); safe to repeat. */
    void release();

    /* Two 2D texture arrays, one layer per terrain index:
     *   masks   — 4-col × 8-row × 128px corner-mask atlas (e.g. GrassBlend.dds)
     *   details — square tiled base texture (e.g. GrassDETAIL.dds)
     * Renderer takes ownership; pass BGFX_INVALID_HANDLE to clear. */
    void setTerrainMaskArray(bgfx::TextureHandle arr);
    /* The same pictures (RGBA8, one after the other), to see which pieces fit
     * together at their edges. After setTerrainMetadata. */
    void setTerrainMaskPixels(const std::vector<uint8_t>& rgba, int w, int h);
    void setTerrainDetailArray(bgfx::TextureHandle arr);

    /* Per-terrain LayerOrder + blend table. metas.size() must be ≤ kMaxTerrains. */
    void setTerrainMetadata(const std::vector<TerrainMeta>& metas);

    /* Per-terrain tint = average RGB of pattern-15 piece (full-coverage piece
     * in the mask atlas). Uploaded as vec4 array; the shader's base layer
     * multiplies tint × detail × 2.0 so same-biome interiors are uniform
     * across plots (no visible per-piece repetition). `tints` is RGBA
     * (alpha unused) packed `[layer*4 + 0..3]`; size must be 4*kMaxTerrains. */
    void setTerrainTints(const std::vector<float>& tints);

    /* Tell the renderer which terrain-array layer indices correspond to
     * the PEAK and HILL art-def overlays (ART_DEF_TERRAIN_PEAK / _HILL).
     * When a plot snapshot has plotType==0 (peak) or plotType==1 (hill),
     * its corner-terrain index is overridden with the corresponding
     * raised index so the shader applies the HillBlend/PeakBlend mask
     * atlas instead of the base terrain. Pass -1 to disable override.
     * Hill/peak plots in Civ4
     * render the raised mask piece in place of the base terrain. */
    void setRaisedTerrainIndices(int peakIdx, int hillIdx);
    /* The layer that shows each kind of ground (256 of them). Default: its own number. */
    void setTerrainLayers(const std::vector<uint8_t>& of) { if (of != mLayerOf) { mLayerOf = of; mMeshKey.clear(); } }
    /* The average colour (r, g, b) of a kind of ground as drawn, of the peaks' cover
     * (-1) or the hills' (-2); null if there is none. The small map paints with it. */
    const float* groundTint(int terrain) const {
        const int l = terrain == -1 ? mPeakIdx : terrain == -2 ? mHillIdx : terrain < 0 || terrain > 255 ? -1
                    : mLayerOf.size() == 256 ? mLayerOf[(size_t)terrain] : terrain;
        return l >= 0 && l < kMaxTerrains ? &mTerrainTintUniform[l * 4] : nullptr; }

    /* Rebuild the intersection-quad mesh from the plot snapshot. */
    void buildMesh(uint16_t gridWidth, uint16_t gridHeight,
                   const cv4_plot_snap* plots, uint32_t numPlots);

    void render(int viewportWidth, int viewportHeight);

    void setCameraMatrices(const float* view, const float* proj);
    void clearCameraOverride() { mHaveCameraOverride = false; }

    bool hasMesh() const { return mNumIndices > 0; }

    /* Where land meets water: kind 1 = land in one corner, 3 = on one side, 5 =
     * in opposite corners, 7 = in three; which beach variant; clockwise turns. */
    struct Shore { float x, z; int plot, kind, variant, turns; };
    const std::vector<Shore>& shores() const { return mShores; }

    /* The ground surface, for placing things on it. */
    const TerrainHeight& height() const { return mHeight; }
    /* The same surface as an R32F/R16F texture, one texel per lattice node. */
    bgfx::TextureHandle heightTexture() const { return mHeightTex; }

private:
    bgfx::VertexLayout              mLayout;
    bgfx::ProgramHandle             mProgram     = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mSamplerMask = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mSamplerDet  = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mUBlend      = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mULayerOrder = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mUTerrainTint = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mUAtlasRows  = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle             mURaised     = BGFX_INVALID_HANDLE;
    bgfx::DynamicVertexBufferHandle mVbh         = BGFX_INVALID_HANDLE;
    bgfx::DynamicIndexBufferHandle  mIbh         = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle             mMaskArr     = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle             mDetailArr   = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle             mEmptyArr    = BGFX_INVALID_HANDLE;   /* stands in while the two above are not there */

    /* CPU-side packed uniform buffers — uploaded each frame. */
    std::vector<uint8_t> mLayerOf;
    float    mBlendUniform[kMaxTerrains * 4 * 4];   /* 4 vec4s per terrain */
    float    mLayerOrderUniform[(kMaxTerrains / 4) * 4]; /* packed 4-per-vec4 */
    float    mTerrainTintUniform[kMaxTerrains * 4]; /* RGBA per terrain */
    float    mAtlasRowsUniform[(kMaxTerrains / 4) * 4]; /* rows-per-atlas, packed 4-per-vec4 */

    std::vector<uint8_t> mMeshKey;        /* what the current mesh was built from */
    std::vector<TerrainMeta> mMetas;
    std::vector<Shore>  mShores;
    static const int kEdge = 16;          /* samples along a piece's edge */
    struct Edges { float c[4][kEdge][4]; };   /* top, right, bottom, left */
    std::vector<Edges>  mEdges;           /* terrain * 132 + encoded piece */
    TerrainHeight       mHeight;
    bgfx::TextureHandle mHeightTex = BGFX_INVALID_HANDLE;
    std::vector<float>  mNodeNormal;      /* xyz per lattice node */

    uint32_t mNumIndices  = 0;
    uint16_t mGridW       = 0;
    uint16_t mGridH       = 0;
    int      mPeakIdx     = -1;
    int      mHillIdx     = -1;
    bool     mHaveCameraOverride = false;
    float    mCameraView[16]{};
    float    mCameraProj[16]{};
};

} /* namespace cv4engine */
