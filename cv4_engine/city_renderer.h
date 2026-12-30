/* city_renderer.h - cities on the map: houses, paving, and the name bar.
 *
 * Houses are arranged by CityLayout and baked into one mesh per city, so a
 * city costs a handful of draws. Real buildings (palace, temples) are ordinary
 * models; the caller draws them from CityMesh::buildings. */
#pragma once
#include "art_db.h"
#include "city_layout.h"
#include "nif_model.h"
#include "terrain_height.h"
#include <bgfx/bgfx.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct ImFont;

namespace cv4engine {

/* One line of the SNAPSHOT_CITIES payload; see cv4_ipc.h. */
struct CityInfo
{
    int  x = 0, y = 0, owner = -1, id = 0, pop = 1;
    bool own = false, capital = false, atWar = false;
    bool star = false;                    /* its size stands in a star, not a circle */
    bool selected = false;                /* one of the cities picked on the map: its bar glows */
    bool greatWall = false;               /* round its owner's land on this landmass */
    int  growth = 0;                      /* -1 shrinking, 0 stagnant, 1 growing */
    std::string era, style;
    float food[3] = {0, 0, 0};            /* bar shares: stored, coming, being lost */
    float prod[3] = {0, 0, 0};            /* bar shares: stored, coming, from food */
    std::string name, production, button; /* UTF-8 */
    std::string icons;                    /* the row above the bar; text icons as character codes */
    std::vector<std::string> buildings;   /* BUILDING_... */
};
std::vector<CityInfo> parseCities(const char* text, size_t len);
/* From the last snapshot read: is this player one of the barbarians? */
bool cityBarbarian(int player);

class CityRenderer
{
public:
    struct Placed { const ArtDb::BuildingArt* art; float x, y, z, rot, scale; };
    struct Range  { std::string texture; int kind; float alphaRef; uint32_t first, count; };
    struct CityMesh {
        std::string key;
        float ground[9] = {0};
        bgfx::VertexBufferHandle vb = BGFX_INVALID_HANDLE;
        bgfx::IndexBufferHandle  ib = BGFX_INVALID_HANDLE;
        std::vector<Range>  ranges;
        std::vector<Placed> buildings;
        std::vector<NifModel::Cut> cuts;      /* no trees here */
    };

    /* Geometry on its way into one mesh. */
    struct Bake {
        enum How { Paving,       /* flat, under everything */
                   Upright,      /* stands level; its shadow follows the ground */
                   Bend,         /* follows the ground, hides what is behind it */
                   Flat,         /* follows the ground, painted on it */
                   Afloat };     /* level at the map's height 0, whatever the ground does (ice) */
        struct V { float x, y, z, nx, ny, nz; uint32_t abgr; float u, v; };
        struct Group { std::vector<V> v; std::vector<uint32_t> i; float ref = 0; };
        std::map<std::pair<int, std::string>, Group> groups;      /* 0 paving, 1 shadow, 2 solid */
        size_t vertices = 0;
    };
    /* A `length` stretches the model along its x to that many world units.
     * `file` is a game path, or a name under Art/Structures/Cities/. False if missing. */
    bool add(Bake& b, const std::string& file, const std::string& node, float x, float z,
             float rot, float scale, Bake::How how, const TerrainHeight& ground, float length = 0,
             float tall = 0);       /* a height scale of its own; 0 = scale */
    static void upload(Bake& b, CityMesh& m);
    static void destroy(CityMesh& m);

    bool init(ArtDb& art);
    ArtDb* art() const { return mArt; }
    /* How well the plot this far from the city feeds an aqueduct, 0..1
     * (CvPlot::getAqueductSourceWeight). */
    typedef std::function<float(int dx, int dy)> SourceWeight;
    /* The city's mesh, rebuilt when the city or the ground under it changed. */
    const CityMesh* mesh(const CityInfo& c, float wx, float wz, const TerrainHeight& ground,
                         const SourceWeight& source = nullptr);
    /* `depth`: where its see-through pieces come among the map's (mapLayerDepth, map_layers.h). */
    void draw(const CityMesh& m, bgfx::ProgramHandle prog, bgfx::UniformHandle sampler, uint32_t depth = 0);
    void release();

    /* The billboard, painted under the interface. (sx, sy) is where its local
     * origin lands on screen, k the pixels per local unit. */
    struct Colours { float primary[3] = {1, 1, 1}, secondary[3] = {0, 0, 0}; };
    void drawBar(const CityInfo& c, const Colours& col, float sx, float sy, float k);
    /* A name on the map: a strip whose arrow points at (sx, sy). */
    void drawSign(const std::string& text, const float* frame, float sx, float sy, float k);

private:
    struct PMesh {
        std::string texture;          /* absolute path */
        bool  blend = false;
        float alphaRef = 0;
        std::vector<float>    v;      /* x y z  nx ny nz  u v, NIF space */
        std::vector<uint32_t> colour;
        std::vector<uint32_t> idx;
        float height = 0;             /* top minus bottom */
    };
    typedef std::vector<PMesh> Model;
    void addWalls(Bake& b, const CityLayout::Special& s, const std::string& era,
                  const std::vector<CityLayout::Corner>& corners, const TerrainHeight& ground);
    void addAqueduct(Bake& b, const std::vector<CityLayout::Corner>& line, const TerrainHeight& ground);
    const Model* model(const std::string& file, const std::string& node);
    bgfx::TextureHandle texture(const std::string& path);

    ArtDb*     mArt = nullptr;
    CityLayout mLayout;
    std::map<std::string, Model> mModels;                  /* "file::node", lower case */
    std::map<std::string, bool>  mFiles;
    std::map<std::string, bgfx::TextureHandle> mTextures;
    std::map<std::string, std::string> mPictures;          /* game path -> file on disk */
    mutable std::map<std::string, std::pair<int, int>> mSheets;   /* cells across and down */
    std::map<uint64_t, CityMesh> mMeshes;                  /* by plot */
    ImFont* mFont = nullptr;
};

} // namespace cv4engine
