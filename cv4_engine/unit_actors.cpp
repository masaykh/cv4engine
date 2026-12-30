#include "unit_actors.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>

namespace cv4engine {

namespace {
const float kPi2      = 6.2831853f;
const float kBlend    = 0.1f;      /* every transition in the KFM files */
const float kTurn     = 0.2f;      /* seconds to face a new way */
const float kLine     = 0.30f;     /* battle line to the border, plots */
const float kReach    = 0.13f;     /* a duelling figure to the middle of its pair */
const float kStep     = 0.25f;     /* one game step: the DLL plans battles in these */

float wrapAngle(float a)
{
    while (a >  0.5f * kPi2) a -= kPi2;
    while (a < -0.5f * kPi2) a += kPi2;
    return a;
}
float heading(float dx, float dz) { return atan2f(dx, dz); }
}

/* The unit went from one plot to another: it keeps looking that way, in one of
 * the eight directions (estimateDirection in the game rules). */
void UnitActors::turnTo(const Key& k, int fromX, int fromY, int toX, int toY)
{
    int dx = toX - fromX, dy = toY - fromY;
    if (dx == 0 && dy == 0) return;
    /* A step across the map's seam goes the short way round. */
    if (abs(dx) > 2 && abs(dy) <= 2) dx = dx > 0 ? -1 : 1;
    if (abs(dy) > 2 && abs(dx) <= 2) dy = dy > 0 ? -1 : 1;
    const float eighth = kPi2 / 8.0f;
    mFacing[k] = eighth * floorf(heading((float)dx, (float)dy) / eighth + 0.5f);
}

float UnitActors::random()
{
    mSeed = mSeed * 1664525u + 1013904223u;
    return (float)(mSeed >> 8) / 16777216.0f;
}

void UnitActors::events(const char* text, size_t len)
{
    std::istringstream in(std::string(text, len));
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream l(line);
        Event e;
        if (line.compare(0, 2, "E ") == 0) {
            Burst b; char k;
            if (l >> k >> b.type >> b.x >> b.y >> b.turn) mBursts.push_back(b);
            continue;
        }
        l >> e.kind >> e.a.first >> e.a.second;
        if (e.kind == 'M') {
            l >> e.seconds;
            for (int x, y; l >> x >> y; ) e.path.push_back(std::make_pair(x, y));
            if (e.path.empty()) continue;
        } else if (e.kind == 'B') {
            int adv = 0;
            l >> e.b.first >> e.b.second >> e.seconds >> adv;
            e.advance = adv != 0;
            for (std::string r; l >> r; ) {
                char k; Event::Round q;
                if (r.compare(0, 2, "c:") == 0) { e.look = atoi(r.c_str() + 2); continue; }
                int h[4];
                if (sscanf(r.c_str(), "h:%d:%d:%d:%d", &h[0], &h[1], &h[2], &h[3]) == 4) {
                    for (int i = 0; i < 4; ++i) e.health[i / 2][i % 2] = std::max(0, std::min(100, h[i])) / 100.0f;
                    continue;
                }
                if (sscanf(r.c_str(), "%c:%d:%d:%d:%d:%d", &k, &q.wave, &q.killed[0], &q.killed[1],
                           &q.alive[0], &q.alive[1]) != 6) continue;
                q.ranged = k == 'r';
                e.rounds.push_back(q);
            }
            if (e.rounds.empty()) continue;
        } else if (e.kind == 'A') {
            l >> e.clip >> e.seconds;
        } else continue;
        mQueue.push_back(e);
    }
}

void UnitActors::snapshot(std::vector<UnitState> units, const Hooks& h)
{
    /* Where a unit was before this snapshot is where its walk begins. */
    for (Event& e : mQueue) {
        if (!e.fresh) continue;
        actorFor(e.a, h);
        if (e.kind == 'B') actorFor(e.b, h);
    }
    std::map<Key, std::pair<int, int>> was;
    for (const auto& kv : mUnits) was[kv.first] = std::make_pair(kv.second.x, kv.second.y);
    std::map<Key, UnitState> now;
    for (UnitState& u : units) {
        const Key k(u.owner, u.id);
        /* Not seen moving yet (a loaded game): the way the game says it looks. */
        if (u.facing >= 0 && !mFacing.count(k)) {
            const float a = (float)u.facing * (kPi2 / 8.0f);
            mFacing[k] = a > kPi2 / 2.0f ? a - kPi2 : a;
        }
        if (!u.figures.empty()) mSeen[k] = u;
        now[k] = std::move(u);
    }
    mUnits.swap(now);
    for (auto it = mFacing.begin(); it != mFacing.end(); )
        if (!mUnits.count(it->first)) it = mFacing.erase(it); else ++it;
    for (auto it = mSeen.begin(); it != mSeen.end(); )
        if (!mUnits.count(it->first) && !mActors.count(it->first)) it = mSeen.erase(it); else ++it;

    /* Of a stack that walks together, only one is seen: the one its new plot
     * shows, or the selected one, or else the first. */
    typedef std::pair<std::pair<int, std::pair<int, int>>, std::pair<int, int>> Walk;   /* owner, from, to */
    auto walkOf = [&](const Event& e) {
        auto from = was.find(e.a);
        return Walk(std::make_pair(e.a.first, from != was.end() ? from->second : std::make_pair(-1, -1)), e.path.back());
    };
    auto leads = [&](const Key& k) {
        auto it = mUnits.find(k);
        return it == mUnits.end() || it->second.centre || h.selected(it->second);
    };
    std::map<Walk, Key> led;
    for (const Event& e : mQueue)
        if (e.fresh && e.kind == 'M' && leads(e.a)) led.emplace(walkOf(e), e.a);

    std::set<const Event*> turned;
    for (const Event& e : mQueue) if (e.fresh && e.kind == 'M') turned.insert(&e);
    for (Event& e : mQueue) {
        if (!e.fresh) continue;
        e.fresh = false;
        const bool known = mActors.count(e.a) != 0;
        Actor* a = actorFor(e.a, h);
        if (a && e.kind == 'M' && a->parked) {
            /* First shown by this snapshot: it walks in from where it was. */
            auto from = was.find(e.a);
            if (!known && from != was.end()) {
                a->x = from->second.first; a->y = from->second.second;
                park(*a, h);
            }
            /* Units without figures here are others' that are not to be seen. */
            const bool hidden = !leads(e.a)
                && (mUnits[e.a].figures.empty() || led.emplace(walkOf(e), e.a).first->second != e.a);
            if (hidden || (!known && from == was.end())) { e.kind = 0; mActors.erase(e.a); }
        }
        if (e.kind == 'B') actorFor(e.b, h);
    }
    /* Also for walks that are not shown. */
    for (const Event& e : mQueue) {
        if (!turned.count(&e) || !mUnits.count(e.a)) continue;
        const size_t n = e.path.size();
        auto from = was.find(e.a);
        if (n >= 2) turnTo(e.a, e.path[n - 2].first, e.path[n - 2].second, e.path[n - 1].first, e.path[n - 1].second);
        else if (from != was.end()) turnTo(e.a, from->second.first, from->second.second, e.path[0].first, e.path[0].second);
    }
}

UnitActors::Actor* UnitActors::actorFor(const Key& k, const Hooks& h)
{
    auto it = mActors.find(k);
    if (it != mActors.end()) return &it->second;
    auto s = mSeen.find(k);
    if (s == mSeen.end()) return nullptr;
    Actor a;
    a.unit = s->second;
    auto n = mUnits.find(k);
    a.x = n != mUnits.end() ? n->second.x : a.unit.x;
    a.y = n != mUnits.end() ? n->second.y : a.unit.y;
    park(a, h);
    return &(mActors[k] = a);
}

/* Standing on its plot, waiting for its turn to act. */
void UnitActors::park(Actor& a, const Hooks& h)
{
    const int n = std::max(1, std::min(a.unit.alive, (int)a.unit.figures.size()));
    a.figures.assign((size_t)n, Track());
    for (int f = 0; f < n; ++f) {
        const FigurePlace p = h.rest(a.unit, f, n, a.x, a.y);
        a.figures[(size_t)f].push_back({ 0, 0, p.x, p.z, p.x, p.z, p.dir, a.unit.action, 0, random() * 3.0f, 1, 1 });
    }
    float cx, cz; h.plotCentre(a.x, a.y, cx, cz);
    a.centre.assign(1, Seg{ 0, 0, cx, cz, cx, cz, 0, 0, 0, 0, 1, 1 });
    a.t = a.end = 0;
    a.health.clear();
    a.battle = a.dead = false;
    a.parked = true;
}

void UnitActors::startMove(Actor& a, const Event& e, const Hooks& h, float pace)
{
    const int n = (int)a.figures.size();
    float cx = a.centre.back().x1, cz = a.centre.back().z1;
    std::vector<std::pair<float, float>> way;
    float total = 0;
    for (const auto& p : e.path) {
        float x, z; h.plotCentre(p.first, p.second, x, z);
        const float d = hypotf(x - cx, z - cz);
        /* Across the map's seam, or a jump: be there at once. */
        if (d > 2.5f) { way.clear(); total = 0; way.push_back({x, z}); cx = x; cz = z; continue; }
        way.push_back({x, z});
        total += d; cx = x; cz = z;
    }
    {
        const size_t n = e.path.size();
        const Key k(a.unit.owner, a.unit.id);
        if (n >= 2) turnTo(k, e.path[n - 2].first, e.path[n - 2].second, e.path[n - 1].first, e.path[n - 1].second);
        else turnTo(k, a.x, a.y, e.path[0].first, e.path[0].second);
    }
    a.x = e.path.back().first; a.y = e.path.back().second;
    static const bool told = (getenv("CV4_ENGINE_INPUT") != nullptr || getenv("CV4_ENGINE_CONTROL") != nullptr);      /* for tests */
    if (told) {
        float face = -1; facing(a.unit.owner, a.unit.id, face);
        fprintf(stderr, "[test] unit %d/%d goes to %d %d, %s, then looks %.0f degrees from north\n", a.unit.owner, a.unit.id, a.x, a.y,
                total <= 0.0f ? "at once" : mQuick == 0 && a.unit.active ? "at once (quick moves)" : mQuick > 1 && a.unit.active ? "walking fast" : "walking", face * 360.0f / kPi2);
    }
    if (total <= 0.0f || (mQuick == 0 && a.unit.active)) { park(a, h); return; }
    const float each = std::max(0.2f, std::min(e.seconds, 2.0f)) * pace / (a.unit.active && mQuick > 1 ? (float)mQuick : 1.0f);

    a.end = 0;
    Track centre;
    float t = 0; cx = a.centre.back().x1; cz = a.centre.back().z1;
    for (const auto& w : way) {
        const float d = hypotf(w.first - cx, w.second - cz) > 2.5f ? 0.0f : each;
        centre.push_back({ t, t + d, cx, cz, w.first, w.second, 0, 0, 0, 0, 1, 1 });
        t += d; cx = w.first; cz = w.second;
    }
    for (int f = 0; f < n; ++f) {
        Track& tr = a.figures[(size_t)f];
        const Seg last = tr.back();
        const FigurePlace p = h.rest(a.unit, f, n, a.x, a.y);
        const float ox = p.x - cx, oz = p.z - cz;     /* its place in the group */
        float x = last.x1, z = last.z1, at = 0.18f * random();
        const float phase = random();
        Track out;
        if (at > 0.0f) out.push_back({ 0, at, x, z, x, z, last.dir, last.clip, last.variant, last.phase + a.t - last.t0, 1, 1 });
        for (size_t k = 0; k < way.size(); ++k) {
            const float nx = way[k].first + ox, nz = way[k].second + oz;
            const float d = centre[k].t1 - centre[k].t0;
            out.push_back({ at, at + d, x, z, nx, nz, heading(nx - x, nz - z), ClipMove, 0, phase, 1, 1 });
            at += d; x = nx; z = nz;
        }
        out.push_back({ at, at + kTurn, x, z, x, z, p.dir, a.unit.action, 0, random() * 3.0f, 1, 1 });
        a.end = std::max(a.end, at);
        tr.swap(out);
    }
    a.centre.swap(centre);
    a.t = 0; a.battle = false; a.parked = false;
}

void UnitActors::startAction(Actor& a, const Event& e, const Hooks& h)
{
    a.end = 0;
    for (size_t f = 0; f < a.figures.size(); ++f) {
        Track& tr = a.figures[f];
        const Seg last = tr.back();
        const int v = (int)(random() * 3.0f);
        const float at = 0.25f * random(), len = h.clipLength(a.unit.figures[f], e.clip, v);
        if (len <= 0.0f) continue;
        tr.clear();
        tr.push_back({ 0, at, last.x1, last.z1, last.x1, last.z1, last.dir, last.clip, last.variant, last.phase + a.t - last.t0, 1, 1 });
        tr.push_back({ at, at + len, last.x1, last.z1, last.x1, last.z1, last.dir, e.clip, v, 0, 1, 1 });
        tr.push_back({ at + len, at + len, last.x1, last.z1, last.x1, last.z1, last.dir, a.unit.action, 0, 0, 1, 1 });
        a.end = std::max(a.end, at + len);
    }
    a.t = 0; a.parked = a.end <= 0.0f; a.battle = false;
}

/* The DLL plans how many figures fall in which round; where they stand and who
 * strikes whom was up to the EXE and is our own arrangement. A battle takes four
 * game steps to form up, six per round, and four to finish. */
void UnitActors::startBattle(Actor& att, Actor& def, const Event& e, const Hooks& h)
{
    Actor* side[2] = { &att, &def };
    float c[2][2];
    for (int s = 0; s < 2; ++s) h.plotCentre(side[s]->x, side[s]->y, c[s][0], c[s][1]);
    float ux = c[1][0] - c[0][0], uz = c[1][1] - c[0][1];
    const float dist = hypotf(ux, uz);
    if (dist < 0.01f || dist > 2.5f) return;
    ux /= dist; uz /= dist;
    const float mx = 0.5f * (c[0][0] + c[1][0]), mz = 0.5f * (c[0][1] + c[1][1]);
    const float face[2] = { heading(ux, uz), heading(-ux, -uz) };
    /* Both keep looking at each other afterwards, as the game rules have it. */
    turnTo(Key(att.unit.owner, att.unit.id), att.x, att.y, def.x, def.y);
    turnTo(Key(def.unit.owner, def.unit.id), def.x, def.y, att.x, att.y);
    const float steps = 8.0f + 6.0f * (float)e.rounds.size();
    const float q = std::max(0.1f, std::min(kStep, e.seconds > 0 ? e.seconds / steps : kStep));

    struct Man { Track tr; float x, z, dir, t; bool dead; std::string art; };
    std::vector<Man> men[2];
    /* Append to a figure's timeline; gaps are filled with its guard pose. */
    auto guardUntil = [&](Man& m, float t, int clip) {
        if (t > m.t + 0.001f) m.tr.push_back({ m.t, t, m.x, m.z, m.x, m.z, m.dir, clip, 0, random() * 2.0f, 1, 1 });
        m.t = std::max(m.t, t);
    };
    auto walk = [&](Man& m, float t, float x, float z, float secs, int guard) {
        guardUntil(m, t, guard);
        const float d = hypotf(x - m.x, z - m.z);
        if (d < 0.03f) return;
        const float dir = heading(x - m.x, z - m.z);
        m.tr.push_back({ m.t, m.t + secs, m.x, m.z, x, z, dir, ClipMove, 0, random(), 1, 1 });
        m.t += secs; m.x = x; m.z = z;
    };
    auto play = [&](Man& m, float t, int clip, int guard) {
        guardUntil(m, t, guard);
        const int v = (int)(random() * 3.0f);
        const float len = std::min(h.clipLength(m.art, clip, v), 2.0f);
        if (len <= 0.0f) return;
        m.tr.push_back({ m.t, m.t + len, m.x, m.z, m.x, m.z, m.dir, clip, v, 0, 1, 1 });
        m.t += len;
    };
    auto die = [&](Man& m, float t, bool ranged, int guard) {
        guardUntil(m, t, guard);
        const int v = (int)(random() * 3.0f);
        const int clip = ranged ? ClipRangedDie : ClipDie, fade = ranged ? ClipRangedDieFade : ClipDieFade;
        const float len = std::max(0.3f, h.clipLength(m.art, clip, v));
        const float gone = std::max(0.6f, h.clipLength(m.art, fade, v));
        m.tr.push_back({ m.t, m.t + len, m.x, m.z, m.x, m.z, m.dir, clip, v, 0, 1, 1 });
        m.t += len;
        m.tr.push_back({ m.t, m.t + gone, m.x, m.z, m.x, m.z, m.dir, fade, v, 0, 1, 0 });
        m.t += gone;
        m.dead = true;
    };

    /* Form up on both sides of the border. */
    for (int s = 0; s < 2; ++s) {
        Actor& a = *side[s];
        const int had = (int)a.figures.size();
        const int n = std::max(1, std::min<int>((int)a.unit.figures.size(),
                                                e.rounds[0].alive[s] + e.rounds[0].killed[s]));
        const float sgn = s == 0 ? -1.0f : 1.0f;
        const float gx = mx + sgn * ux * kLine, gz = mz + sgn * uz * kLine;
        const float turn = face[s] - 0.5f * kPi2;     /* the formation faces south */
        for (int f = 0; f < n; ++f) {
            Man m;
            const FigurePlace r = h.rest(a.unit, f, n, a.x, a.y);
            m.x = f < had ? a.figures[(size_t)f].back().x1 : r.x;
            m.z = f < had ? a.figures[(size_t)f].back().z1 : r.z;
            m.dir = f < had ? a.figures[(size_t)f].back().dir : r.dir;
            m.t = 0; m.dead = false; m.art = a.unit.figures[(size_t)f];
            const FigurePlace b = h.battleSlot(a.unit, f, n);
            const float bx = 0.32f * b.x, bz = 0.32f * b.z;
            guardUntil(m, 0.15f * random(), a.unit.action);
            walk(m, m.t, gx + bx * cosf(turn) + bz * sinf(turn), gz - bx * sinf(turn) + bz * cosf(turn),
                 2.6f * q, ClipGuard);
            m.dir = face[s];
            men[s].push_back(m);
        }
        a.centre.assign(1, Seg{ 0, 3.0f * q, a.centre.back().x1, a.centre.back().z1,
                                mx + sgn * ux * 0.42f, mz + sgn * uz * 0.42f, 0, 0, 0, 0, 1, 1 });
    }

    for (size_t r = 0; r < e.rounds.size(); ++r) {
        const Event::Round& round = e.rounds[r];
        const float t0 = (4.0f + 6.0f * (float)r) * q;
        const bool last = r + 1 == e.rounds.size();
        std::vector<Man*> up[2];
        int kill[2];
        for (int s = 0; s < 2; ++s) {
            for (Man& m : men[s]) if (!m.dead) up[s].push_back(&m);
            /* The highest numbers fall first: the snapshot keeps the lowest. */
            kill[s] = std::min<int>(round.killed[s], (int)up[s].size());
            if (last && round.alive[s] <= 0) kill[s] = (int)up[s].size();
            std::reverse(up[s].begin(), up[s].end());
        }
        const int guard = round.ranged ? ClipRangedGuard : ClipGuard;
        if (round.ranged) {
            for (int s = 0; s < 2; ++s) {
                for (size_t k = 0; k < up[s].size(); ++k) {
                    Man* m = up[s][k];
                    if (m->t >= t0 + 1.0f * q || up[1 - s].empty()) continue;
                    const size_t had = m->tr.size();
                    play(*m, t0 + 1.2f * q * random(), ClipRangedStrike, guard);
                    if (m->tr.size() == had || m->tr.back().clip != ClipRangedStrike) continue;
                    /* Those about to fall are first in line. */
                    const Man* at = up[1 - s][k % up[1 - s].size()];
                    m->tr.back().aimed = true; m->tr.back().ax = at->x; m->tr.back().az = at->z;
                }
            }
            for (int s = 0; s < 2; ++s)
                for (int k = 0; k < kill[s]; ++k) die(*up[s][(size_t)k], t0 + (3.0f + random()) * q, true, guard);
            continue;
        }
        const int pairs = std::min<int>(std::max(1, std::max(round.wave / 2, std::max(kill[0], kill[1]))),
                                        (int)std::min(up[0].size(), up[1].size()));
        for (int k = 0; k < pairs; ++k) {
            Man* m[2] = { up[0][(size_t)k], up[1][(size_t)k] };
            const float px = 0.5f * (m[0]->x + m[1]->x), pz = 0.5f * (m[0]->z + m[1]->z);
            const bool dies[2] = { k < kill[0], k < kill[1] };
            const float lag = 0.8f * q * random();
            for (int s = 0; s < 2; ++s) {
                const float sgn = s == 0 ? -1.0f : 1.0f;
                walk(*m[s], t0 + lag, px + sgn * ux * kReach, pz + sgn * uz * kReach, 1.2f * q, guard);
                m[s]->dir = face[s];
            }
            /* Whoever survives the exchange lands the last blow. */
            int first = dies[0] == dies[1] ? (random() < 0.5f ? 0 : 1) : dies[0] ? 0 : 1;
            const float b1 = t0 + lag + 1.5f * q, b2 = b1 + 1.9f * q;
            play(*m[first], b1, ClipStrike, guard);
            if (dies[0] && dies[1]) {
                play(*m[1 - first], b1 + 0.1f, ClipStrike, guard);
                die(*m[0], b2, false, guard); die(*m[1], b2 + 0.1f, false, guard);
                continue;
            }
            play(*m[1 - first], b1 + 0.6f * q, ClipHurt, guard);
            play(*m[1 - first], b2, ClipStrike, guard);
            if (dies[first]) die(*m[first], b2 + 1.0f * q, false, guard);
            else play(*m[first], b2 + 0.8f * q, ClipHurt, guard);
        }
        for (int s = 0; s < 2; ++s)
            for (int k = pairs; k < kill[s]; ++k) die(*up[s][(size_t)k], t0 + (3.0f + random()) * q, false, guard);
    }

    /* The survivors go back to their places, unless they are about to advance. */
    const float over = (4.0f + 6.0f * (float)e.rounds.size()) * q;
    float end = over + 2.0f * q;
    for (int s = 0; s < 2; ++s) for (Man& m : men[s]) end = std::max(end, m.t);
    for (int s = 0; s < 2; ++s) {
        Actor& a = *side[s];
        int left = 0;
        for (Man& m : men[s]) left += !m.dead;
        a.figures.clear();
        for (Man& m : men[s]) {
            if (!m.dead) guardUntil(m, end, ClipGuard);
            if (m.tr.empty()) m.tr.push_back({ 0, end, m.x, m.z, m.x, m.z, m.dir, ClipGuard, 0, 0, 1, 1 });
            a.figures.push_back(m.tr);
        }
        a.dead = left == 0;
        a.t = 0; a.end = end; a.battle = true; a.parked = false;
        a.health.assign(1, std::make_pair(0.0f, e.health[s][0]));
        for (size_t r = 0; r < e.rounds.size(); ++r) {
            const float hit = (4.0f + 6.0f * (float)r + 3.0f) * q, n = (float)e.rounds.size();
            a.health.push_back(std::make_pair(hit, a.health.back().second));
            a.health.push_back(std::make_pair(hit + 1.5f * q, e.health[s][0] + (e.health[s][1] - e.health[s][0]) * (float)(r + 1) / n));
        }
        a.fightA = std::make_pair(att.x, att.y);
        a.fightB = std::make_pair(def.x, def.y);
    }
}

void UnitActors::dropFallen(Actor& a)
{
    std::vector<Track> up;
    for (Track& t : a.figures) if (t.back().fade1 > 0.0f) up.push_back(std::move(t));
    a.figures.swap(up);
}

bool UnitActors::start(Event& e, const Hooks& h)
{
    auto a = mActors.find(e.a);
    if (e.kind == 0 || a == mActors.end()) return true;             /* not ours to show */
    if (a->second.t < a->second.end) return false;
    auto now = mUnits.find(e.a);
    if (now != mUnits.end()) a->second.unit.action = now->second.action;
    dropFallen(a->second);
    if (e.kind == 'M') {
        int waiting = 0;
        for (const Event& o : mQueue) waiting += o.kind == 'M' && o.a == e.a;
        startMove(a->second, e, h, waiting > 2 ? 0.5f : 1.0f);
    } else if (e.kind == 'A') {
        startAction(a->second, e, h);
    } else {
        auto b = mActors.find(e.b);
        if (b == mActors.end()) return true;
        if (b->second.t < b->second.end) return false;
        dropFallen(b->second);
        startBattle(a->second, b->second, e, h);
        if (e.look && a->second.battle) {
            float bx, bz;
            h.plotCentre(a->second.fightA.first, a->second.fightA.second, mLookX, mLookZ);
            h.plotCentre(a->second.fightB.first, a->second.fightB.second, bx, bz);
            mLookX = 0.5f * (mLookX + bx); mLookZ = 0.5f * (mLookZ + bz);
            mLook = e.look; mLookAt = e.a;
        }
    }
    return true;
}

int UnitActors::battleView(float& x, float& z) const
{
    auto a = mActors.find(mLookAt);
    if (!mLook || a == mActors.end() || !a->second.battle || a->second.t >= a->second.end) return 0;
    x = mLookX; z = mLookZ;
    return mLook;
}

/* Done acting: true if the snapshot can take over, else walk to where it says. */
bool UnitActors::settle(Actor& a, const UnitState& now, const Hooks& h)
{
    const int n = std::max(1, std::min(now.alive ? now.alive : (int)a.figures.size(), (int)a.unit.figures.size()));
    float cx, cz; h.plotCentre(now.x, now.y, cx, cz);
    if (hypotf(cx - a.centre.back().x1, cz - a.centre.back().z1) > 1.6f) return true;   /* moved unseen */
    std::vector<Track> next;
    bool there = true;
    float end = 0;
    for (size_t f = 0; f < a.figures.size(); ++f) {
        const Seg last = a.figures[f].back();
        if (last.fade1 <= 0.0f) continue;                        /* fell */
        if ((int)next.size() >= n) break;
        const FigurePlace p = h.rest(now, (int)next.size(), n, now.x, now.y);
        const float d = hypotf(p.x - last.x1, p.z - last.z1);
        Track tr;
        if (d > 0.02f) {
            const float secs = std::max(0.25f, std::min(1.0f, d / 0.9f));
            tr.push_back({ 0, secs, last.x1, last.z1, p.x, p.z, heading(p.x - last.x1, p.z - last.z1), ClipMove, 0, random(), 1, 1 });
            tr.push_back({ secs, secs + kTurn, p.x, p.z, p.x, p.z, p.dir, now.action, 0, random() * 3.0f, 1, 1 });
            end = std::max(end, secs + kTurn);
            there = false;
        } else {
            tr.push_back({ 0, 0, p.x, p.z, p.x, p.z, p.dir, now.action, 0, random() * 3.0f, 1, 1 });
        }
        next.push_back(tr);
    }
    if (there || next.empty()) return true;
    a.figures.swap(next);
    a.centre.assign(1, Seg{ 0, end, a.centre.back().x1, a.centre.back().z1, cx, cz, 0, 0, 0, 0, 1, 1 });
    a.x = now.x; a.y = now.y;
    a.t = 0; a.end = end; a.battle = false; a.parked = false;
    return false;
}

void UnitActors::update(float dt, const Hooks& h)
{
    for (auto& kv : mActors) kv.second.t += dt;

    /* Start what can start. Events that share a unit keep their order. */
    std::vector<Key> held;
    for (auto it = mQueue.begin(); it != mQueue.end(); ) {
        auto blocked = [&](const Key& k) { return std::find(held.begin(), held.end(), k) != held.end(); };
        const bool two = it->kind == 'B';
        if (!it->fresh && !blocked(it->a) && !(two && blocked(it->b)) && start(*it, h)) { it = mQueue.erase(it); continue; }
        held.push_back(it->a);
        if (two) held.push_back(it->b);
        ++it;
    }

    for (auto it = mActors.begin(); it != mActors.end(); ) {
        Actor& a = it->second;
        const bool waits = std::find(held.begin(), held.end(), it->first) != held.end();
        if (a.t < a.end || waits) { a.idle = 0; ++it; continue; }
        a.idle += dt;
        auto now = mUnits.find(it->first);
        bool done;
        if (now == mUnits.end()) done = true;                   /* gone from the map */
        /* The game removes the loser, or moves the winner on, a moment later. */
        else if (a.dead)         done = a.idle > 3.0f;
        else if (a.battle)       done = a.idle > 0.8f && settle(a, now->second, h);
        else                     done = settle(a, now->second, h);
        if (done) it = mActors.erase(it); else ++it;
    }
    rebuild(h);
}

void UnitActors::rebuild(const Hooks& h)
{
    mShown.clear();
    mFights.clear();
    for (auto& kv : mActors) {
        Actor& a = kv.second;
        if (a.battle) { mFights[a.fightA] = 1; mFights[a.fightB] = 1; }
        /* The flag and the light follow the latest state. */
        auto now = mUnits.find(kv.first);
        if (now != mUnits.end()) a.unit.moves = now->second.moves;
        Shown s;
        s.unit = &a.unit;
        s.battle = a.battle;
        s.health = now != mUnits.end() ? now->second.health : a.unit.health;
        if (a.battle && !a.health.empty()) {
            s.health = a.health.back().second;
            for (size_t i = 1; i < a.health.size(); ++i) if (a.t < a.health[i].first) {
                const auto& p = a.health[i-1]; const auto& n = a.health[i];
                s.health = p.second + (n.second - p.second) * (a.t - p.first) / std::max(0.001f, n.first - p.first);
                break;
            }
        }
        {
            const Seg* g = &a.centre.back();
            for (const Seg& k : a.centre) if (a.t < k.t1) { g = &k; break; }
            const float u = g->t1 > g->t0 ? std::max(0.0f, std::min(1.0f, (a.t - g->t0) / (g->t1 - g->t0))) : 1.0f;
            s.x = g->x0 + (g->x1 - g->x0) * u;
            s.z = g->z0 + (g->z1 - g->z0) * u;
        }
        for (size_t f = 0; f < a.figures.size(); ++f) {
            const Track& tr = a.figures[f];
            size_t i = 0;
            while (i + 1 < tr.size() && a.t >= tr[i].t1) ++i;
            const Seg& g = tr[i];
            const float u = g.t1 > g.t0 ? std::max(0.0f, std::min(1.0f, (a.t - g.t0) / (g.t1 - g.t0))) : 1.0f;
            Figure o;
            o.art = &a.unit.figures[f];
            o.x = g.x0 + (g.x1 - g.x0) * u;
            o.z = g.z0 + (g.z1 - g.z0) * u;
            o.opacity = g.fade0 + (g.fade1 - g.fade0) * u;
            if (o.opacity <= 0.0f) continue;
            const float in = a.t - g.t0;
            o.aimed = g.aimed; o.ax = g.ax; o.az = g.az;
            o.dir = g.dir;
            o.clip = g.clip; o.variant = g.variant; o.time = std::max(0.0f, in) + g.phase;
            o.fromClip = o.clip; o.fromVariant = o.variant; o.fromTime = o.time; o.blend = 1.0f;
            if (i > 0) {
                const Seg& b = tr[i - 1];
                if (in < kTurn) o.dir = b.dir + wrapAngle(g.dir - b.dir) * std::max(0.0f, in / kTurn);
                if (in < kBlend && (b.clip != g.clip || b.variant != g.variant)) {
                    o.fromClip = b.clip; o.fromVariant = b.variant;
                    o.fromTime = std::max(0.0f, a.t - b.t0) + b.phase;
                    o.blend = std::max(0.0f, in / kBlend);
                } else if (b.clip == g.clip && b.clip == ClipMove) {
                    /* the same stride goes on into the next plot */
                    o.time = o.fromTime = a.t + g.phase;
                }
            }
            s.figures.push_back(o);
            s.index.push_back((int)f);
        }
        if (!s.figures.empty()) mShown.push_back(std::move(s));
    }
    (void)h;
}

} // namespace cv4engine
