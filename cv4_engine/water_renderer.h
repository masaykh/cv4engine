/* water_renderer.h - the water surface, and rivers with their flood plains.
 *
 * The sea follows the game's Water.fx (0.5 opaque, over the painted sea floor).
 * Rivers are the pieces of CIV4RiverModelInfos.xml: one per corner where rivers
 * meet, each showing its cell of AllRivers.dds; the same cell of
 * FloodPlain_baseALL.dds lies under it on flood plain plots. */
#pragma once
#include <bgfx/bgfx.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "terrain_height.h"
#include "world_renderer.h"

namespace cv4engine {

class WaterRenderer
{
public:
    /* `load` opens a picture by its game path; true = the base game's own copy. */
    bool init(const std::string& riverXml, const std::function<bgfx::TextureHandle(const char* path, bool base)>& load);
    /* Rebuilds only what changed. `flood` is the flood plain feature, -1 for none. */
    void build(int w, int h, const cv4_plot_snap* plots, const TerrainHeight& ground, int flood);
    /* `floodDepth`, `riverDepth`: where each comes among the map's see-through things
     * (mapLayerDepth of GROUND and RIVERS); -1 = that one is not drawn. */
    void drawRivers(bgfx::ProgramHandle nifProg, bgfx::UniformHandle nifSampler, int floodDepth = 0, int riverDepth = 0);
    void drawSea(double seconds);
    /* One of the game's wave models per beach piece. `file` finds a game file. */
    void drawWaves(const std::vector<WorldRenderer::Shore>& shores, double seconds,
                   const std::function<bool(const WorldRenderer::Shore&)>& visible,
                   const std::function<std::string(const char* path)>& file);
    void release();
    bool ok() const { return mOk; }

private:
    struct Piece { int cell; int links; int mouth; std::vector<int> turns; };   /* links: 1 N, 2 E, 4 S, 8 W */
    struct Mesh  { bgfx::VertexBufferHandle vb = BGFX_INVALID_HANDLE; bgfx::IndexBufferHandle ib = BGFX_INVALID_HANDLE; };
    static void drop(Mesh& m);
    struct Wave { Mesh mesh; float repeats = 1.5f, shift = 0; };
    static std::vector<Wave> loadWave(const std::string& nif);

    std::vector<Piece>   mPieces;
    std::vector<uint8_t> mSeaKey, mRiverKey;
    Mesh mSea, mRivers, mFlood;
    std::map<int, std::vector<Wave>> mWaves;      /* kind * 16 + variant */
    bgfx::ProgramHandle mWaveProg = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle mCrest = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle mFoamTex = BGFX_INVALID_HANDLE, mCrestTex = BGFX_INVALID_HANDLE;
    bgfx::ProgramHandle mProg    = BGFX_INVALID_HANDLE;
    bgfx::UniformHandle mSampler = BGFX_INVALID_HANDLE, mParams = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle mSeaTex  = BGFX_INVALID_HANDLE, mRiverTex = BGFX_INVALID_HANDLE, mFloodTex = BGFX_INVALID_HANDLE;
    bool mTried = false, mOk = false;
};

} // namespace cv4engine
