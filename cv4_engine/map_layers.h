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
    bool hidesLayer(const char* name) const;
};

struct MapLayer {
    std::string name;
    int  order = 0;
    bool source = false;                         /* its values come from the mod's scripts */
    LayerValue all;                              /* <Default> */
    std::map<std::string, LayerValue> values;    /* <Value type="..."> */
    const LayerValue& value(const std::string& type) const;
};

/* The layers for the mod that runs; read again when another mod is chosen. */
const MapLayer* mapLayer(const std::string& name);
/* Our folder for the mod that runs ("" if it has none): where everything that is
 * special about one mod is kept. */
std::string modFolder();

} // namespace cv4engine
