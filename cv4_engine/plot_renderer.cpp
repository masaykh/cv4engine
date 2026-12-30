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
    if (list && gridW > 0 && map.size() == (size_t)gridW * gridH)
        for (const PlotList::Layer& layer : list->layers) {
            const MapLayer* rules = mapLayer(layer.name);
            static const MapLayer plain;                 /* a layer no file describes: stands on its plot */
            if (!rules) rules = &plain;
            for (const auto& e : layer.plots) {
                auto it = layer.types.find(e.second);
                if (it == layer.types.end() || e.first < 0 || e.first >= (int)map.size()) continue;
                const LayerValue& how = rules->value(it->second);
                const EffectArt* art = nullptr;
                if (effectArt && !how.effect.empty()) art = effectArt->effect(how.effect);
                else if (effectArt && !how.model.empty()) {
                    const std::string key = how.model + "|" + std::to_string(how.scale);
                    auto made = mLayerArt.find(key);
                    if (made == mLayerArt.end()) {
                        EffectArt a; a.nif = effectArt->resolve(how.model); a.scale = how.scale;
                        made = mLayerArt.emplace(key, a).first;
                    }
                    if (!made->second.nif.empty()) art = &made->second;
                }
                else if (effectArt) art = effectArt->plotEffect(it->second);     /* the feature its info names */
                if (!art) continue;
                const bool inSight = (map[(size_t)e.first].flags & 1) != 0;
                if (how.fog == LayerValue::Visible && !inSight) continue;
                if (how.hidesLayer("FEATURES")) mEffectPlot[(size_t)e.first] = 1;
                const int x = e.first % gridW, y = e.first / gridW;
                if (seen(x, y)) mEffects.push_back({ e.first, -0.5f * gridW + x + 0.5f, -0.5f * gridH + y + 0.5f, &it->second, art,
                                                     !inSight, (int)how.band, how.band == LayerValue::Overhead ? how.height : 0.0f });
                /* For tests: what was decided for each value, once for each new set of them. */
                static const bool told = getenv("CV4_ENGINE_CONTROL") != nullptr;
                if (told) {
                    static std::map<int, std::string> said;
                    char b[600];
                    snprintf(b, sizeof b, "%s %s band %d lift %.2f fog %d hides-features %d art %s", layer.name.c_str(), it->second.c_str(),
                             (int)how.band, how.band == LayerValue::Overhead ? how.height : 0.0f, (int)how.fog,
                             how.hidesLayer("FEATURES") ? 1 : 0, art->nif.size() > 60 ? art->nif.c_str() + art->nif.size() - 60 : art->nif.c_str());
                    if (said[e.first] != b) { said[e.first] = b; fprintf(stderr, "[layers] plot %d,%d: %s\n", x, y, b); }
                }
            }
        }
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
        /* On land its shapes follow the ground: the mist's sheets lie exactly on it.
         * A cloud's soft shadow is part of these models (the original lays it on the
         * ground; picture 2 of issue 24 shows it on the water under the cloud). */
        static std::map<const EffectArt*, EffectArt> draped, afloat;
        /* What is lifted over the units keeps its own shape; the rest lies on the land. */
        const bool wet = ground.ground(e.x, e.z) < TerrainHeight::kWater || e.band == LayerValue::Overhead;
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

void PlotRenderer::release()
{
    for (auto& kv : mChunks) CityRenderer::destroy(kv.second.mesh);
    mChunks.clear(); mVisible.clear(); mShown.clear(); mList.reset();
    mEffects.clear(); mEnemies.clear(); mEffectList.reset(); mEffectPlot.clear();
    for (auto& kv : mTileChunks) CityRenderer::destroy(kv.second.mesh);
    mTileChunks.clear(); mTileMap = 0;
}

} // namespace cv4engine
