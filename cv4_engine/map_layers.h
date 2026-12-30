// map_layers.h - the layers of the map and how a mod's own plot data is drawn.
//
// docs/MAP_LAYERS.md: everything on a plot belongs to a layer, and the layers form a
// stack. The original's are built in; a mod's own kind of plot data (the plot effects
// of Ashes of Erebus) is one more layer, described in a data file:
//   <mod>/Cv4MapLayers.xml                the mod's own, if it brings one
//   <program>/mods/<mod>/map_layers.xml   ours for that mod
//   <program>/data/map_layers.xml         the original's layers
// read in this order; a layer, or a value of a layer, named in an earlier file is not
// taken from a later one. The host reads the same files for each layer's <Source>.
#pragma once
#include <map>
#include <string>
#include <vector>

namespace cv4engine {

struct LayerValue {
    enum Band { Ground, Standing, Overhead };
    enum Fog  { Visible, Revealed, Always };
    Band band = Standing;
    Fog  fog  = Visible;
    std::string model;          /* a model of its own; else the look of the feature its info names */
    std::string effect;         /* an entry of CIV4EffectInfos.xml */
    float scale  = 1.0f;        /* of `model` */
    float height = 0.5f;        /* plots an overhead value is lifted: above the units */
    std::vector<std::string> hides;      /* lower layers not drawn where this value is */
    /* art="kind:TAG": the look that the tag TAG of the value's own entry names, as a
     * feature, an improvement or an effect. "none": no model at all. */
    std::string artKind = "feature", artTag = "DefaultFeatureGraphics";
    std::string picture;        /* laid flat on the plot's ground */
    bool  tinted = false;       /* tint="r,g,b,a", each 0..1: a colour over the plot's ground, */
    float tint[4] = { 1, 1, 1, 1 };      /* or the colour its picture is multiplied with */
    std::string sound;          /* a 3D sound script, heard near the plot */
    bool onGround() const { return tinted || !picture.empty(); }
    bool hidesLayer(const char* name) const;
};

struct MapLayer {
    std::string name;
    int  order = 0;
    bool source = false;                         /* its values come from the mod's scripts */
    std::string infoXml;                         /* <Source xml="...">: the file with the values' entries */
    bool canSwitch = false;                      /* switch="1": the player can turn it off and on */
    bool hidden = false;                         /* hidden="1": not drawn until it is switched on */
    bool placed = false;                         /* the file that named it said its place (order, after, before) */
    LayerValue all;                              /* <Default> */
    std::map<std::string, LayerValue> values;    /* <Value type="..."> */
    const LayerValue& value(const std::string& type) const;
};

/* The layers for the mod that runs; read again when another mod is chosen. */
const MapLayer* mapLayer(const std::string& name);
/* Is the layer drawn now? False while the player has switched it off (`switch="1"`).
 * Built-in layers ask too. Until the game says otherwise (mapLayerShow) it is the
 * player's last choice: the setting LAYER_<NAME>, 0 or 1, which the host keeps. */
bool mapLayerShown(const std::string& name);
void mapLayerShow(const std::string& name, bool on);
/* Where the see-through things of a layer are drawn among the others of the map: the
 * `depth` of bgfx::submit, lower first (all of the map is one view; within it the solid
 * things come first, then the see-through ones by this number, then as submitted).
 *   ground band    1000 + the layer's place: painted strictly in the order of the stack
 *   standing band  kDrawStanding for all: things with depth, the farthest first
 *   overhead band  kDrawOverhead + the layer's place: after everything that stands
 * A mod layer's standing and overhead values are drawn after the see-through parts of
 * the models too (roads, leaves): effects.cpp gives them the models' place in bgfx's
 * order. In the overhead band a shape that the art itself draws without a depth test
 * (NiZBufferProperty) is drawn so, over whatever is on the plot, as the original does.
 * and what belongs to no layer: borders just under ROUTES, the far view's clouds at
 * kDrawSky, the marks of the interface (selection, health, shadows) at kDrawMarks. */
enum : unsigned { kDrawSky = 15000, kDrawStanding = 20000, kDrawOverhead = 30000, kDrawMarks = 50000 };
unsigned mapLayerDepth(const std::string& name, LayerValue::Band band = LayerValue::Ground);
unsigned mapBorderDepth();
/* A value of the mod's mod.json in that folder (cv4_engine/mods/README.md). */
std::string modQuirk(const std::string& part, const std::string& key, const std::string& otherwise);
/* For tests: with CV4_MAP_LAYERS set (a file read in the place of ours for the mod),
 * reads the files again when that one has changed. Pointers given before are then
 * void: call it where none is held (once a frame, before the layers are asked). */
void mapLayersRefresh();
/* Our folder for the mod that runs ("" if it has none): where everything that is
 * special about one mod is kept. */
std::string modFolder();
/* Set from the command line: the folder, or "-" for none. */
std::string& modFolderGiven();

} // namespace cv4engine
