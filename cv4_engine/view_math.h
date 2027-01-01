/* view_math.h - the retail Civ4 camera and scale constants, in one place.
 *
 * Sources: references/bts.trace (projection terms, unit matrices) and the
 * game's GlobalDefines.xml. See reports/Civ4 visual parity roadmap.md,
 * "The constants to code against".
 *
 * Our world uses 1.0 per plot, retail uses 180. Camera distances here are in
 * plots; multiply by kUnitsPerPlot to compare with a retail number. */
#pragma once
#include <algorithm>
#include <bx/math.h>
#include <math.h>

namespace cv4engine {

constexpr float kUnitsPerPlot    = 180.0f;   /* PLOT_SIZE */
constexpr float kPi              = 3.14159265358979f;

constexpr float kCameraPitchDeg  = 32.97f;   /* below the horizontal */
constexpr float kCameraDiagFov   = 42.0f;    /* measured corner to corner */
constexpr float kCameraOffCentre = 0.3100962f; /* look-at point sits above screen centre */
constexpr float kCameraNear      = 30.28f / kUnitsPerPlot;
constexpr float kCameraDefault   = 2200.0f / kUnitsPerPlot;  /* START_DISTANCE */
constexpr float kCameraTravel    = 3000.0f / kUnitsPerPlot;  /* MAX_TRAVEL_DISTANCE: farther than this it jumps */
constexpr float kCameraBattle    =  900.0f / kUnitsPerPlot;  /* BATTLE_ZOOM_IN_DISTANCE */
constexpr float kCameraMin       =  700.0f / kUnitsPerPlot;  /* MIN_DISTANCE */

/* Retail multiplies every bonus and improvement model by this. */
constexpr float kPropScale       = 0.9f;

/* Vertical focal term (P22) for an aspect ratio, given a diagonal FOV. */
inline float retailFocalY(float aspect)
{
    return sqrtf(1.0f + aspect * aspect) / tanf(kCameraDiagFov * 0.5f * kPi / 180.0f);
}

/* Left-handed projection matching retail's P11, P22 and vertical offset. */
inline void retailProjection(float* proj, float aspect, float zfar, bool homogeneousDepth)
{
    const float fovyDeg = 2.0f * atanf(1.0f / retailFocalY(aspect)) * 180.0f / kPi;
    bx::mtxProj(proj, fovyDeg, aspect, kCameraNear, zfar, homogeneousDepth);
    proj[9] += kCameraOffCentre;   /* clip.y += z * offset; w = z */
}

/* Linear between retail's (distance, scale) key points. */
inline float zoomKeys(const float (&key)[4][2], float distPlots)
{
    const float d = distPlots * kUnitsPerPlot;
    if (d <= key[0][0]) return key[0][1];
    for (int i = 1; i < 4; ++i)
        if (d <= key[i][0]) {
            const float t = (d - key[i-1][0]) / (key[i][0] - key[i-1][0]);
            return key[i-1][1] + t * (key[i][1] - key[i-1][1]);
        }
    return key[3][1];
}

/* Units and flags grow as the camera pulls back so they stay readable. Input
 * is the logical camera distance in plots (CIV4DetailManager.xml UNIT_SCALE,
 * FLAG_SCALE). */
inline float unitZoomScale(float distPlots)
{
    static const float key[4][2] = {
        { 700.0f, 1.0f }, { 1500.0f, 1.3f }, { 3000.0f, 1.6f }, { 5000.0f, 2.0f } };
    return zoomKeys(key, distPlots);
}
inline float flagZoomScale(float distPlots)
{
    static const float key[4][2] = {
        { 700.0f, 0.6f }, { 1500.0f, 0.7f }, { 3000.0f, 0.9f }, { 5000.0f, 1.2f } };
    return zoomKeys(key, distPlots);
}

/* The city name bar: its size, and how far it hangs to the south of the city in
 * game units (CITYBILLBOARD_SCALE, CITYBILLBOARD_RADIUS). */
inline float cityBarScale(float distPlots)
{
    static const float key[4][2] = {
        { 700.0f, 1.5f }, { 2500.0f, 1.0f }, { 6000.0f, 0.67f }, { 6001.0f, 0.67f } };
    return zoomKeys(key, distPlots);
}
inline float cityBarOffset(float distPlots)
{
    static const float key[4][2] = {
        { 700.0f, 90.0f }, { 5000.0f, 35.0f }, { 5001.0f, 35.0f }, { 5002.0f, 35.0f } };
    return zoomKeys(key, distPlots);
}

/* The globe of the far view. From 6400 units out (DF_GLOBE_MORPH, CIV4DetailManager.xml) the
 * original rolls a map that wraps one way into part of a barrel: its code at 0x4519f0 (maps
 * that wrap east-west) and 0x4510e0 (north-south), with the strength 0.43 * the fader (0x46baf0).
 *   across the wrap:   the map's width W covers the angle 2 pi m of a circle of radius R = W / (2 pi m)
 *   along the other:   an arc of 0.7 pi m in all, of radius H / (0.7 pi m), bulging outwards in the
 *                      middle, made smaller where the bulge would pass R * f (0x4526d0, 0x4507e0)
 *   heights:           along the surface's normal
 * and the barrel touches the flat map at the point looked at, so that point stays where it is
 * (the original moves its camera instead, 0x4675d0: the same picture).
 * Positions are in plots, the map centred on the origin. The same sums are in shaders/globe.sh. */
struct Globe
{
    /* [0] x: 0 flat, 1 rolled about the north-south line, 2 about the east-west line; y: 1/R; z: R; w: the arc's radius
     * [1] x: arc angle per plot, y: cos and z: sin of half the arc, w: half the arc
     * [2] xy: half the map's size, across and along
     * [3] where the point looked at lies on the barrel
     * [4..6] east, up and north there; w of them: the point looked at, on the flat map */
    float u[7][4] = {};

    bool on() const { return u[0][0] > 0.5f; }

    /* Height included; `across` is counted from the map's edge. */
    void surface(float across, float h, float along, float out[3]) const
    {
        const float a = across * u[0][1], b = along * u[1][0] - u[1][3];
        const float sa = sinf(a), ca = cosf(a), sb = sinf(b), cb = cosf(b), half = sinf(0.5f * a);
        const float dr = u[0][3] * (cb - u[1][1]) + h * cb;
        out[0] = (u[0][2] + dr) * sa;
        out[1] = dr * ca - 2.0f * u[0][2] * half * half;
        out[2] = u[0][3] * (sb + u[1][2]) + h * sb;
    }

    /* m: 0.43 * DF_GLOBE_MORPH; the map's size; the point looked at; which way the map wraps. */
    void set(float m, float mapW, float mapH, float lookX, float lookZ, bool wrapsNorthSouth)
    {
        *this = Globe();
        if (m <= 1e-5f || mapW <= 0.0f || mapH <= 0.0f) return;
        const float W = wrapsNorthSouth ? mapH : mapW, H = wrapsNorthSouth ? mapW : mapH;
        const float fx = wrapsNorthSouth ? lookZ : lookX, fz = wrapsNorthSouth ? lookX : lookZ;
        const float R = W / (2.0f * kPi * m), k = 0.7f * kPi * m;
        const float f = std::max(0.1f, std::min(2.0f, 0.209424f - 0.005584f * (W / H - 1.0f)));
        const float bulge = H / k * (1.0f - cosf(0.5f * k));
        const float s = std::max(0.01f, std::min(1.0f, R * f / bulge));
        u[0][0] = wrapsNorthSouth ? 2.0f : 1.0f; u[0][1] = 1.0f / R; u[0][2] = R; u[0][3] = s * H / k;
        u[1][0] = k / H; u[1][1] = cosf(0.5f * k); u[1][2] = sinf(0.5f * k); u[1][3] = 0.5f * k;
        u[2][0] = 0.5f * W; u[2][1] = 0.5f * H;
        surface(fx + 0.5f * W, 0.0f, fz + 0.5f * H, u[3]);
        const float a = (fx + 0.5f * W) / R, b = (fz + 0.5f * H) * k / H - 0.5f * k;
        const float sa = sinf(a), ca = cosf(a), sb = sinf(b), cb = cosf(b);
        const float east[3] = { ca, -sa, 0.0f }, up[3] = { cb * sa, cb * ca, sb }, north[3] = { -sb * sa, -sb * ca, cb };
        for (int i = 0; i < 3; ++i) { u[4][i] = east[i]; u[5][i] = up[i]; u[6][i] = north[i]; }
        u[4][3] = fx; u[5][3] = 0.0f; u[6][3] = fz;
    }

    /* A place of the flat world, on the barrel. The world goes round: the place is taken in
     * the copy of the world that is nearest to the point looked at. */
    void bend(float& x, float& y, float& z) const
    {
        if (!on()) return;
        const bool turned = u[0][0] > 1.5f;
        float g[3];
        const float wide = 2.0f * u[2][0], rel = (turned ? z : x) - u[4][3];
        surface(rel - wide * floorf(rel / wide + 0.5f) + u[4][3] + u[2][0], y, (turned ? x : z) + u[2][1], g);
        for (int i = 0; i < 3; ++i) g[i] -= u[3][i];
        const float e = u[4][3] + g[0] * u[4][0] + g[1] * u[4][1] + g[2] * u[4][2];
        const float n = u[6][3] + g[0] * u[6][0] + g[1] * u[6][1] + g[2] * u[6][2];
        y = g[0] * u[5][0] + g[1] * u[5][1] + g[2] * u[5][2];
        x = turned ? n : e; z = turned ? e : n;
    }
};

/* The ice caps that close the globe's two open ends (issue #20). The original makes its caps
 * itself; their exact curve has not been read, so this one is ours: a piece of a ball that
 * takes over the land's slope at the map's edge and ends level at the pole, which keeps the
 * world from becoming an egg. `end`: 0 the low edge (south, or west on a world that goes round
 * the other way), 1 the other. `angle`: round the axis, as Globe::surface counts it from the
 * map's edge. `beyond`: along the surface from the map's edge towards the pole, in plots;
 * less than 0 is on the map itself. Place and way out come in the flat world's terms, like
 * Globe::bend's. */
inline float globeCapReach(const Globe& g)
{
    return g.u[0][2] / cosf(g.u[1][3]) * (0.5f * kPi - g.u[1][3]);
}
inline void globeCap(const Globe& g, int end, float angle, float beyond, float lift, float pos[3], float normal[3])
{
    const float R = g.u[0][2], half = g.u[1][3], ball = R / cosf(half);
    float p[3], n[3];
    if (beyond < 0.0f) {
        const float along = end ? 2.0f * g.u[2][1] + beyond : -beyond;
        float q[3];
        g.surface(angle * R, lift, along, p);
        g.surface(angle * R, lift + 0.05f, along, q);
        for (int i = 0; i < 3; ++i) n[i] = (q[i] - p[i]) / 0.05f;
    } else {
        const float f = std::min(0.5f * kPi, half + beyond / ball), cf = cosf(f), sf = sinf(f);
        const float rho = (ball + lift) * cf, up = ball * (sf - g.u[1][2]) + lift * sf;
        p[0] = rho * sinf(angle); p[1] = rho * cosf(angle) - R;
        p[2] = end ? 2.0f * g.u[0][3] * g.u[1][2] + up : -up;
        n[0] = cf * sinf(angle); n[1] = cf * cosf(angle); n[2] = end ? sf : -sf;
    }
    const bool turned = g.u[0][0] > 1.5f;
    float e = g.u[4][3], y = 0.0f, north = g.u[6][3], ne = 0.0f, ny = 0.0f, nn = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const float d = p[i] - g.u[3][i];
        e += d * g.u[4][i]; y += d * g.u[5][i]; north += d * g.u[6][i];
        ne += n[i] * g.u[4][i]; ny += n[i] * g.u[5][i]; nn += n[i] * g.u[6][i];
    }
    pos[0] = turned ? north : e; pos[1] = y; pos[2] = turned ? e : north;
    normal[0] = turned ? nn : ne; normal[1] = ny; normal[2] = turned ? ne : nn;
}
/* How far a pole lies from the point looked at, seen from above, along the globe's axis. */
inline float globePoleAhead(const Globe& g, int end)
{
    float p[3], n[3];
    globeCap(g, end, (g.u[4][3] + g.u[2][0]) * g.u[0][1], globeCapReach(g), 0.0f, p, n);
    const float along = (g.u[0][0] > 1.5f ? p[0] : p[2]) - g.u[6][3];
    return end ? along : -along;
}

} // namespace cv4engine
