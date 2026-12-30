/* plot_renderer.h - what people build on the land: fields, vines, cottages,
 * farm buildings, and the crops of wild resources.
 *
 * CityLayout arranges each plot from CIV4PlotLSystem.xml. The small pieces are
 * baked into one mesh per 4x4 plots; an improvement's own model (a mine, a
 * barn) stays an ordinary model, because some of them move, and the caller
 * draws it from Chunk::goals. */
#pragma once
#include "city_renderer.h"
#include "effects.h"
#include "cv4_ipc.h"
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cv4engine {

struct LayerValue;      /* map_layers.h */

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
    /* A layer of the mod's own plot data (map_layers.h): its values' names, and what
     * each revealed plot has. The plot effects of Ashes of Erebus are one. */
    struct Layer {
        std::string name;
        std::map<int, std::string> types;                 /* value -> PLOT_EFFECT_X */
        std::vector<std::pair<int, int>> plots;           /* plot, value */
    };
    std::vector<Layer> layers;
    Layer& layer(int index) { if ((size_t)index >= layers.size()) layers.resize((size_t)index + 1); return layers[(size_t)index]; }
    std::vector<std::pair<std::string, bool>> switches;   /* layers the player can switch: name, shown */
    std::vector<int> enemies;                             /* plots where an enemy stands on the player's land */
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
    /* Forests and the like (<TileArtType>TILE_ART_TYPE_TREES): one model on each
     * corner between plots for each kind of trees round it, chosen by which of the
     * four plots have that kind (same feature and variety). Corner (cx, cy) is the
     * south-west corner of plot (cx, cy). `file` is a game path of the art defines;
     * `plots` are the map indices of the plots the piece has trees on. Plots
     * `shown` refuses count as bare. The list is made anew only when the map's
     * features or what is shown of them change. */
    struct TreePiece { int cx, cy, feature, mask; const std::string* file; float scale; int plots[4]; int count; };
    const std::vector<TreePiece>& treePieces(const ArtDb& art, const std::vector<cv4_plot_snap>& map, int gridW, int gridH,
                                             const std::function<bool(const cv4_plot_snap&)>& shown);
    /* Chunks with something to see, from the last update. */
    const std::vector<const Chunk*>& visible() const { return mVisible; }
    void draw(const Chunk& c, bgfx::ProgramHandle prog, bgfx::UniformHandle sampler) { mPieces->draw(c.mesh, prog, sampler); }

    /* Plot effects (a mod's flames, mists, haunted lands) of the plots the last
     * update() saw: each plays its feature's model for as long as this is called. */
    void holdEffects(Effects& fx, ArtDb& art, const TerrainHeight& ground);
    /* Is the plot in the window? Asked for values shown on plots the player has not
     * revealed (fog="always"), where update()'s `seen` says no. */
    std::function<bool(int x, int y)> inView;
    /* The ground band (map_layers.h): the pictures and colours that the last update()
     * laid on the plots' ground, in the order of the stack. After the terrain. */
    void drawGround(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler);
    /* The sounds of layer values (sound="AS3D_X") near the plot position (cx, cy), in
     * plots from the map's lower left corner: for each script the nearest plot with
     * it, if it is within `reach` plots. */
    struct Sound { std::string script; float x, y, dist; };      /* dist: 0 at the plot, 1 at `reach` */
    std::vector<Sound> sounds(float cx, float cy, float reach) const;
    /* True where a plot effect's model stands in for the plot's own feature model
     * (CvPlot::updateFeatureSymbol of the mod's DLL: one symbol per plot, and the
     * effect's wins). Tile art such as trees is not a symbol and stays. */
    bool hidesFeature(int plot) const { return plot >= 0 && (size_t)plot < mEffectPlot.size() && mEffectPlot[(size_t)plot]; }
    /* How bright effects are on plots explored but not in sight now: the fog's
     * value while it is on, else 1. */
    float unseenLight = 1.0f;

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
    std::shared_ptr<const PlotList> mList, mEffectList;     /* the second keeps mEffects' names alive */
    std::unordered_map<int, Chunk>  mChunks;
    std::vector<uint8_t>            mShown;     /* 1 improvement, 2 bonus */
    std::vector<const Chunk*>       mVisible;
    /* Features that tile on the corners between plots (ice), baked like the rest. */
    static constexpr int kTileChunk = 8;
    void updateTiles(const std::vector<cv4_plot_snap>& map, int gridW, int gridH, const TerrainHeight& ground,
                     const std::function<bool(int x, int y)>& seen);
    std::unordered_map<int, Chunk>  mTileChunks;
    std::vector<uint8_t>            mTiling;    /* by feature index: 1 = tiles on corners */
    std::vector<const EffectArt*>   mPlayed;    /* by feature index: played as an effect, or null */
    bool                            mAnyPlayed = false, mPlayedKnown = false;
    bool                            mAnyTiling = false;
    size_t                          mTileMap = 0;
    std::vector<TreePiece>          mTrees;     /* treePieces() */
    std::vector<uint8_t>            mTreeKey;   /* what mTrees was made from: a byte for each plot */
    const ArtDb*                    mTreeArt = nullptr;
    int                             mTreeW = 0;
    int                             mTileFrame = 0;
    struct EffectAt { int plot; float x, z; const std::string* type; const EffectArt* art = nullptr; bool unseen = false;
                      int band = 1; float lift = 0; unsigned depth = 0; };       /* band: LayerValue::Band; lift: plots above the ground; depth: mapLayerDepth() */
    std::map<std::string, EffectArt> mLayerArt;              /* a layer value's own model, by "file|scale" */
    std::vector<uint8_t>            mEffectPlot; /* by plot: has an effect with a model */
    std::vector<EffectAt>           mEffects;   /* in view */
    std::vector<EffectAt>           mEnemies;   /* in view; no type */
    /* The ground band: one mesh of all its pictures and colours, lowest layer first. */
    struct GroundAt    { int plot, layer, value; const LayerValue* how; bool bare; unsigned depth = 0; };    /* bare: not revealed; depth: mapLayerDepth() */
    struct GroundRange { std::string texture; bool bare; uint32_t first, count; unsigned depth = 0; };
    struct SoundAt     { const std::string* script; int x, y; };
    void buildGround(const std::vector<GroundAt>& items, int gridW, int gridH, const TerrainHeight& ground);
    void destroyGround();
    std::string                     mGroundKey;
    std::vector<GroundRange>        mGroundRanges;
    bgfx::VertexBufferHandle        mGroundVb = BGFX_INVALID_HANDLE;
    bgfx::IndexBufferHandle         mGroundIb = BGFX_INVALID_HANDLE;
    bgfx::TextureHandle             mWhite = BGFX_INVALID_HANDLE;
    std::map<std::string, bgfx::TextureHandle> mGroundTextures;     /* by file */
    std::map<std::string, std::string>         mPictures;           /* game path -> file */
    std::vector<SoundAt>            mSounds;    /* of the last update() */
    int mFrame = 0;
};

} // namespace cv4engine
