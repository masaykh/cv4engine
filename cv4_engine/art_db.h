#pragma once

#include "fpk_archive.h"
#include "effects.h"
#include <string>
#include <vector>
#include <memory>
#include <unordered_map>
#include <map>
#include <functional>

/* Civ4 art-define database: reads CIV4*Infos.xml + CIV4ArtDefines_*.xml from
 * the mod-overlay search roots (mod → BTS → vanilla) and answers "for
 * feature index N, what NIF/KFM/SHADERNIF/fScale do I render?".
 *
 * Reads directly from the installed game, in the same folder order the host
 * uses for the DLL. */

namespace cv4engine {

/* "Art/Units/..." of a path resolve() gave, to ask it for a neighbouring file. */
std::string assetRelative(std::string path);

struct ArtInfo
{
    std::string typeName;          /* e.g. "ART_DEF_FEATURE_FOREST" */
    std::string nif;                /* absolute path; empty if unresolved.
                                     * For terrains this is the <Path> DDS:
                                     * the 4-col × 8-row 128px mask atlas. */
    std::string shaderNif;          /* preferred for rendering (has diffuse) */
    std::string kfm;
    std::string shadowAttachNode;
    float       fScale = 1.0f;
    /* Features with <TileArtType>TILE_ART_TYPE_HALF_TILING (ice): the models are
     * one plot wide and stand on the CORNERS between plots. tiles[mask] lists the
     * game paths to choose from where the plots round a corner that have the
     * feature are `mask`: 1 north-west, 2 north-east, 4 south-east, 8 south-west.
     * `nif` is empty then: no single model in the middle of a plot. */
    std::vector<std::string> tiles[16];
    bool tiled() const { for (const auto& t : tiles) if (!t.empty()) return true; return false; }
    /* Features with <TileArtType>TILE_ART_TYPE_TREES (forest, jungle): built the
     * same way, from models one plot wide that stand on the corners between plots
     * and carry trees only in the quarters named by <Connections>. One entry for
     * each <FeatureVariety>, the masks and game paths as in `tiles`. A plot is
     * filled by the four pieces on its corners; `nif` (the first piece) alone is
     * a quarter of a plot. */
    struct Pieces { std::vector<std::string> of[16]; };
    std::vector<Pieces> trees;
    std::string shadowNif;          /* <ShadowDef>: blob shadow quad (units) */
    float       shadowScale = 1.0f;
    std::string runLoop, runEnd;    /* units: what is heard while they move, and as they stop */
    std::string patrolSound;        /* ... and on an air patrol */

    /* Terrain-only fields. */
    std::string detail;             /* <Detail> DDS — tiled base texture */
    int         layerOrder   = 0;   /* <LayerOrder> — overlay sort key */
    bool        alphaShader  = false; /* <AlphaShader> */
    /* <TextureBlendNN> — NN is 1..15 = 4-bit corner pattern. Value stored
     * is packed `(piece << 2) | rot` where:
     *   piece — atlas piece index 1..32 (0 = no piece)
     *   rot   — 0=0°, 1=90°, 2=180°, 3=270° (counterclockwise)
     * Rotation matters because AoE/BTS only paints a single corner shape
     * in the atlas (e.g. piece 1 has its mask in SE) and rotates it to
     * cover the other corners. Without rotation, single-corner overlays
     * appear in the wrong corner of the intersection-quad.
     * blend[0] unused; blend holds the first variant, variants all of them. */
    uint8_t     blend[16]    = {0};
    std::vector<uint8_t> variants[16];
};

/* Route model entry parsed from CIV4RouteModelInfos.xml. Routes don't use
 * the per-Type ART_DEF lookup that features/bonuses/etc do; instead, each
 * entry describes a NIF for a specific neighbour-connection pattern and a
 * list of valid rotation angles. The render code computes the 8-bit
 * "neighbours-with-same-route" mask per plot, then asks ArtDb to pick a
 * model whose pattern rotates to match. */
struct RouteModel
{
    std::string routeType;        /* e.g. "ROUTE_ROAD" */
    std::string modelFileKey;     /* "A00", "B01", … — diagnostic only */
    std::string nifPath;          /* absolute path (empty = unresolved) */
    /* 8-bit connection mask. Bit 0=N, 1=NE, 2=E, 3=SE, 4=S, 5=SW, 6=W, 7=NW.
     * Parsed from <Connections>, where "-" = 0 and "N NE" = 0x03 etc. */
    uint8_t     connectionMask;
    /* Bitmask of valid rotation angles. Bit 0=0°, 1=90°, 2=180°, 3=270°.
     * Parsed from <Rotations>. */
    uint8_t     rotationsMask;
};

class ArtDb
{
public:
    /* Add asset roots. Search order is registration order; first hit wins.
     * Each root is the directory CONTAINING an `Assets/` subdir (same
     * convention modhost uses). */
    void addSearchRoot(const std::string& path);

    /* The rules' numbering of a kind, asked once by load(): type names by index. An empty
     * answer means the order in the XML files. */
    std::function<std::vector<std::string>(const char* kind)> order;

    /* Read all art-define XMLs from the registered roots. Returns false on
     * fatal parse errors; missing files are tolerated (just leave the
     * corresponding tables empty). */
    bool load();

    /* Lookup by integer index (matches cv4_plot_snap.feature / .bonusType
     * / .terrain). Returns nullptr if no art-info for that index. */
    const ArtInfo* feature(int index)     const;
    const ArtInfo* bonus(int index)       const;
    const ArtInfo* terrain(int index)     const;
    const ArtInfo* improvement(int index) const;
    const ArtInfo* route(int index)       const;
    const ArtInfo* unit(int index)        const;
    /* A unit's own first figure, by UNIT_X. */
    const ArtInfo* unitOfType(const std::string& type);
    /* Any ART_DEF_UNIT_... by tag. Paths are resolved on first use. */
    const ArtInfo* unitArt(const std::string& tag);

    /* A real building as cities show it. Null for types without art. */
    struct BuildingArt {
        std::string nif, lsystem;      /* absolute path; slot tag, LSYSTEM_2x2 */
        float fScale = 1.0f, priority = 0.0f;
        int   order = 0;               /* position in the XML, breaks ties */
    };
    const BuildingArt* building(const std::string& type);

    /* Where the figures of an idle unit stand (CIV4FormationInfos.xml).
     * x, y in half plots from the plot centre, +y north; direction in radians,
     * pi = facing the camera. Falls back to the default formation; empty if
     * the count has no row. */
    struct FormationSlot { float x, y, radius, dir, dirVar; };
    const std::vector<FormationSlot>& idleFormation(const std::string& unitType, int count) const;
    const std::vector<FormationSlot>& battleFormation(const std::string& unitType, int count) const;

    /* The clip a KFM lists for a category (BaseID in Civ4AnimationInfos.xml) and
     * variant, as an absolute path. Falls back like the original: other variants,
     * then the category's DefaultTo. Empty = the art has nothing but its idle. */
    std::string unitClip(const std::string& kfm, int category, int variant);
    /* Improvements and resources number their clips plainly: 0 default, 1 wild,
     * 2 improved but nobody works it, 3 worked. Empty if the KFM has none. */
    enum LandClip { LandWild = 1, LandIdle = 2, LandWorked = 3 };
    std::string landClip(const std::string& kfm, int state);

    /* Diagnostic. */
    size_t featureCount()     const { return mFeatures.size(); }
    size_t bonusCount()       const { return mBonuses.size(); }
    size_t terrainCount()     const { return mTerrains.size(); }
    size_t improvementCount() const { return mImprovements.size(); }
    size_t routeCount()       const { return mRoutes.size(); }

    /* Returns the first existing path among the search roots, with both
     * "<root>/<rel>" and "<root>/Assets/<rel>" tried for each root.
     * Returns empty string if nothing exists. */
    std::string resolve(const std::string& rel, bool archivedOnly = false) const;
    /* An entry of CIV4EffectInfos.xml with its files found; null if unknown. */
    const EffectArt* effect(const std::string& type);
    /* CIV4AttachableInfos.xml: effects a model carries for good. */
    const EffectArt* attachable(const std::string& type);
    /* CIV4PlotEffectInfos.xml (mods that have it): the model of the feature a
     * plot effect is drawn as, by PLOT_EFFECT_X. Null if it has none. */
    const EffectArt* plotEffect(const std::string& type) const;
    /* A map layer's art="kind:TAG" (map_layers.h): what the tag TAG of the entry
     * `type` in the info file `xml` (under Assets/XML) names. kind: "feature" (a
     * FEATURE_X: its model), "improvement" (an IMPROVEMENT_X: its model), "effect"
     * (an EFFECT_X of CIV4EffectInfos.xml). Null if there is no such thing. */
    const EffectArt* layerArt(const std::string& xml, const std::string& type, const std::string& kind, const std::string& tag);
    /* A feature that is played like an effect instead of standing as a model:
     * an animated one whose shapes turn to the camera (storm clouds, mist) or
     * that is nothing but what hangs on it (flames). Null for all others. */
    const EffectArt* featureEffect(int index) const;
    /* A feature shown as one model on its plot (no tile art, not river art): the
     * kind a plot effect's own model takes the place of. */
    bool featureSymbol(int index) const { return index >= 0 && (size_t)index < mFeatureSymbol.size() && mFeatureSymbol[(size_t)index]; }

    /* Bare-filename texture lookup. Matches retail Civ4's behaviour: NIFs
     * reference textures by filename only (e.g. "Trees_1024.dds") and the
     * engine searches across mod / BTS / Warlords / vanilla asset roots plus
     * their FPKs. Index is built once during load(); lookup is O(1).
     * Returns absolute path or empty string. Case-insensitive. */
    /* Several files can share a name. One in the asking model's own folder
     * (`nifPath`, optional) wins, then search-root order; button pictures
     * under Art/Interface are the last resort. */
    /* The base game's own copy, straight from its archives. */
    std::string resolveArchived(const std::string& rel) const { return resolve(rel, true); }
    std::string findTexture(const std::string& filename,
                            const std::string& nifPath = std::string()) const;

    /* Connection-aware route model lookup. Given the plot's route index
     * (cv4_plot_snap.routeType) and an 8-bit mask of which 8 neighbours
     * share the same route, returns the best-matching RouteModel and the
     * rotation (in degrees, 0/90/180/270) at which to render its NIF.
     * `variantSeed` (e.g. plot xy hash) picks among multiple matching
     * variants deterministically so a given plot always gets the same NIF.
     * Returns nullptr if no model matches. */
    const RouteModel* findRouteModel(int routeIdx, uint8_t plotMask,
                                     uint32_t variantSeed,
                                     int& outRotationDeg) const;

private:
    std::map<std::string, EffectArt> mEffects, mAttachables, mPlotEffects;
    std::map<std::string, EffectArt> mFeatureLooks, mImprovementLooks, mLayerArt;     /* by type; by what was asked */
    std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> mLayerXml;   /* file, type, tag */
    std::map<int, EffectArt> mFeatureEffects;
    std::vector<uint8_t> mFeatureSymbol;
    std::map<std::string, bool> mEffectsFound;
    std::string clipNamed(const std::string& kfm, const char* word);

    std::vector<std::string>          mRoots;
    /* Index-keyed tables. The CIV4*Infos.xml order defines the integer
     * indices used in cv4_plot_snap. Missing art-info entries leave the
     * slot at default (empty paths). */
    std::vector<ArtInfo>              mFeatures;
    std::vector<ArtInfo>              mBonuses;
    std::vector<ArtInfo>              mTerrains;
    std::vector<ArtInfo>              mImprovements;
    std::vector<ArtInfo>              mRoutes;
    std::vector<RouteModel>           mRouteModels;
    std::vector<ArtInfo>              mUnits;
    std::unordered_map<std::string, ArtInfo> mUnitArt;      /* by tag; unresolved until used */
    std::unordered_map<std::string, bool>    mUnitArtReady;
    std::unordered_map<std::string, std::string> mUnitFirst;    /* UNIT_X -> its tag */
    std::unordered_map<std::string, BuildingArt> mBuildings;   /* BUILDING_X; filled on first use */
    std::unordered_map<std::string, std::string> mUnitFormation;   /* UNIT_X -> FORMATION_TYPE_Y */
    std::unordered_map<std::string, std::map<int, std::string>> mKfm;   /* path -> event code -> KF path */
    const std::vector<FormationSlot>& formation(const std::string& unitType, const std::string& key) const;
    std::unordered_map<std::string, std::vector<FormationSlot>> mFormations;  /* "TYPE/count" */

    /* Bare-filename → absolute path. Built from a recursive walk of each
     * asset root's Assets/Art/ tree plus FPK entry listings. The first
     * entry registered wins (so mod overrides BTS overrides Warlords
     * overrides vanilla, matching artDb.resolve()). Keys are lowercased. */
    std::unordered_map<std::string, std::vector<std::string>> mTextureIndex;   /* best first */
    void buildTextureIndex();
};

} // namespace cv4engine
