/* view_math.h - the retail Civ4 camera and scale constants, in one place.
 *
 * Sources: references/bts.trace (projection terms, unit matrices) and the
 * game's GlobalDefines.xml. See reports/Civ4 visual parity roadmap.md,
 * "The constants to code against".
 *
 * Our world uses 1.0 per plot, retail uses 180. Camera distances here are in
 * plots; multiply by kUnitsPerPlot to compare with a retail number. */
#pragma once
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

} // namespace cv4engine
