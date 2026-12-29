/* terrain_height.h - the raised ground surface, shared by the terrain mesh and
 * everything that stands on it.
 *
 * Retail builds a real heightmap with 8x8 quads per plot. Its generator is
 * unknown, so this one is an approximation tuned to what a retail trace
 * measured (plot = 180 units): seabed 0.21 plots below land, hills 0.15-0.3
 * above it, peaks rising well past that.
 *
 * Coordinates are engine world units: 1.0 per plot, map centred on the origin,
 * +x east, +z north. The lattice covers half a plot more than the map on each
 * side, which is exactly what the terrain mesh draws. */
#pragma once
#include <algorithm>
#include <math.h>
#include <stdint.h>
#include <vector>
#include "cv4_ipc.h"

namespace cv4engine {

class TerrainHeight
{
public:
    static constexpr float kSeabed = -0.20f;
    static constexpr float kHill   =  0.27f;
    static constexpr float kPeak   =  0.78f;
    static constexpr float kWater  = -14.5f / 180.0f;   /* the sea's surface; measured in retail */

    /* Returns true if the surface changed. */
    bool build(int w, int h, const cv4_plot_snap* plots)
    {
        std::vector<uint8_t> types((size_t)w * h);
        for (size_t i = 0; i < types.size(); ++i) types[i] = plots[i].plotType;
        if (w == mW && h == mH && types == mTypes) return false;
        mW = w; mH = h; mTypes.swap(types);
        mSub = (w * h <= 9000) ? 8 : 4;       /* keep huge maps affordable */
        mNX = (w + 1) * mSub + 1;
        mNZ = (h + 1) * mSub + 1;
        mY.resize((size_t)mNX * mNZ);
        for (int j = 0; j < mNZ; ++j)
            for (int i = 0; i < mNX; ++i)
                mY[(size_t)j * mNX + i] =
                    shape((float)i / mSub - 0.5f, (float)j / mSub - 0.5f);
        return true;
    }

    int   sub()  const { return mSub; }
    int   nodesX() const { return mNX; }
    int   nodesZ() const { return mNZ; }
    float originX() const { return -0.5f * mW - 0.5f; }
    float originZ() const { return -0.5f * mH - 0.5f; }
    const std::vector<float>& nodes() const { return mY; }
    float node(int i, int j) const
    {
        i = std::max(0, std::min(mNX - 1, i));
        j = std::max(0, std::min(mNZ - 1, j));
        return mY[(size_t)j * mNX + i];
    }

    /* What things stand on: the ground, or the water where that is higher. */
    float at(float x, float z) const { return std::max(ground(x, z), kWater); }
    /* Ground height at a world position, on the same triangles the mesh uses. */
    float ground(float x, float z) const
    {
        if (mY.empty()) return 0.0f;
        const float fx = (x - originX()) * mSub, fz = (z - originZ()) * mSub;
        const int i = (int)floorf(fx), j = (int)floorf(fz);
        const float u = fx - i, v = fz - j;
        const float a = node(i, j), c = node(i + 1, j + 1);
        if (u >= v) { const float b = node(i + 1, j); return a + u * (b - a) + v * (c - b); }
        const float d = node(i, j + 1);
        return a + v * (d - a) + u * (c - d);
    }

private:
    static float smooth(float a, float b, float x)
    {
        x = std::max(0.0f, std::min(1.0f, (x - a) / (b - a)));
        return x * x * (3.0f - 2.0f * x);
    }
    static float hash(int x, int y)
    {
        uint32_t n = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
        n = (n ^ (n >> 13)) * 1274126177u;
        return (float)((n ^ (n >> 16)) & 0xffff) / 65535.0f;
    }
    static float noise(float x, float y)
    {
        const int i = (int)floorf(x), j = (int)floorf(y);
        const float u = smooth(0, 1, x - i), v = smooth(0, 1, y - j);
        const float a = hash(i, j) * (1 - u) + hash(i + 1, j) * u;
        const float b = hash(i, j + 1) * (1 - u) + hash(i + 1, j + 1) * u;
        return a * (1 - v) + b * v;
    }
    uint8_t type(int x, int y) const
    {
        x = std::max(0, std::min(mW - 1, x));
        y = std::max(0, std::min(mH - 1, y));
        return mTypes[(size_t)y * mW + x];
    }

    /* px,pz: plot coordinates, plot (x,y) spans [x,x+1) with its centre at +0.5. */
    float shape(float px, float pz) const
    {
        /* Blend between the four nearest plot centres. */
        const float gx = px - 0.5f, gz = pz - 0.5f;
        const int i = (int)floorf(gx), j = (int)floorf(gz);
        const float u = gx - i, v = gz - j;
        const float w[4] = { (1-u)*(1-v), u*(1-v), (1-u)*v, u*v };
        float water = 0.0f, high = 0.0f;
        for (int k = 0; k < 4; ++k) {
            const uint8_t t = type(i + (k & 1), j + (k >> 1));
            if (t == 3) water += w[k];
            if (t <= 1) high  += w[k];
        }
        const float n1 = noise(px * 2.6f, pz * 2.6f);
        const float n2 = noise(px * 5.7f + 31.0f, pz * 5.7f + 17.0f);

        float y = 0.018f * (n1 - 0.5f) * (1.0f - water);      /* gentle roll */
        y += kSeabed * smooth(0.45f, 0.95f, water);
        /* Hills: several rounded knobs rather than one dome; neighbours merge. */
        const float hill = kHill * smooth(0.22f, 0.95f, high)
                         * (0.55f + 0.65f * n1 + 0.25f * n2);
        /* Peaks: a cone with hollow flanks and a ragged outline. */
        float peak = 0.0f;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = (int)floorf(px) + dx, cy = (int)floorf(pz) + dy;
                if (cx < 0 || cy < 0 || cx >= mW || cy >= mH || type(cx, cy) != 0) continue;
                const float ox = px - (cx + 0.5f) + 0.16f * (hash(cx, cy) - 0.5f);
                const float oz = pz - (cy + 0.5f) + 0.16f * (hash(cy + 91, cx) - 0.5f);
                const float d = sqrtf(ox * ox + oz * oz) + 0.13f * (n2 - 0.5f);
                const float c = std::max(0.0f, 1.0f - d / 0.70f);
                peak = std::max(peak, kPeak * (0.85f + 0.3f * hash(cx + 7, cy + 3))
                                      * powf(c, 1.35f));
            }
        /* Smooth maximum, so a peak grows out of its hills without a crease. */
        const float k = 0.10f, m = std::max(k - fabsf(hill - peak), 0.0f) / k;
        return y + std::max(hill, peak) + m * m * k * 0.25f;
    }

    int mW = 0, mH = 0, mSub = 8, mNX = 0, mNZ = 0;
    std::vector<uint8_t> mTypes;
    std::vector<float>   mY;
};

} // namespace cv4engine
