#include "plot_renderer.h"
#include "asset_roots.h"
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

void PlotRenderer::release()
{
    for (auto& kv : mChunks) CityRenderer::destroy(kv.second.mesh);
    mChunks.clear(); mVisible.clear(); mShown.clear(); mList.reset();
}

} // namespace cv4engine
