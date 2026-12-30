// map_layers.cpp - see map_layers.h.
#include "../cv4_ipc/cv4_settings.h"
#include "map_layers.h"
#include "asset_roots.h"
#include "settings.h"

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
    if (n.attribute("picture")) v.picture = n.attribute("picture").as_string();
    if (n.attribute("sound"))   v.sound   = n.attribute("sound").as_string();
    if (n.attribute("art")) {
        const std::string art = n.attribute("art").as_string();
        const size_t colon = art.find(':');
        v.artKind = art.substr(0, colon);
        v.artTag  = colon == std::string::npos ? "" : art.substr(colon + 1);
    }
    if (n.attribute("tint")) {
        const std::vector<std::string> c = words(n.attribute("tint").as_string());
        v.tinted = c.size() >= 3;
        for (size_t i = 0; i < 4; ++i) v.tint[i] = i < c.size() ? std::max(0.0f, std::min(1.0f, (float)atof(c[i].c_str()))) : 1.0f;
    }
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
    /* For tests: another file in the place of ours for the mod. */
    if (const char* other = getenv("CV4_MAP_LAYERS")) files.push_back(other);
    else if (!modFolder().empty()) files.push_back(modFolder() + "/map_layers.xml");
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
            if (it != s.layers.end()) {                      /* an earlier file has it; its place too, if that file said one */
                if (!it->placed && n.attribute("order")) { it->order = n.attribute("order").as_int(0); it->placed = true; }
                continue;
            }
            MapLayer l; l.name = name;
            l.order  = n.attribute("order").as_int(0);
            l.source = (bool)n.child("Source");
            l.infoXml = n.child("Source").attribute("xml").as_string();
            l.canSwitch = n.attribute("switch").as_bool(false);
            l.hidden = n.attribute("hidden").as_bool(false);
            l.placed = n.attribute("order") || n.attribute("after") || n.attribute("before");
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
    for (int pass = 0; pass < 4; ++pass)                     /* again: the other layer may have been moved itself */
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

std::string& modFolderGiven() { static std::string s; return s; }

std::string modFolder()
{
    /* cv4_modhost has found it and says so when it starts us (--quirks). */
    if (!modFolderGiven().empty()) return modFolderGiven() == "-" ? "" : modFolderGiven();
    std::string mod = assetFolders().mod;
    for (char& c : mod) if (c == '\\') c = '/';
    while (!mod.empty() && mod.back() == '/') mod.pop_back();
    const std::string name = mod.substr(mod.find_last_of('/') + 1);
    if (name.empty()) return "";
    for (const std::string& base : { here() + "mods/", here() + "../cv4_engine/mods/" })
        if (isDir(base + name)) return base + name;
    return "";
}

namespace { std::map<std::string, bool>& switchedOff() { static std::map<std::string, bool> m; return m; } }
bool mapLayerShown(const std::string& name)
{
    auto it = switchedOff().find(name);
    if (it == switchedOff().end()) {
        const MapLayer* l = mapLayer(name);                  /* hidden="1": off until the player's setting says on */
        it = switchedOff().emplace(name, setting("LAYER_" + name, l && l->hidden ? 0 : 1) == 0).first;
    }
    return !it->second;
}
void mapLayerShow(const std::string& name, bool on) { switchedOff()[name] = !on; }

void mapLayersRefresh()
{
    static const char* file = getenv("CV4_MAP_LAYERS");
    static time_t stamp = 0;
    static int asked = 0;
    if (!file || ++asked % 60) return;
    struct stat st;
    if (stat(file, &st) != 0 || st.st_mtime == stamp) return;
    if (stamp) { loaded().layers.clear(); fprintf(stderr, "[layers] %s changed: read again\n", file); }
    stamp = st.st_mtime;
}

const MapLayer* mapLayer(const std::string& name)
{
    for (const MapLayer& l : loaded().layers) if (l.name == name) return &l;
    return nullptr;
}

unsigned mapLayerDepth(const std::string& name, LayerValue::Band band)
{
    if (band == LayerValue::Standing) return kDrawStanding;
    const MapLayer* l = mapLayer(name);
    const int place = std::max(-900, std::min(9000, l ? l->order : 0));
    return (unsigned)((band == LayerValue::Overhead ? (int)kDrawOverhead : 1000) + place);
}

unsigned mapBorderDepth()
{
    const MapLayer* routes = mapLayer("ROUTES");
    return routes ? mapLayerDepth("ROUTES") - 1 : 1299;
}

std::string modQuirk(const std::string& part, const std::string& key, const std::string& otherwise)
{
    static cv4cfg::Doc doc;
    static std::string of = "\x01";
    const std::string folder = modFolder();
    if (of != folder) {
        of = folder; doc.sections.clear();
        if (!folder.empty() && cv4cfg::load(folder + "/mod.json", doc) < 0) fprintf(stderr, "[mods] %s/mod.json cannot be read\n", folder.c_str());
    }
    auto s = doc.sections.find(part);
    if (s == doc.sections.end()) return otherwise;
    auto k = s->second.find(key);
    return k == s->second.end() ? otherwise : k->second;
}

} // namespace cv4engine
