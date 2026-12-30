#include "plot_renderer.h"
#include "map_layers.h"
#include "asset_roots.h"
#include "nif_release.h"
#include <niflib.h>
#include <obj/NiAVObject.h>
#include <obj/NiStringExtraData.h>
#include <map>
#include "view_math.h"
#include <algorithm>
#include <chrono>
#include <math.h>
#include <sstream>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bgfx::TextureHandle load_texture_from_file(const char* path, uint32_t* out_w, uint32_t* out_h);

namespace cv4engine {

static constexpr float kUnit = 1.0f / 12.0f;     /* plots per layout unit: PLOT_LAYOUT_SIZE 0.5, root 12x12 */
static constexpr float kWaterBelow = -0.06f;     /* TerrainHeight of a shore */
/* How far fences and houses keep from the middle of a road or river. Estimated. */
static constexpr float kRoadHalf = 0.06f, kRiverHalf = 0.09f;

PlotList parsePlots(const char* text, size_t len)
{
    PlotList out;
    std::istringstream in(std::string(text, len));
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        std::string kind; f >> kind;
        if (kind == "I" || kind == "R") {
            int i; std::string t;
            if (f >> i >> t) (kind == "I" ? out.improvements : out.bonuses)[i] = t;
        } else if (kind == "O") {
            int i; PlotList::Owner o;
            if (f >> i >> o.era >> o.style) out.owners[i] = o;
        } else if (kind == "L") {
            int i; std::string t;
            if (f >> i >> t && i >= 0 && i < 64) out.layer(i).name = t;
        } else if (kind == "T") {
            int i, v; std::string t;
            if (f >> i >> v >> t && i >= 0 && i < 64) out.layer(i).types[v] = t;
        } else if (kind == "V") {
            int i, at, v;
            if (f >> i >> at >> v && i >= 0 && i < 64) out.layer(i).plots.push_back({ at, v });
        } else if (kind == "S") {
            std::string t; int on;
            if (f >> t >> on) out.switches.push_back({ t, on != 0 });
        } else if (kind == "E") {                      /* as written before layers: plot effects alone */
            int i; std::string t;
            if (f >> i >> t) { out.layer(0).name = "PLOT_EFFECTS"; out.layer(0).types[i] = t; }
        } else if (kind == "G") {
            int at;
            if (f >> at) out.enemies.push_back(at);
        } else if (kind == "X") {
            int at, e;
            if (f >> at >> e) { out.layer(0).name = "PLOT_EFFECTS"; out.layer(0).plots.push_back({ at, e }); }
        } else if (kind == "P") {
            PlotList::Plot p; int fl = 0;
            if (!(f >> p.index >> p.improvement >> p.bonus >> p.owner >> fl >> p.yield)) continue;
            p.worked = fl & 1; p.irrigated = fl & 2; p.bonusImproved = fl & 4;
            out.plots.push_back(p);
        }
    }
    return out;
}

bool PlotRenderer::init(CityRenderer& pieces)
{
    mPieces = &pieces;
    for (const std::string& root : defaultAssetRoots()) {
        const std::string p = root + "/Assets/XML/Buildings/CIV4PlotLSystem.xml";
        FILE* f = fopen(p.c_str(), "rb");
        if (!f) continue;
        fclose(f);
        return mLayout.load(p);
    }
    fprintf(stderr, "[plot] CIV4PlotLSystem.xml not found: improvements keep their single model\n");
    return false;
}

void PlotRenderer::update(const std::shared_ptr<const PlotList>& list, const std::vector<cv4_plot_snap>& map,
                          int gridW, int gridH, const TerrainHeight& ground,
                          const std::function<bool(int, int)>& seen, double budgetMs)
{
    mVisible.clear();
    mEffects.clear();
    ArtDb* effectArt = mPieces ? mPieces->art() : nullptr;
    mEffectPlot.assign(map.size(), 0);
    /* The mod's own layers (map_layers.h): each value says in which band it is drawn,
     * with what, under which fog rule, and what it hides on its plot. */
    mSounds.clear();
    mapLayersRefresh();
    std::vector<GroundAt> onGround;
    static const bool told = getenv("CV4_ENGINE_CONTROL") != nullptr;      /* for tests: say what was decided */
    if (list)
        for (const auto& sw : list->switches) {
            if (told && mapLayerShown(sw.first) != sw.second) fprintf(stderr, "[layers] %s switched %s\n", sw.first.c_str(), sw.second ? "on" : "off");
            mapLayerShow(sw.first, sw.second);
        }
    if (list && gridW > 0 && map.size() == (size_t)gridW * gridH) {
        static const MapLayer plain;                     /* a layer no file describes: stands on its plot */
        std::vector<std::pair<int, int>> stack;          /* place in the stack, index in the list: lowest first */
        for (size_t i = 0; i < list->layers.size(); ++i) {
            const MapLayer* rules = mapLayer(list->layers[i].name);
            stack.push_back({ rules ? rules->order : 0, (int)i });
        }
        std::stable_sort(stack.begin(), stack.end());
        for (const auto& place : stack) {
            const PlotList::Layer& layer = list->layers[(size_t)place.second];
            const MapLayer* rules = mapLayer(layer.name);
            if (!rules) rules = &plain;
            if (!mapLayerShown(layer.name)) continue;    /* the player switched it off */
            for (const auto& e : layer.plots) {
                auto it = layer.types.find(e.second);
                if (it == layer.types.end() || e.first < 0 || e.first >= (int)map.size()) continue;
                const LayerValue& how = rules->value(it->second);
                const uint8_t flags = map[(size_t)e.first].flags;
                const bool inSight = (flags & 1) != 0, known = (flags & 3) != 0;
                if (how.fog == LayerValue::Visible && !inSight) continue;
                if (how.fog == LayerValue::Revealed && !known) continue;
                /* In the ground band a value with a picture or a colour is only that. */
                const bool flat = how.band == LayerValue::Ground && how.onGround();
                const EffectArt* art = nullptr;
                if (flat || !effectArt || how.artKind == "none") {}
                else if (!how.effect.empty()) art = effectArt->effect(how.effect);
                else if (!how.model.empty()) {
                    const std::string key = how.model + "|" + std::to_string(how.scale);
                    auto made = mLayerArt.find(key);
                    if (made == mLayerArt.end()) {
                        EffectArt a; a.nif = effectArt->resolve(how.model); a.scale = how.scale;
                        made = mLayerArt.emplace(key, a).first;
                    }
                    if (!made->second.nif.empty()) art = &made->second;
                }
                else if (rules->infoXml.empty() && how.artKind == "feature" && how.artTag == "DefaultFeatureGraphics")
                    art = effectArt->plotEffect(it->second);                     /* the feature its info names */
                else art = effectArt->layerArt(rules->infoXml.empty() ? "Terrain/CIV4PlotEffectInfos.xml" : rules->infoXml,
                                               it->second, how.artKind, how.artTag);
                if (!art && !how.onGround() && how.sound.empty()) continue;
                if (how.hidesLayer("FEATURES") && (art || how.onGround())) mEffectPlot[(size_t)e.first] = 1;
                const int x = e.first % gridW, y = e.first / gridW;
                const bool shown = known ? seen(x, y) : (inView && inView(x, y));
                if (art && shown) mEffects.push_back({ e.first, -0.5f * gridW + x + 0.5f, -0.5f * gridH + y + 0.5f, &it->second, art,
                                                       !inSight, (int)how.band, how.band == LayerValue::Overhead ? how.height : 0.0f,
                                                       mapLayerDepth(layer.name, how.band) });
                if (how.onGround()) onGround.push_back({ e.first, place.second, e.second, &how, !known, mapLayerDepth(layer.name) });
                if (!how.sound.empty()) mSounds.push_back({ &how.sound, x, y });
                if (told) {
                    static std::map<std::pair<int, int>, std::string> said;
                    char b[900];
                    const char* nif = !art ? "-" : art->nif.size() > 60 ? art->nif.c_str() + art->nif.size() - 60 : art->nif.c_str();
                    int n = snprintf(b, sizeof b, "%s %s band %d lift %.2f fog %d hides-features %d art %s", layer.name.c_str(), it->second.c_str(),
                             (int)how.band, how.band == LayerValue::Overhead ? how.height : 0.0f, (int)how.fog,
                             how.hidesLayer("FEATURES") ? 1 : 0, nif);
                    if (!how.picture.empty() && n < (int)sizeof b) n += snprintf(b + n, sizeof b - n, " picture %s", how.picture.c_str());
                    if (how.tinted && n < (int)sizeof b) n += snprintf(b + n, sizeof b - n, " tint %.2f,%.2f,%.2f,%.2f", how.tint[0], how.tint[1], how.tint[2], how.tint[3]);
                    if (!how.sound.empty() && n < (int)sizeof b) n += snprintf(b + n, sizeof b - n, " sound %s", how.sound.c_str());
                    if (!known && n < (int)sizeof b) n += snprintf(b + n, sizeof b - n, " not-revealed");
                    std::string& last = said[{ place.second, e.first }];
                    if (last != b) { last = b; fprintf(stderr, "[layers] plot %d,%d: %s\n", x, y, b); }
                }
            }
        }
    }
    buildGround(onGround, gridW, gridH, ground);
    /* Features that are played, not built: storm clouds, mists, flames. */
    if (!mPlayedKnown && mPieces && mPieces->art()) {
        mPlayedKnown = true;
        ArtDb* art = mPieces->art();
        for (size_t i = 0; i < art->featureCount(); ++i) {
            mPlayed.push_back(art->featureEffect((int)i));
            mAnyPlayed |= mPlayed.back() != nullptr;
        }
    }
    if (mAnyPlayed && gridW > 0 && map.size() == (size_t)gridW * gridH)
        for (size_t i = 0; i < map.size(); ++i) {
            const uint8_t f = map[i].feature;
            if (f >= mPlayed.size() || !mPlayed[f] || mEffectPlot[i]) continue;
            const int x = (int)i % gridW, y = (int)i / gridW;
            if (seen(x, y)) mEffects.push_back({ (int)i, -0.5f * gridW + x + 0.5f, -0.5f * gridH + y + 0.5f, nullptr, mPlayed[f],
                                                 !(map[i].flags & 1) });
        }
    mEnemies.clear();
    if (list && gridW > 0 && map.size() == (size_t)gridW * gridH)
        for (int at : list->enemies) {
            if (at < 0 || at >= (int)map.size()) continue;
            const int x = at % gridW, y = at / gridW;
            if (seen(x, y)) mEnemies.push_back({ at, -0.5f * gridW + x + 0.5f, -0.5f * gridH + y + 0.5f, nullptr });
        }
    mEffectList = list;
    updateTiles(map, gridW, gridH, ground, seen);
    if (!list || !mLayout.loaded() || gridW <= 0 || map.size() != (size_t)gridW * gridH) return;
    ++mFrame;
    const int chunksX = (gridW + kChunk - 1) / kChunk;
    if (list != mList || mShown.size() != map.size()) {
        if (mShown.size() != map.size()) { release(); mShown.assign(map.size(), 0); }
        mList = list;
        for (auto& kv : mChunks) { kv.second.members.clear(); kv.second.age = 0; }
        std::vector<uint8_t> listed(map.size(), 0);
        for (size_t i = 0; i < list->plots.size(); ++i) {
            const int at = list->plots[i].index;
            if (at < 0 || at >= (int)map.size()) continue;
            listed[(size_t)at] = 1;
            mChunks[at / gridW / kChunk * chunksX + at % gridW / kChunk].members.push_back((int)i);
        }
        for (size_t i = 0; i < listed.size(); ++i) if (!listed[i]) mShown[i] = 0;
    }
    const auto t0 = std::chrono::steady_clock::now();
    for (auto& kv : mChunks) {
        Chunk& c = kv.second;
        bool any = false;
        for (int i : c.members) {
            const int at = mList->plots[(size_t)i].index;
            if (seen(at % gridW, at / gridW)) { any = true; break; }
        }
        if (!any) continue;
        /* Look for changes when a list arrives, and now and then for the ground. */
        if (c.age == 0 || (mFrame + kv.first) % 16 == 0) {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (ms <= budgetMs) { build(c, *mList, map, gridW, gridH, ground); c.age = 1; }
        }
        mVisible.push_back(&c);
    }
}

void PlotRenderer::updateTiles(const std::vector<cv4_plot_snap>& map, int gridW, int gridH,
                               const TerrainHeight& ground, const std::function<bool(int, int)>& seen)
{
    ArtDb* art = mPieces ? mPieces->art() : nullptr;
    if (!art || gridW <= 0 || gridH <= 0 || map.size() != (size_t)gridW * gridH) return;
    if (mTiling.empty()) {
        mTiling.assign(std::max<size_t>(1, art->featureCount()), 0);
        for (size_t i = 0; i < art->featureCount(); ++i)
            if (const ArtInfo* f = art->feature((int)i)) if (f->tiled()) { mTiling[i] = 1; mAnyTiling = true; }
    }
    if (!mAnyTiling) return;
    ++mTileFrame;
    if (mTileMap != map.size()) {
        for (auto& kv : mTileChunks) CityRenderer::destroy(kv.second.mesh);
        mTileChunks.clear();
        mTileMap = map.size();
    }
    auto tiles = [&](int x, int y) -> int {         /* the tiling feature of a plot, or -1 */
        if (x < 0 || y < 0 || x >= gridW || y >= gridH) return -1;
        const uint8_t f = map[(size_t)y * gridW + x].feature;
        return f < mTiling.size() && mTiling[f] ? (int)f : -1;
    };
    /* A plot's feature reaches the chunks of its four corners. */
    const int across = gridW / kTileChunk + 1;
    std::vector<int> wanted;
    for (int y = 0; y < gridH; ++y)
        for (int x = 0; x < gridW; ++x) {
            if (tiles(x, y) < 0 || !seen(x, y)) continue;
            for (int k = 0; k < 4; ++k) {
                const int id = (y + (k >> 1)) / kTileChunk * across + (x + (k & 1)) / kTileChunk;
                if (std::find(wanted.begin(), wanted.end(), id) == wanted.end()) wanted.push_back(id);
            }
        }
    for (int id : wanted) {
        Chunk& c = mTileChunks[id];
        if (c.age == 0 || (mTileFrame + id) % 16 == 0) {
            /* Corner (cx, cy) is the south-west corner of plot (cx, cy). */
            struct Piece { int cx, cy, feature, mask; };
            std::vector<Piece> pieces;
            const int x0 = id % across * kTileChunk, y0 = id / across * kTileChunk;
            for (int cy = y0; cy < y0 + kTileChunk && cy <= gridH; ++cy)
                for (int cx = x0; cx < x0 + kTileChunk && cx <= gridW; ++cx) {
                    const int round[4] = { tiles(cx - 1, cy), tiles(cx, cy), tiles(cx, cy - 1), tiles(cx - 1, cy - 1) };   /* NW NE SE SW */
                    for (int a = 0; a < 4; ++a) {
                        if (round[a] < 0) continue;
                        bool first = true;
                        for (int b = 0; b < a; ++b) first &= round[b] != round[a];
                        if (!first) continue;
                        int mask = 0;
                        for (int b = 0; b < 4; ++b) if (round[b] == round[a]) mask |= 1 << b;
                        pieces.push_back({ cx, cy, round[a], mask });
                    }
                }
            std::string key((const char*)pieces.data(), pieces.size() * sizeof(Piece));
            if (c.age == 0 || key != c.key) {
                c.key = key; c.age = 1;
                CityRenderer::Bake bake;
                for (const Piece& p : pieces) {
                    const ArtInfo* f = art->feature(p.feature);
                    const std::vector<std::string>& files = f->tiles[p.mask];
                    if (files.empty()) continue;
                    const uint32_t pick = 2654435761u * (uint32_t)(p.cy * (gridW + 1) + p.cx + 1) >> 16;
                    mPieces->add(bake, files[pick % files.size()], "", -0.5f * gridW + p.cx, -0.5f * gridH + p.cy,
                                 0.0f, f->fScale / kUnitsPerPlot, CityRenderer::Bake::Afloat, ground);
                }
                CityRenderer::upload(bake, c.mesh);
            }
        }
        mVisible.push_back(&c);
    }
}

const std::vector<PlotRenderer::TreePiece>& PlotRenderer::treePieces(const ArtDb& art, const std::vector<cv4_plot_snap>& map,
                                                                     int gridW, int gridH,
                                                                     const std::function<bool(const cv4_plot_snap&)>& shown)
{
    if (gridW <= 0 || gridH <= 0 || map.size() != (size_t)gridW * gridH) { mTrees.clear(); mTreeKey.clear(); return mTrees; }
    /* A plot's kind of trees: feature and variety (cv4_plot_snap.flags bits 4-7),
     * 0 for none. Only features of at most 15 kinds fit a byte with the variety. */
    std::vector<uint8_t> key(map.size(), 0);
    std::vector<int16_t> kinds;                       /* by feature: its varieties, 0 = not of trees */
    for (size_t i = 0; i < map.size(); ++i) {
        const uint8_t f = map[i].feature;
        if (f == 255) continue;
        if (f >= kinds.size()) kinds.resize((size_t)f + 1, -1);
        if (kinds[f] < 0) { const ArtInfo* a = art.feature(f); kinds[f] = a ? (int16_t)a->trees.size() : 0; }
        if (kinds[f] <= 0 || !shown(map[i])) continue;
        key[i] = (uint8_t)(1 + std::min<int>(map[i].flags >> 4, kinds[f] - 1));
    }
    /* The feature is part of the kind: two features never share a piece. */
    std::vector<uint8_t> full(map.size() * 2);
    for (size_t i = 0; i < map.size(); ++i) { full[2 * i] = key[i]; full[2 * i + 1] = key[i] ? map[i].feature : 0; }
    if (&art == mTreeArt && gridW == mTreeW && full == mTreeKey) return mTrees;
    mTreeArt = &art; mTreeW = gridW; mTreeKey.swap(full);
    mTrees.clear();
    auto at = [&](int x, int y) -> int {              /* plot index with trees, or -1 */
        if (x < 0 || y < 0 || x >= gridW || y >= gridH) return -1;
        const int i = y * gridW + x;
        return key[(size_t)i] ? i : -1;
    };
    auto same = [&](int a, int b) { return map[(size_t)a].feature == map[(size_t)b].feature && key[(size_t)a] == key[(size_t)b]; };
    for (int cy = 0; cy <= gridH; ++cy)
        for (int cx = 0; cx <= gridW; ++cx) {
            const int round[4] = { at(cx - 1, cy), at(cx, cy), at(cx, cy - 1), at(cx - 1, cy - 1) };   /* NW NE SE SW */
            for (int a = 0; a < 4; ++a) {
                if (round[a] < 0) continue;
                bool first = true;
                for (int b = 0; b < a; ++b) first &= round[b] < 0 || !same(round[a], round[b]);
                if (!first) continue;
                TreePiece p{};
                p.cx = cx; p.cy = cy; p.feature = map[(size_t)round[a]].feature;
                for (int b = 0; b < 4; ++b)
                    if (round[b] >= 0 && same(round[a], round[b])) { p.mask |= 1 << b; p.plots[p.count++] = round[b]; }
                const ArtInfo* f = art.feature(p.feature);
                const std::vector<std::string>& files = f->trees[(size_t)key[(size_t)round[a]] - 1].of[p.mask];
                if (files.empty()) continue;
                const uint32_t pick = 2654435761u * (uint32_t)(cy * (gridW + 1) + cx + 1) >> 16;
                p.file = &files[pick % files.size()];
                p.scale = f->fScale > 0 ? f->fScale : 1.0f;
                mTrees.push_back(p);
            }
        }
    return mTrees;
}

void PlotRenderer::build(Chunk& c, const PlotList& list, const std::vector<cv4_plot_snap>& map,
                         int gridW, int gridH, const TerrainHeight& ground)
{
    static const int dirX[8] = {0, 1, 1, 1, 0, -1, -1, -1}, dirY[8] = {1, 1, 0, -1, -1, -1, 0, 1};
    struct Site { const PlotList::Plot* p; float wx, wz; uint8_t roads, rivers; };
    std::vector<Site> sites;
    std::string key;
    auto put = [&](const void* p, size_t n) { key.append((const char*)p, n); };
    static const PlotList::Owner nobody{ "ERA_ANCIENT", "" };
    auto ownerOf = [&](int o) -> const PlotList::Owner& {
        auto it = list.owners.find(o);
        if (it == list.owners.end()) it = list.owners.find(-1);
        return it == list.owners.end() ? nobody : it->second;
    };
    for (int m : c.members) {
        Site s;
        s.p = &list.plots[(size_t)m];
        const int x = s.p->index % gridW, y = s.p->index / gridW;
        s.wx = -0.5f * gridW + x + 0.5f; s.wz = -0.5f * gridH + y + 0.5f;
        const cv4_plot_snap& me = map[(size_t)s.p->index];
        s.roads = s.rivers = 0;
        if (me.routeType >= 0)
            for (int d = 0; d < 8; ++d) {
                const int nx = x + dirX[d], ny = y + dirY[d];
                if (nx >= 0 && ny >= 0 && nx < gridW && ny < gridH
                    && map[(size_t)ny * gridW + nx].routeType >= 0) s.roads |= 1 << d;
            }
        /* A plot carries the river on its own south and east edge. */
        if (me.flags & 0x04) s.rivers |= 1;
        if (me.flags & 0x08) s.rivers |= 2;
        if (y + 1 < gridH && (map[(size_t)(y + 1) * gridW + x].flags & 0x04)) s.rivers |= 4;
        if (x > 0 && (map[(size_t)y * gridW + x - 1].flags & 0x08)) s.rivers |= 8;
        const PlotList::Owner& o = ownerOf(s.p->owner);
        put(&s.p->index, sizeof(int) * 3); put(&s.p->yield, sizeof(int));
        const uint8_t b[5] = { s.p->worked, s.p->irrigated, s.p->bonusImproved, s.roads, s.rivers };
        put(b, 5);
        key += o.era; key += o.style;
        for (int i = 0; i < 9; ++i) {
            const float h = ground.at(s.wx + 0.35f * (i % 3 - 1), s.wz + 0.35f * (i / 3 - 1));
            put(&h, sizeof h);
        }
        sites.push_back(s);
    }
    if (key == c.key) return;
    c.key = key;
    c.goals.clear();
    CityRenderer::Bake bake;
    for (const Site& s : sites) {
        const PlotList::Plot& p = *s.p;
        const PlotList::Owner& o = ownerOf(p.owner);
        CityLayout::PlotRequest rq;
        rq.era = o.era; rq.style = o.style;
        auto name = [](const std::map<int, std::string>& t, int i, const char* none) {
            auto it = t.find(i); return it == t.end() ? std::string(none) : it->second; };
        rq.improvement = name(list.improvements, p.improvement, "NO_IMPROVEMENT");
        rq.bonus       = name(list.bonuses, p.bonus, "NO_BONUS");
        rq.worked = p.worked; rq.irrigated = p.irrigated; rq.bonusImproved = p.bonusImproved;
        rq.yield = p.yield;
        rq.seed = 2654435761u * (unsigned)(p.index + 1);
        /* The layout asks before its twist is known; every fill uses -45 degrees,
         * and the few that do not have nothing to turn. */
        const float tw = -45.0f * kPi / 180.0f, ct = cosf(tw), st = sinf(tw);
        rq.blocked = [&](float x, float y) {
            return ground.at(s.wx + (x * ct - y * st) * kUnit, s.wz + (x * st + y * ct) * kUnit) < kWaterBelow; };
        rq.region = [&](float x, float y) {
            const float px = (x * ct - y * st) * kUnit, pz = (x * st + y * ct) * kUnit;
            for (int d = 0; d < 8; ++d) if (s.roads >> d & 1) {
                /* Distance to the half road from the centre towards that neighbour. */
                const float len2 = (float)(dirX[d] * dirX[d] + dirY[d] * dirY[d]);
                const float t = std::max(0.0f, std::min(0.5f, (px * dirX[d] + pz * dirY[d]) / len2));
                const float ex = px - t * dirX[d], ez = pz - t * dirY[d];
                if (ex * ex + ez * ez < kRoadHalf * kRoadHalf) return true;
            }
            return ((s.rivers & 1) && pz < -0.5f + kRiverHalf) || ((s.rivers & 2) && px > 0.5f - kRiverHalf)
                || ((s.rivers & 4) && pz > 0.5f - kRiverHalf) || ((s.rivers & 8) && px < -0.5f + kRiverHalf);
        };
        const CityLayout::PlotResult r = mLayout.buildPlot(rq);
        mShown[(size_t)p.index] = (uint8_t)((r.hasImprovement ? 1 : 0) | (r.hasBonus ? 2 : 0));
        const float a = r.twist * kPi / 180.0f, ca = cosf(a), sa = sinf(a);
        for (const CityLayout::Piece& q : r.pieces) {
            const float x = s.wx + (q.x * ca - q.y * sa) * kUnit, z = s.wz + (q.x * sa + q.y * ca) * kUnit;
            if (q.kind == CityLayout::Piece::Goal
                || (!q.kfm.empty() && q.node.empty() && moves && moves(q.file, q.kfm, q.play))) {
                c.goals.push_back({ q.file, q.kfm, p.index, p.improvement, p.bonus, q.wild, q.play, x, z, q.rot + r.twist, q.scale });
                continue;
            }
            mPieces->add(bake, q.file, q.node, x, z, q.rot + r.twist, q.scale / kUnitsPerPlot,
                         q.flat && !q.upright ? CityRenderer::Bake::Flat
                         : q.upright ? CityRenderer::Bake::Upright : CityRenderer::Bake::Bend, ground);
        }
    }
    CityRenderer::upload(bake, c.mesh);
}

/* What a model carries for good: the "ATTACH:<node>:<ATTACHABLE_X>" lines in its
 * properties, with the node's place in the art's own units. A plot effect's
 * model may be nothing else (the flames). */
namespace {
struct Hung { std::string type; float x, y, z; };
const std::vector<Hung>& hungOn(const std::string& nif)
{
    using namespace Niflib;
    static std::map<std::string, std::vector<Hung>> known;
    auto it = known.find(nif);
    if (it != known.end()) return it->second;
    std::vector<Hung>& out = known[nif];
    try {
        std::vector<NiObjectRef> blocks = ReadNifList(nif);
        const NifRelease release(blocks);
        for (const NiObjectRef& o : blocks) {
            NiStringExtraDataRef x = DynamicCast<NiStringExtraData>(o);
            if (!x) continue;
            std::istringstream lines(x->GetData());
            for (std::string s; std::getline(lines, s); ) {
                while (!s.empty() && (unsigned char)s.back() <= ' ') s.pop_back();
                const size_t b = s.compare(0, 7, "ATTACH:") == 0 ? s.find(':', 7) : std::string::npos;
                if (b == std::string::npos) continue;
                const std::string node = s.substr(7, b - 7);
                Hung h{ s.substr(b + 1), 0, 0, 0 };
                for (const NiObjectRef& q : blocks) {
                    NiAVObjectRef av = DynamicCast<NiAVObject>(q);
                    if (!av || av->GetName() != node) continue;
                    const Vector3 p = av->GetWorldTransform().GetTranslation();
                    h.x = p.x; h.y = p.y; h.z = p.z;
                    break;
                }
                out.push_back(h);
            }
        }
    } catch (const std::exception& e) { fprintf(stderr, "[plot] %s: %s\n", nif.c_str(), e.what()); }
    return out;
}
}

void PlotRenderer::holdEffects(Effects& fx, ArtDb& art, const TerrainHeight& ground)
{
    /* The original's mark under an enemy on the player's land: two red crescents
     * turning on the ground (the EXE plays EFFECT_ENEMY_GLOW_UNIT on the unit). */
    if (!mEnemies.empty())
        if (const EffectArt* glow = art.effect("EFFECT_ENEMY_GLOW_UNIT")) {
            static EffectArt onLand, onWater;
            if (onLand.nif != glow->nif) { onLand = onWater = *glow; onLand.drape = true; }
            for (const EffectAt& e : mEnemies) {
                const bool wet = ground.ground(e.x, e.z) < TerrainHeight::kWater;
                EffectPlace at;
                at.x = e.x; at.z = e.z; at.y = ground.at(e.x, e.z);
                fx.hold((wet ? "enemysea" : "enemy") + std::to_string(e.plot), wet ? onWater : onLand, at);
            }
        }
    for (const EffectAt& e : mEffects) {
        const EffectArt* a = e.art ? e.art : art.plotEffect(*e.type);
        if (!a) continue;
        EffectPlace at;
        at.x = e.x; at.z = e.z;
        at.y = ground.at(e.x, e.z) + e.lift;              /* over water: on its surface; overhead: above the units */
        at.layer = e.depth;                               /* its layer's place among the map's see-through things */
        /* On land its shapes follow the ground: the mist's sheets lie exactly on it.
         * A cloud's soft shadow is part of these models (the original lays it on the
         * ground; picture 2 of issue 24 shows it on the water under the cloud). */
        static std::map<const EffectArt*, EffectArt> draped, afloat;
        /* What is lifted over the units keeps its own shape; the rest lies on the land. */
        const bool wet = ground.ground(e.x, e.z) < TerrainHeight::kWater || (e.band == LayerValue::Overhead && e.lift > 0.0f);
        {
            std::map<const EffectArt*, EffectArt>& copies = wet ? afloat : draped;
            auto it = copies.find(a);
            if (it == copies.end() || it->second.nif != a->nif) { EffectArt d = *a; d.drape = !wet; d.shadows = true; it = copies.insert_or_assign(a, d).first; }
            a = &it->second;
        }
        const float light = e.unseen ? unseenLight : 1.0f;
        const std::string key = (wet ? "plotfxsea" : "plotfx") + std::to_string(e.plot) + (e.type ? *e.type : std::string("feature"));
        fx.hold(key, *a, at, nullptr, light);
        const std::vector<Hung>& hung = hungOn(a->nif);
        for (size_t i = 0; i < hung.size(); ++i) {
            const EffectArt* b = art.attachable(hung[i].type);
            if (!b) continue;
            const float k = a->scale / kUnitsPerPlot;
            EffectPlace p = at;
            p.x += hung[i].x * k; p.z += hung[i].y * k; p.y += hung[i].z * k;
            for (int r = 0; r < 3; ++r) p.axis[r][r] = a->scale;      /* the model's size carries over */
            fx.hold(key + "#" + std::to_string(i), *b, p, nullptr, light);
        }
    }
}

/* The ground band. The mesh uses the terrain's own lattice, so that a picture lies
 * on the land exactly; its corners are the plot's. A colour without a picture fades
 * out towards a neighbour that does not have the same value. */
void PlotRenderer::buildGround(const std::vector<GroundAt>& items, int gridW, int gridH, const TerrainHeight& ground)
{
    std::string key;
    auto put = [&](const void* p, size_t n) { key.append((const char*)p, n); };
    for (const GroundAt& g : items) {
        put(&g.plot, sizeof(int) * 3); put(&g.how, sizeof g.how); put(&g.bare, 1);
        const float x = -0.5f * gridW + g.plot % gridW + 0.5f, z = -0.5f * gridH + g.plot / gridW + 0.5f;
        for (int i = 0; i < 5; ++i) {
            const float h = ground.at(x + (i == 1 ? -0.45f : i == 2 ? 0.45f : 0.0f), z + (i == 3 ? -0.45f : i == 4 ? 0.45f : 0.0f));
            put(&h, sizeof h);
        }
    }
    if (key == mGroundKey) return;
    mGroundKey = key;
    if (bgfx::isValid(mGroundVb)) bgfx::destroy(mGroundVb);
    if (bgfx::isValid(mGroundIb)) bgfx::destroy(mGroundIb);
    mGroundVb = BGFX_INVALID_HANDLE; mGroundIb = BGFX_INVALID_HANDLE;
    mGroundRanges.clear();
    if (items.empty() || gridW <= 0) return;
    std::map<std::pair<int, int>, std::vector<uint8_t>> has;          /* layer, value -> by plot */
    for (const GroundAt& g : items) {
        std::vector<uint8_t>& h = has[{ g.layer, g.value }];
        if (h.empty()) h.assign((size_t)gridW * gridH, 0);
        h[(size_t)g.plot] = 1;
    }
    std::vector<CityRenderer::Bake::V> vs; std::vector<uint32_t> is;
    const int n = std::max(1, ground.sub());
    for (const GroundAt& g : items) {
        const LayerValue& how = *g.how;
        std::string file;
        if (!how.picture.empty()) {
            auto it = mPictures.find(how.picture);
            if (it == mPictures.end()) {
                it = mPictures.emplace(how.picture, mPieces && mPieces->art() ? mPieces->art()->resolve(how.picture) : std::string()).first;
                if (it->second.empty()) fprintf(stderr, "[layers] no picture %s\n", how.picture.c_str());
            }
            file = it->second;
            if (file.empty() && !how.tinted) continue;
        }
        const int px = g.plot % gridW, py = g.plot / gridW;
        const float x0 = -0.5f * gridW + px, z0 = -0.5f * gridH + py;
        const std::vector<uint8_t>& mine = has[{ g.layer, g.value }];
        auto same = [&](int dx, int dy) {
            const int x = px + dx, y = py + dy;
            return x >= 0 && y >= 0 && x < gridW && y < gridH && mine[(size_t)y * gridW + x] != 0;
        };
        const bool soft = file.empty();
        const uint32_t base = (uint32_t)vs.size(), first = (uint32_t)is.size();
        for (int j = 0; j <= n; ++j)
            for (int i = 0; i <= n; ++i) {
                float a = how.tint[3];
                if (soft) {
                    const int dx = i == 0 ? -1 : i == n ? 1 : 0, dy = j == 0 ? -1 : j == n ? 1 : 0;
                    if ((dx && !same(dx, 0)) || (dy && !same(0, dy)) || (dx && dy && !same(dx, dy))) a = 0;
                }
                CityRenderer::Bake::V v;
                v.x = x0 + (float)i / n; v.z = z0 + (float)j / n; v.y = ground.at(v.x, v.z);
                v.nx = 0; v.ny = 1; v.nz = 0;
                auto byte = [](float f) { return (uint32_t)(std::max(0.0f, std::min(1.0f, f)) * 255.0f + 0.5f); };
                v.abgr = byte(a) << 24 | byte(how.tint[2]) << 16 | byte(how.tint[1]) << 8 | byte(how.tint[0]);
                v.u = (float)i / n; v.v = 1.0f - (float)j / n;          /* the picture's top is north */
                vs.push_back(v);
            }
        for (int j = 0; j < n; ++j)
            for (int i = 0; i < n; ++i) {
                const uint32_t a = base + (uint32_t)(j * (n + 1) + i), b = a + 1, c = a + (uint32_t)(n + 1) + 1, d = a + (uint32_t)(n + 1);
                for (uint32_t k : { a, b, c, a, c, d }) is.push_back(k);       /* the terrain's own diagonal */
            }
        if (!mGroundRanges.empty() && mGroundRanges.back().texture == file && mGroundRanges.back().bare == g.bare && mGroundRanges.back().depth == g.depth)
            mGroundRanges.back().count += (uint32_t)is.size() - first;
        else mGroundRanges.push_back({ file, g.bare, first, (uint32_t)is.size() - first, g.depth });
    }
    if (is.empty()) return;
    mGroundVb = bgfx::createVertexBuffer(bgfx::copy(vs.data(), (uint32_t)(vs.size() * sizeof(CityRenderer::Bake::V))), NifModel::vertexLayout());
    mGroundIb = bgfx::createIndexBuffer(bgfx::copy(is.data(), (uint32_t)(is.size() * 4)), BGFX_BUFFER_INDEX32);
}

void PlotRenderer::drawGround(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler)
{
    if (!bgfx::isValid(mGroundVb) || !bgfx::isValid(prog)) return;
    for (const GroundRange& r : mGroundRanges) {
        bgfx::TextureHandle t = BGFX_INVALID_HANDLE;
        if (r.texture.empty()) {
            if (!bgfx::isValid(mWhite)) {
                static const uint32_t white = 0xffffffffu;
                mWhite = bgfx::createTexture2D(1, 1, false, 1, bgfx::TextureFormat::BGRA8, 0, bgfx::copy(&white, 4));
            }
            t = mWhite;
        } else {
            auto it = mGroundTextures.find(r.texture);
            if (it == mGroundTextures.end()) {
                uint32_t w = 0, h = 0;
                it = mGroundTextures.emplace(r.texture, load_texture_from_file(r.texture.c_str(), &w, &h)).first;
            }
            t = it->second;
        }
        if (!bgfx::isValid(t)) continue;
        bgfx::setVertexBuffer(0, mGroundVb);
        bgfx::setIndexBuffer(mGroundIb, r.first, r.count);
        bgfx::setTexture(0, sampler, t, BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
        bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_DEPTH_TEST_LESS | BGFX_STATE_MSAA
                       | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_SRC_ALPHA, BGFX_STATE_BLEND_INV_SRC_ALPHA));
        NifModel::Ground g;
        g.pull = 0.03f;                           /* as a city's paving: just over the land */
        g.light = NifModel::LightNone;            /* the colours are the file's */
        g.fog = !r.bare;                          /* fog="always" on a plot never seen: the map's black would hide it */
        NifModel::bindGround(g);
        bgfx::submit(0, prog, r.depth);                 /* its layer's place among the ground pictures (map_layers.h) */
    }
}

void PlotRenderer::destroyGround()
{
    if (bgfx::isValid(mGroundVb)) bgfx::destroy(mGroundVb);
    if (bgfx::isValid(mGroundIb)) bgfx::destroy(mGroundIb);
    mGroundVb = BGFX_INVALID_HANDLE; mGroundIb = BGFX_INVALID_HANDLE;
    for (auto& kv : mGroundTextures) if (bgfx::isValid(kv.second)) bgfx::destroy(kv.second);
    if (bgfx::isValid(mWhite)) bgfx::destroy(mWhite);
    mWhite = BGFX_INVALID_HANDLE;
    mGroundTextures.clear(); mGroundRanges.clear(); mGroundKey.clear(); mSounds.clear();
}

std::vector<PlotRenderer::Sound> PlotRenderer::sounds(float cx, float cy, float reach) const
{
    std::vector<Sound> out;
    for (const SoundAt& s : mSounds) {
        const float dist = hypotf(s.x + 0.5f - cx, s.y + 0.5f - cy) / reach;
        if (dist >= 1.0f) continue;
        auto it = std::find_if(out.begin(), out.end(), [&](const Sound& o) { return o.script == *s.script; });
        if (it == out.end()) out.push_back({ *s.script, s.x + 0.5f, s.y + 0.5f, dist });
        else if (dist < it->dist) { it->x = s.x + 0.5f; it->y = s.y + 0.5f; it->dist = dist; }
    }
    static const bool told = getenv("CV4_ENGINE_CONTROL") != nullptr;
    if (told) {
        static std::string said;
        std::string now;
        for (const Sound& o : out) now += " " + o.script + " from plot " + std::to_string((int)o.x) + "," + std::to_string((int)o.y);
        if (now != said) { said = now; fprintf(stderr, "[layers] sounds heard:%s\n", now.empty() ? " none" : now.c_str()); }
    }
    return out;
}

void PlotRenderer::release()
{
    destroyGround();
    for (auto& kv : mChunks) CityRenderer::destroy(kv.second.mesh);
    mChunks.clear(); mVisible.clear(); mShown.clear(); mList.reset();
    mEffects.clear(); mEnemies.clear(); mEffectList.reset(); mEffectPlot.clear();
    for (auto& kv : mTileChunks) CityRenderer::destroy(kv.second.mesh);
    mTileChunks.clear(); mTileMap = 0;
}

} // namespace cv4engine
