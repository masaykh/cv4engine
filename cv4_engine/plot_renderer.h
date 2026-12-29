/* plot_renderer.h - what people build on the land: fields, vines, cottages,
 * farm buildings, and the crops of wild resources.
 *
 * CityLayout arranges each plot from CIV4PlotLSystem.xml. The small pieces are
 * baked into one mesh per 4x4 plots; an improvement's own model (a mine, a
 * barn) stays an ordinary model, because some of them move, and the caller
 * draws it from Chunk::goals. */
#pragma once
#include "city_renderer.h"
#include "cv4_ipc.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cv4engine {

/* The SNAPSHOT_PLOTS payload; see cv4_ipc.h. */
struct PlotList
{
    struct Plot {
        int  index = 0, improvement = -1, bonus = -1, owner = -1, yield = 0;
        bool worked = false, irrigated = false, bonusImproved = false;
    };
    struct Owner { std::string era, style; };
    std::vector<Plot> plots;
    std::map<int, std::string> improvements, bonuses;     /* index -> XML type */
    std::map<int, Owner> owners;                          /* -1 = unclaimed land */
};
PlotList parsePlots(const char* text, size_t len);

class PlotRenderer
{
public:
    struct Goal  { std::string file, kfm; int plot, improvement, bonus; bool wild; int play; float x, z, rot, scale; };
    struct Chunk {
        std::string key;
        std::vector<int>  members;           /* indices into PlotList::plots */
        std::vector<Goal> goals;             /* file empty = the art define's model */
        CityRenderer::CityMesh mesh;
        int age = 0;
    };

    bool init(CityRenderer& pieces);
    /* Asked for each small piece with clips: does it move? Then it is a model of
     * its own in Chunk::goals, not part of the mesh. */
    std::function<bool(const std::string& file, const std::string& kfm, int play)> moves;
    const CityLayout& layout() const { return mLayout; }
    /* Bring everything up to date around the plots `seen` accepts. Rebuilds
     * stop for this frame once `budgetMs` is spent; the rest follow later. */
    void update(const std::shared_ptr<const PlotList>& list, const std::vector<cv4_plot_snap>& map,
                int gridW, int gridH, const TerrainHeight& ground,
                const std::function<bool(int x, int y)>& seen, double budgetMs);
    /* Chunks with something to see, from the last update. */
    const std::vector<const Chunk*>& visible() const { return mVisible; }
    void draw(const Chunk& c, bgfx::ProgramHandle prog, bgfx::UniformHandle sampler) { mPieces->draw(c.mesh, prog, sampler); }

    /* True when the layout already shows it, so the fixed model must not. */
    bool showsImprovement(int plot) const { return plot < (int)mShown.size() && (mShown[(size_t)plot] & 1); }
    bool showsBonus(int plot)       const { return plot < (int)mShown.size() && (mShown[(size_t)plot] & 2); }
    void release();

private:
    static constexpr int kChunk = 4;
    void build(Chunk& c, const PlotList& list, const std::vector<cv4_plot_snap>& map,
               int gridW, int gridH, const TerrainHeight& ground);

    CityRenderer* mPieces = nullptr;
    CityLayout    mLayout;
    std::shared_ptr<const PlotList> mList;
    std::unordered_map<int, Chunk>  mChunks;
    std::vector<uint8_t>            mShown;     /* 1 improvement, 2 bonus */
    std::vector<const Chunk*>       mVisible;
    int mFrame = 0;
};

} // namespace cv4engine
