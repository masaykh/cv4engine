// map_layers.cpp - see map_layers.h.
#include "map_layers.h"
#include "asset_roots.h"

#include <pugixml.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>

namespace cv4engine {

namespace {

std::string here()
{
    const char* base = SDL_GetBasePath();        /* with its slash at the end */
    return base ? base : "";
}
bool isDir(const std::string& p)  { struct stat st; return stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFDIR); }
bool isFile(const std::string& p) { struct stat st; return stat(p.c_str(), &st) == 0 && !(st.st_mode & S_IFDIR); }

std::vector<std::string> words(const char* s)
{
    std::vector<std::string> out; std::string w;
    for (const char* c = s; ; ++c) {
        if (*c && *c != ' ' && *c != ',' && *c != '|') { w += *c; continue; }
        if (!w.empty()) out.push_back(w);
        w.clear();
        if (!*c) break;
    }
    return out;
}

void readValue(pugi::xml_node n, LayerValue& v)
{
    const std::string band = n.attribute("band").as_string(), fog = n.attribute("fog").as_string();
    if (band == "ground") v.band = LayerValue::Ground;
    else if (band == "standing") v.band = LayerValue::Standing;
    else if (band == "overhead") v.band = LayerValue::Overhead;
    if (fog == "visible") v.fog = LayerValue::Visible;
    else if (fog == "revealed") v.fog = LayerValue::Revealed;
    else if (fog == "always") v.fog = LayerValue::Always;
    if (n.attribute("model"))  v.model  = n.attribute("model").as_string();
    if (n.attribute("effect")) v.effect = n.attribute("effect").as_string();
    if (n.attribute("scale"))  v.scale  = n.attribute("scale").as_float(1.0f);
    if (n.attribute("height")) v.height = n.attribute("height").as_float(0.5f);
    if (n.attribute("hides"))  v.hides  = words(n.attribute("hides").as_string());
}

struct Set {
    std::string mod;                 /* the mod they were read for */
    std::vector<MapLayer> layers;
    struct Waits { std::string layer, other; int by; };
};

Set& loaded()
{
    static Set s;
    const std::string mod = assetFolders().mod;
    if (s.mod == mod && !s.layers.empty()) return s;
    s.mod = mod; s.layers.clear();
    std::vector<std::string> files = { mod + "/Cv4MapLayers.xml" };
    if (!modFolder().empty()) files.push_back(modFolder() + "/map_layers.xml");
    files.push_back(here() + "data/map_layers.xml");
    std::vector<Set::Waits> waits;
    for (const std::string& f : files) {
        if (!isFile(f)) continue;
        pugi::xml_document doc;
        if (!doc.load_file(f.c_str())) { fprintf(stderr, "[layers] cannot read %s\n", f.c_str()); continue; }
        int taken = 0;
        for (pugi::xml_node n : doc.child("MapLayers").children("Layer")) {
            const std::string name = n.attribute("name").as_string();
            if (name.empty()) continue;
            auto it = std::find_if(s.layers.begin(), s.layers.end(), [&](const MapLayer& l) { return l.name == name; });
            if (it != s.layers.end()) continue;              /* an earlier file has it */
            MapLayer l; l.name = name;
            l.order  = n.attribute("order").as_int(0);
            l.source = (bool)n.child("Source");
            if (n.attribute("after"))  waits.push_back({ name, n.attribute("after").as_string(),   50 });
            if (n.attribute("before")) waits.push_back({ name, n.attribute("before").as_string(), -50 });
            if (pugi::xml_node d = n.child("Default")) readValue(d, l.all);
            for (pugi::xml_node v : n.children("Value")) {
                const std::string type = v.attribute("type").as_string();
                if (type.empty()) continue;
                LayerValue one = l.all;                      /* what it does not say is as the default */
                readValue(v, one);
                l.values[type] = one;
            }
            s.layers.push_back(l); ++taken;
        }
        fprintf(stderr, "[layers] %s: %d layer(s)\n", f.c_str(), taken);
    }
    for (const Set::Waits& w : waits)
        for (MapLayer& l : s.layers) if (l.name == w.layer)
            for (const MapLayer& o : s.layers) if (o.name == w.other) l.order = o.order + w.by;
    std::stable_sort(s.layers.begin(), s.layers.end(), [](const MapLayer& a, const MapLayer& b) { return a.order < b.order; });
    return s;
}

} // namespace

bool LayerValue::hidesLayer(const char* name) const
{
    return std::find(hides.begin(), hides.end(), name) != hides.end();
}

const LayerValue& MapLayer::value(const std::string& type) const
{
    auto it = values.find(type);
    return it == values.end() ? all : it->second;
}

std::string modFolder()
{
    std::string mod = assetFolders().mod;
    for (char& c : mod) if (c == '\\') c = '/';
    while (!mod.empty() && mod.back() == '/') mod.pop_back();
    const std::string name = mod.substr(mod.find_last_of('/') + 1);
    if (name.empty()) return "";
    for (const std::string& base : { here() + "mods/", here() + "../mods/" })
        if (isDir(base + name)) return base + name;
    return "";
}

const MapLayer* mapLayer(const std::string& name)
{
    for (const MapLayer& l : loaded().layers) if (l.name == name) return &l;
    return nullptr;
}

} // namespace cv4engine
