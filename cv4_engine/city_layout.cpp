#include "city_layout.h"
#include "pugixml.hpp"
#include <algorithm>
#include <math.h>
#include <memory>
#include <queue>
#include <random>
#include <set>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace cv4engine {

static std::string lower(std::string s)
{
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

static std::vector<std::string> splitList(const char* s)
{
    std::vector<std::string> out;
    std::string cur;
    for (; ; ++s) {
        if (*s == ',' || !*s) { if (!cur.empty()) out.push_back(cur); cur.clear(); if (!*s) break; }
        else if (*s > ' ') cur += *s;
    }
    return out;
}

bool CityLayout::load(const std::string& xmlPath)
{
    mNodes.clear();
    pugi::xml_document doc;
    if (!doc.load_file(xmlPath.c_str())) {
        fprintf(stderr, "[city] cannot read layout rules '%s'\n", xmlPath.c_str());
        return false;
    }
    auto scalar = [](pugi::xml_node n, const char* name, float def) {
        const size_t len = strlen(name);
        for (pugi::xml_node a : n.children("Attribute")) {
            const char* v = a.child_value();
            if (!strncmp(v, name, len) && v[len] == ':') return (float)atof(v + len + 1);
        }
        return def;
    };
    auto readFilter = [&](pugi::xml_node n) {
        Filter f;
        f.worked        = (int)scalar(n, "bImprovementWorkedOnly", -1);
        f.bonusWorked   = (int)scalar(n, "bBonusWorkedOnly", -1);
        f.bonusImproved = (int)scalar(n, "bBonusImprovedOnly", -1);
        f.irrigated     = (int)scalar(n, "bIrrigatedOnly", -1);
        for (pugi::xml_node a : n.children("Attribute")) {
            const std::string cls = lower(a.attribute("Class").value());
            if      (cls == "era")      f.era   = splitList(a.child_value());
            else if (cls == "artstyle") f.style = splitList(a.child_value());
            else if (cls == "improvement") f.improvement = splitList(a.child_value());
            else if (cls == "bonus")    f.bonus = splitList(a.child_value());
            else if (cls == "rotation")
                for (const std::string& r : splitList(a.child_value()))
                    f.rot.push_back(((int)lroundf((float)atof(r.c_str())) % 360 + 360) % 360);
        }
        return f;
    };
    auto readPos = [](pugi::xml_node n, float& x, float& y, float& rot) {
        if (const char* t = n.child_value("Translate"); *t) sscanf(t, "%f , %f", &x, &y);
        rot = (float)atof(n.child_value("Rotate"));
    };
    auto text = [](pugi::xml_node n, const char* name) {
        const size_t len = strlen(name);
        for (pugi::xml_node a : n.children("Attribute")) {
            const char* v = a.child_value();
            if (!strncmp(v, name, len) && v[len] == ':') return std::string(v + len + 1);
        }
        return std::string();
    };
    auto readSpecial = [&](pugi::xml_node n) {
        Special s;
        s.layout   = text(n, "szSpecialLayout");
        s.builder  = text(n, "szBuilder");
        s.postFile = text(n, "szPostArtFile");
        s.wallFile = text(n, "szWallArtFile");
        const float box = scalar(n, "fAlignerBoxSize", 20);
        std::vector<std::string> l[4];
        const char* names[4] = { "lAlignerPointsX", "lAlignerPointsY", "lAlignerPointsWet", "lAlignerPointsWeight" };
        for (int k = 0; k < 4; ++k) l[k] = splitList(text(n, names[k]).c_str());
        for (size_t i = 0; i < l[0].size() && i < l[1].size() && i < l[2].size() && i < l[3].size(); ++i)
            s.probes.push_back({ (float)atof(l[0][i].c_str()) * box, (float)atof(l[1][i].c_str()) * box,
                                 (float)atof(l[3][i].c_str()), atoi(l[2][i].c_str()) != 0 });
        return s;
    };
    auto readArt = [&](pugi::xml_node n) {
        Art a;
        a.f = readFilter(n);
        readPos(n, a.x, a.y, a.rot);
        if (const char* s = n.child_value("Scale"); *s) a.scale = (float)atof(s);
        std::string uri = n.attribute("Name").value();
        const size_t c = uri.find(':');
        if (c == std::string::npos) return a;
        a.kind = lower(uri.substr(0, c));
        uri.erase(0, c + 1);
        a.tag = uri;
        if (a.kind == "building") { a.special = readSpecial(n); a.special.scale = a.scale; }
        if (a.kind == "goal" || a.kind == "art") {
            uri.clear();
            for (pugi::xml_node s : n.children("Attribute")) {
                const char* v = s.child_value();
                if      (!strncmp(v, "NIF:", 4))     uri = v + 4;
                else if (!strncmp(v, "KFM:", 4))     a.kfm = v + 4;
                else if (!strncmp(v, "szExtra:", 8)) {
                    const char* t = strchr(v + 8, ':');     /* szExtra:art:NAME */
                    if (t) a.extras.push_back(t + 1);
                }
            }
            a.cropArea       = (int)scalar(n, "iCropArea", 0);
            a.cropMultiplier = (int)scalar(n, "iCropAreaMultiplier", 0);
            a.twist          = scalar(n, "fTwist", 0) * 180.0f / 3.14159265f;
            a.place          = scalar(n, "bPlace", 1) != 0;
            a.play           = (int)scalar(n, "iPlayAnimationID", -1);
            a.extraOnly      = scalar(n, "bExtraGoalOnly", 0) != 0;
            a.turns          = scalar(n, "bApplyRotation", 0) != 0;
            a.flat           = scalar(n, "bZMode_Ground", 0) != 0;
            a.isImprovement  = scalar(n, "bIsPartOfImprovement", 0) != 0;
            a.isBonus        = scalar(n, "bIsPartOfBonus", 0) != 0;
        }
        const size_t d = uri.find("::");
        a.file = uri.substr(0, d);
        if (d != std::string::npos) a.node = uri.substr(d + 2);
        return a;
    };
    std::set<std::string> sized;
    /* The two element kinds sit side by side somewhere under the root. */
    struct Walk : pugi::xml_tree_walker {
        std::function<void(pugi::xml_node)> fn;
        bool for_each(pugi::xml_node& n) override { fn(n); return true; }
    } walk;
    walk.fn = [&](pugi::xml_node n) {
        if (!strcmp(n.name(), "LNode")) {
            Node& o = mNodes[n.attribute("Name").value()];
            sized.insert(n.attribute("Name").value());
            o.w = (float)atof(n.child_value("Width"));
            o.h = (float)atof(n.child_value("Height"));
            o.boost = scalar(n, "fPriorityBoost", o.boost);
            if (scalar(n, "bNotBFS", 0) != 0) o.notFill = true;
            for (pugi::xml_node a : n.children("Attribute"))
                if (lower(a.attribute("Class").value()) == "regiontest") {
                    o.region = a.child_value()[0] != '0';
                    o.water  = !strstr(a.child_value(), "NW");
                }
            for (pugi::xml_node a : n.children("ArtRef")) o.art.push_back(readArt(a));
        } else if (!strcmp(n.name(), "LProduction")) {
            Prod p;
            p.f = readFilter(n);
            p.goalOnly = scalar(n, "bGoalOnly", 0) != 0;
            p.notFill  = scalar(n, "bNotBFS", 0) != 0;
            for (pugi::xml_node t : n.children("To")) {
                To to; to.name = t.attribute("Name").value();
                readPos(t, to.x, to.y, to.rot);
                p.to.push_back(to);
            }
            for (pugi::xml_node a : n.children("ArtRef")) p.art.push_back(readArt(a));
            mNodes[n.attribute("From").value()].prods.push_back(p);
        }
    };
    doc.traverse(walk);
    /* Many nodes have no LNode of their own; their name gives the size. */
    for (auto& kv : mNodes) {
        if (sized.count(kv.first)) continue;
        const size_t at = kv.first.find_last_of('_');
        float w = 0, h = 0;
        if (kv.first == "PLOT_ROOT") kv.second.w = kv.second.h = 12;
        else if (at != std::string::npos && sscanf(kv.first.c_str() + at, "_%fx%f", &w, &h) == 2) {
            kv.second.w = w; kv.second.h = h;
        } else if (kv.first != "CITY_ROOT")
            fprintf(stderr, "[city] layout node '%s' has no size\n", kv.first.c_str());
    }
    fprintf(stderr, "[city] layout rules: %zu node types from %s\n", mNodes.size(), xmlPath.c_str());
    return mNodes.count("CITY_ROOT") != 0 || mNodes.count("PLOT_ROOT") != 0;
}

/* One city under construction: a tree of nodes, each either untouched, split
 * by one production, or holding a building. */
struct CityLayout::Builder
{
    struct Cell {
        const Node* def;
        float x, y, rot;
        const Prod* split = nullptr;
        bool  taken = false;
        std::vector<std::unique_ptr<Cell>> kids;
    };

    const CityLayout& L;
    const Request&    rq;
    const PlotRequest* plot = nullptr;     /* set when laying out a plot */
    const char* seatKind = "building";
    std::mt19937      rng;
    std::vector<Piece> out;
    int   visits = 0;       /* work left in the current search */
    float slotW = 0, slotH = 0;

    Builder(const CityLayout& l, const Request& r) : L(l), rq(r), rng(r.seed) {}

    int   pick(size_t n) { return (int)(rng() % (unsigned)n); }
    float unit()         { return (float)(rng() & 0xffff) / 65536.0f; }

    static bool lists(const std::vector<std::string>& v, const std::string& want, const char* all)
    {
        if (v.empty()) return true;
        bool ok = false, anyPositive = false;
        for (const std::string& s : v) {
            if (s[0] == '!') { if (s.compare(1, std::string::npos, want) == 0) return false; continue; }
            anyPositive = true;
            /* BONUS_ALL means any bonus, not the lack of one. */
            ok |= s == want || (s == all && want.compare(0, 3, "NO_") != 0);
        }
        return ok || !anyPositive;
    }
    bool passes(const Filter& f, float rot) const
    {
        if (!lists(f.era, rq.era, "ERA_ALL") || !lists(f.style, rq.style, "ARTSTYLE_ALL")) return false;
        if (plot) {
            auto flag = [](int want, bool is) { return want < 0 || (want != 0) == is; };
            if (!lists(f.improvement, plot->improvement, "IMPROVEMENT_ALL")
                || !lists(f.bonus, plot->bonus, "BONUS_ALL")
                || !flag(f.worked, plot->worked)
                || !flag(f.bonusWorked, plot->worked && plot->bonusImproved)
                || !flag(f.bonusImproved, plot->bonusImproved)
                || !flag(f.irrigated, plot->irrigated)) return false;
        }
        if (f.rot.empty()) return true;
        const int r = ((int)lroundf(rot) % 360 + 360) % 360;
        return std::find(f.rot.begin(), f.rot.end(), r) != f.rot.end();
    }
    static void place(const Cell& c, float x, float y, float& ox, float& oy)
    {
        const float a = c.rot * 3.14159265f / 180.0f;
        ox = c.x + x * cosf(a) - y * sinf(a);
        oy = c.y + x * sinf(a) + y * cosf(a);
    }
    float nearest(const Cell& c) const
    {
        float best = sqrtf(c.x * c.x + c.y * c.y);
        for (int k = 0; k < 4; ++k) {
            float x, y;
            place(c, (k & 1 ? 0.5f : -0.5f) * c.def->w, (k & 2 ? 0.5f : -0.5f) * c.def->h, x, y);
            best = std::min(best, sqrtf(x * x + y * y));
        }
        return best;
    }
    /* Corners pulled halfway in (CITY_LAYOUT_NODE_WATERINESS 0.5). */
    bool wet(const Cell& c) const
    {
        if (plot) {
            /* PLOT_LAYOUT_NODE_WATERINESS 0.2; roads are thin, so look inside too. */
            for (int k = 0; k < 9; ++k) {
                float x, y;
                place(c, 0.4f * (k % 3 - 1) * c.def->w, 0.4f * (k / 3 - 1) * c.def->h, x, y);
                if (c.def->water && plot->blocked && k != 4 && k % 2 == 0 && plot->blocked(x, y)) return true;
                if (c.def->region && plot->region && plot->region(x, y)) return true;
            }
            return false;
        }
        if (!rq.blocked) return false;
        for (int k = 0; k < 4; ++k) {
            float x, y;
            place(c, (k & 1 ? 0.25f : -0.25f) * c.def->w, (k & 2 ? 0.25f : -0.25f) * c.def->h, x, y);
            if (rq.blocked(x, y)) return true;
        }
        return false;
    }
    bool emit(const Cell& c, const Art& a, Piece::Kind kind, int building = -1)
    {
        Piece p;
        p.kind = kind; p.file = a.file; p.node = a.node; p.building = building;
        place(c, a.x, a.y, p.x, p.y);
        p.w = c.def->w; p.h = c.def->h;
        p.rot = c.rot + a.rot; p.scale = a.scale;
        if (plot) {
            if (!a.turns) p.rot = a.rot;
            p.flat = a.flat;
            p.upright = a.tag == "building" || a.extraOnly;
        }
        if (plot) { p.kfm = a.kfm; p.play = a.play; p.wild = a.isBonus && !a.isImprovement; }
        out.push_back(p);
        return true;
    }
    const Art* choose(const std::vector<Art>& v, const char* kind, float rot, const std::string* file = nullptr)
    {
        std::vector<const Art*> ok;
        for (const Art& a : v)
            if (a.kind == kind && (!file || (plot ? a.tag : a.file) == *file) && passes(a.f, rot)
                && (file || !a.extraOnly)) ok.push_back(&a);
        return ok.empty() ? nullptr : ok[(size_t)pick(ok.size())];
    }
    void split(Cell& c, const Prod& p)
    {
        c.split = &p;
        for (const To& t : p.to) {
            auto it = L.mNodes.find(t.name);
            if (it == L.mNodes.end()) continue;
            auto k = std::make_unique<Cell>();
            k->def = &it->second;
            place(c, t.x, t.y, k->x, k->y);
            k->rot = c.rot + t.rot;
            c.kids.push_back(std::move(k));
        }
    }
    std::vector<const Prod*> shuffled(const Cell& c)
    {
        std::vector<const Prod*> v;
        for (const Prod& p : c.def->prods) if (passes(p.f, c.rot)) v.push_back(&p);
        std::shuffle(v.begin(), v.end(), rng);
        return v;
    }
    void paint(const Cell& c)       /* the paving that comes with a split */
    {
        if (wet(c)) return;
        if (const Art* a = choose(c.split->art, "decoration", c.rot)) emit(c, *a, Piece::Lot);
    }

    /* Find a free slot for a real building, nearest to the centre first. */
    bool seat(Cell& c, const std::string& tag, int index)
    {
        if (c.taken || --visits < 0) return false;
        const float w = c.def->w, h = c.def->h;
        const bool overflow = c.def->boost < 0;      /* its size is nominal */
        if (!overflow && !((w >= slotW && h >= slotH) || (w >= slotH && h >= slotW))) return false;
        if (c.def->prods.empty()) {
            const Art* a = choose(c.def->art, seatKind, c.rot, &tag);
            if (!a || wet(c)) return false;
            c.taken = true;
            return emit(c, *a, plot ? (index ? Piece::Crop : Piece::Goal) : Piece::Building, index);
        }
        auto tryKids = [&]() {
            std::vector<std::pair<float, Cell*>> order;
            for (auto& k : c.kids) order.push_back({ nearest(*k) - 0.001f * k->def->boost + 0.01f * unit(), k.get() });
            std::sort(order.begin(), order.end());
            for (auto& o : order) if (seat(*o.second, tag, index)) return true;
            return false;
        };
        if (c.split) return tryKids();
        for (const Prod* p : shuffled(c)) {
            split(c, *p);
            if (tryKids()) { paint(c); return true; }
            c.split = nullptr;
            c.kids.clear();
            if (visits < 0) break;
        }
        return false;
    }

    void fill(Cell& root, int budget)
    {
        typedef std::pair<float, Cell*> Item;
        std::priority_queue<Item> heap;
        auto push = [&](Cell* c) {
            float d = nearest(*c);
            if (plot) d = 0.5f * (d + sqrtf(c->x * c->x + c->y * c->y));   /* F_PLOTBUILDER_PBLEND */
            heap.push({ 1.0f / std::max(0.001f, d) + 0.001f * unit() + c->def->boost, c });
        };
        push(&root);
        while (!heap.empty() && budget > 0) {
            Cell* c = heap.top().second;
            heap.pop();
            if (c->taken || c->def->notFill) continue;
            if (!c->split && !c->def->prods.empty()) {
                for (const Prod* p : shuffled(*c))
                    if (!p->goalOnly && !p->notFill) { split(*c, *p); paint(*c); break; }
            }
            if (c->split) { for (auto& k : c->kids) push(k.get()); continue; }
            if (!c->def->prods.empty() || wet(*c)) continue;
            if (const Art* a = choose(c->def->art, plot ? "art" : "generic", c->rot)) {
                emit(*c, *a, plot ? Piece::Crop : Piece::House);
                budget -= std::max(1, (int)lroundf(c->def->w * c->def->h));
                c->taken = true;
            }
        }
    }
};

const CityLayout::Special* CityLayout::special(const std::string& tag, const std::string& era) const
{
    for (const auto& kv : mNodes)
        for (const Art& a : kv.second.art)
            if (a.kind == "building" && a.tag == tag && !a.special.layout.empty()
                && Builder::lists(a.f.era, era, "ERA_ALL")) return &a.special;
    return nullptr;
}

/* As the EXE does it (0x4cb200): mark every building's ground on a grid three
 * times finer than the layout, drop slivers thinner than three cells, keep the
 * largest patch and walk round it. */
std::vector<CityLayout::Corner> CityLayout::outline(const std::vector<Piece>& pieces, float offset)
{
    const int half = 14 * 3, n = 2 * half;
    std::vector<uint8_t> g((size_t)n * n, 0), core(g);
    auto at = [&](const std::vector<uint8_t>& v, int x, int y) {
        return x >= 0 && y >= 0 && x < n && y < n && v[(size_t)y * n + x]; };
    for (const Piece& p : pieces) {
        if (p.kind != Piece::House && p.kind != Piece::Building) continue;
        const bool turned = ((int)lroundf(p.rot / 90.0f) & 1) != 0;
        const float w = turned ? p.h : p.w, h = turned ? p.w : p.h;
        const int x0 = (int)lroundf((p.x - w * 0.5f) * 3) + half, y0 = (int)lroundf((p.y - h * 0.5f) * 3) + half;
        const int x1 = x0 + (int)lroundf(w * 3), y1 = y0 + (int)lroundf(h * 3);
        for (int y = std::max(0, y0); y < std::min(n, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(n, x1); ++x) g[(size_t)y * n + x] = 1;
    }
    auto around = [&](const std::vector<uint8_t>& v, int x, int y) {
        int c = 0;
        for (int k = 0; k < 9; ++k) c += at(v, x + k % 3 - 1, y + k / 3 - 1) ? 1 : 0;
        return c;
    };
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) core[(size_t)y * n + x] = around(g, x, y) == 9;
    for (int y = 0; y < n; ++y) for (int x = 0; x < n; ++x) if (!around(core, x, y)) g[(size_t)y * n + x] = 0;

    std::vector<int> best, todo;
    std::vector<uint8_t> seen((size_t)n * n, 0);
    for (int s = 0; s < n * n; ++s) {
        if (!g[(size_t)s] || seen[(size_t)s]) continue;
        std::vector<int> patch(1, s);
        seen[(size_t)s] = 1;
        for (size_t i = 0; i < patch.size(); ++i) {
            const int x = patch[i] % n, y = patch[i] / n;
            const int nx[4] = { x + 1, x - 1, x, x }, ny[4] = { y, y, y + 1, y - 1 };
            for (int k = 0; k < 4; ++k)
                if (at(g, nx[k], ny[k]) && !seen[(size_t)ny[k] * n + nx[k]]) {
                    seen[(size_t)ny[k] * n + nx[k]] = 1;
                    patch.push_back(ny[k] * n + nx[k]);
                }
        }
        if (patch.size() > best.size()) best.swap(patch);
    }
    std::vector<Corner> out;
    if (best.empty()) return out;
    std::fill(g.begin(), g.end(), 0);
    for (int i : best) g[(size_t)i] = 1;

    /* Walk the cell edges with the patch on the left, from its lowest cell. */
    const int first = *std::min_element(best.begin(), best.end());
    static const int dx[4] = { 1, 0, -1, 0 }, dy[4] = { 0, 1, 0, -1 };
    const int sx = first % n, sy = first / n;
    int x = sx, y = sy, d = 0;
    do {
        x += dx[d]; y += dy[d];
        /* The two cells ahead of this lattice point, left and right of the way. */
        auto cell = [&](int side) {
            const int l = (d + 1) & 3;
            const float cx = x + 0.5f * dx[d] + side * 0.5f * dx[l], cy = y + 0.5f * dy[d] + side * 0.5f * dy[l];
            return at(g, (int)floorf(cx), (int)floorf(cy)); };
        const int turn = !cell(1) ? 1 : cell(-1) ? 3 : 0;
        if (turn) {
            const int e = (d + turn) & 3;
            /* Outward is to the right of each edge. */
            out.push_back({ (x - half) / 3.0f + offset * (dy[d] + dy[e]), (y - half) / 3.0f - offset * (dx[d] + dx[e]) });
            d = e;
        }
    } while ((x != sx || y != sy || d != 0) && out.size() < 4096);
    return out;
}

std::vector<CityLayout::Piece> CityLayout::build(const Request& rq) const
{
    Builder b(*this, rq);
    auto rootDef = mNodes.find("CITY_ROOT");
    if (rootDef == mNodes.end()) return {};
    Builder::Cell root;
    root.def = &rootDef->second;
    root.x = root.y = root.rot = 0;
    for (size_t i = 0; i < rq.buildings.size(); ++i) {
        const std::string& tag = rq.buildings[i];
        float w = 0, h = 0;
        if (sscanf(tag.c_str(), "LSYSTEM_%fx%f", &w, &h) != 2) continue;   /* see special() */
        b.slotW = w; b.slotH = h;
        b.visits = 20000;
        b.seat(root, tag, (int)i);
    }
    b.fill(root, 2 * rq.houses);
    return std::move(b.out);
}

/* Retail does this in three passes (EXE 0x4904xx, 0x491c90): the models named
 * after the improvement and the bonus, the extras those ask for, then crops or
 * cottages from the centre outward until their area is used up. */
CityLayout::PlotResult CityLayout::buildPlot(const PlotRequest& pr) const
{
    PlotResult res;
    auto rootDef = mNodes.find("PLOT_ROOT");
    if (rootDef == mNodes.end()) return res;
    Request rq;
    rq.era = pr.era; rq.style = pr.style; rq.seed = pr.seed;
    Builder b(*this, rq);
    b.plot = &pr;
    Builder::Cell root;
    root.def = &rootDef->second;
    root.x = root.y = root.rot = 0;

    /* The art entry for a name, wherever it sits, and the size of its leaf. */
    auto find = [&](const char* kind, const std::string& tag, float& w, float& h) {
        std::vector<std::pair<const Art*, const Node*>> ok;
        for (const auto& kv : mNodes)
            for (const Art& a : kv.second.art) {
                if (a.kind != kind || a.tag != tag) continue;
                Filter f = a.f; f.rot.clear();
                if (b.passes(f, 0)) ok.push_back({ &a, &kv.second });
            }
        if (ok.empty()) return (const Art*)nullptr;
        const auto& r = ok[(size_t)b.pick(ok.size())];
        w = r.second->w; h = r.second->h;
        return r.first;
    };
    std::vector<const Art*> goals;
    int area = 0, twisted = 0;
    float slot[2][2];
    for (const std::string* tag : { &pr.improvement, &pr.bonus }) {
        if (tag->compare(0, 3, "NO_") == 0) continue;
        float w = 0, h = 0;
        const Art* a = find("goal", *tag, w, h);
        if (!a) continue;
        slot[goals.size()][0] = w; slot[goals.size()][1] = h;
        goals.push_back(a);
        area += a->cropArea ? a->cropArea : a->cropMultiplier * pr.yield;
        if (a->twist != 0) { res.twist += a->twist; ++twisted; }
    }
    if (twisted) res.twist /= twisted;

    std::vector<std::string> extras;
    for (size_t i = 0; i < goals.size(); ++i) {
        const Art& a = *goals[i];
        bool ok = !a.place;
        if (a.place) {
            b.seatKind = "goal"; b.slotW = slot[i][0]; b.slotH = slot[i][1]; b.visits = 4000;
            ok = b.seat(root, a.tag, 0);
        }
        if (!ok) continue;
        res.hasImprovement |= a.isImprovement;
        res.hasBonus       |= a.isBonus;
        extras.insert(extras.end(), a.extras.begin(), a.extras.end());
    }
    for (const std::string& tag : extras) {
        float w = 0, h = 0;
        if (!find("art", tag, w, h)) continue;
        b.seatKind = "art"; b.slotW = w; b.slotH = h; b.visits = 2000;
        b.seat(root, tag, 1);
    }
    if (area > 0) b.fill(root, area);
    res.pieces = std::move(b.out);
    return res;
}

std::vector<CityLayout::Moving> CityLayout::moving() const
{
    std::vector<Moving> out;
    std::set<std::string> have;
    for (const auto& kv : mNodes)
        for (const Art& a : kv.second.art)
            if (!a.file.empty() && a.file.find("Structures/Cities") == std::string::npos
                && have.insert(a.file + a.node + a.kfm).second) out.push_back({ a.kind + ":" + a.tag, a.file, a.kfm, a.play });
    return out;
}

} // namespace cv4engine
