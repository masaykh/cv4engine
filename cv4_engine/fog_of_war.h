/* fog_of_war.h - the soft darkness over land the player has not explored.
 *
 * Retail multiplies everything on the map by one texture with four texels per
 * plot (Terrain_SplatTile.fx and friends; size measured in bts.trace) over a
 * black background. The soft edge comes from filtering.
 *
 * Values: 0 unexplored, kSeen explored but out of sight, 1 in sight. kSeen is
 * an estimate: the trace has no such plots. */
#pragma once
#include <bgfx/bgfx.h>
#include <math.h>
#include <stdint.h>
#include <vector>
#include "cv4_ipc.h"

namespace cv4engine {

class FogOfWar
{
public:
    static constexpr int   kSub  = 4;       /* texels per plot */
    static constexpr float kSeen = 0.55f;

    bool enabled = true;

    static bool revealed(const cv4_plot_snap& p) { return (p.flags & 0x02) != 0; }
    static bool visible (const cv4_plot_snap& p) { return (p.flags & 0x01) != 0; }

    /* True when fog applies: switched on, and there is something to see. A
     * player without any explored plot (observer, dead) gets the whole map. */
    bool active() const { return enabled && mAnyRevealed; }
    bool showsPlot (const cv4_plot_snap& p) const { return !active() || revealed(p); }
    bool showsUnits(const cv4_plot_snap& p) const { return !active() || visible(p); }

    /* New map state. The picture fades towards it in update(). */
    void setMap(int w, int h, const cv4_plot_snap* plots, size_t n)
    {
        if (w <= 0 || h <= 0 || n < (size_t)w * h) return;
        mAnyRevealed = false;
        for (size_t i = 0; i < (size_t)w * h; ++i) mAnyRevealed |= revealed(plots[i]);
        const int tw = w * kSub, th = h * kSub;
        std::vector<float> raw((size_t)tw * th), tmp(raw.size());
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                const cv4_plot_snap& p = plots[(size_t)(y / kSub) * w + x / kSub];
                raw[(size_t)y * tw + x] = !active() || visible(p) ? 1.0f : revealed(p) ? kSeen : 0.0f;
            }
        /* One small blur rounds the plot corners. */
        auto cl = [](int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; };
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x) {
                const float* r = &raw[(size_t)y * tw];
                tmp[(size_t)y * tw + x] = 0.25f * r[cl(x-1, tw-1)] + 0.5f * r[x] + 0.25f * r[cl(x+1, tw-1)];
            }
        mTarget.resize(raw.size());
        for (int y = 0; y < th; ++y)
            for (int x = 0; x < tw; ++x)
                mTarget[(size_t)y * tw + x] = 0.25f * tmp[(size_t)cl(y-1, th-1) * tw + x]
                                            + 0.5f  * tmp[(size_t)y * tw + x]
                                            + 0.25f * tmp[(size_t)cl(y+1, th-1) * tw + x];
        if (tw != mW || th != mH) {
            release();
            mW = tw; mH = th;
            mTex = bgfx::createTexture2D((uint16_t)tw, (uint16_t)th, false, 1, bgfx::TextureFormat::R8,
                                         BGFX_SAMPLER_U_CLAMP | BGFX_SAMPLER_V_CLAMP);
            mNow = mTarget;           /* first sight of a map: no fade */
        }
        mBusy = true;
    }

    void update(float dt)
    {
        if (!mBusy || !bgfx::isValid(mTex)) return;
        const float k = 1.0f - expf(-6.0f * dt);
        bool busy = false;
        const bgfx::Memory* mem = bgfx::alloc((uint32_t)mNow.size());
        for (size_t i = 0; i < mNow.size(); ++i) {
            const float d = mTarget[i] - mNow[i];
            if (fabsf(d) < 0.004f) mNow[i] = mTarget[i];
            else { mNow[i] += d * k; busy = true; }
            mem->data[i] = (uint8_t)(mNow[i] * 255.0f + 0.5f);
        }
        bgfx::updateTexture2D(mTex, 0, 0, 0, 0, (uint16_t)mW, (uint16_t)mH, mem);
        mBusy = busy;
    }

    bgfx::TextureHandle texture() const { return mTex; }

    void release()
    {
        if (bgfx::isValid(mTex)) bgfx::destroy(mTex);
        mTex = BGFX_INVALID_HANDLE;
        mW = mH = 0;
    }

private:
    int  mW = 0, mH = 0;
    bool mAnyRevealed = false, mBusy = false;
    std::vector<float> mTarget, mNow;
    bgfx::TextureHandle mTex = BGFX_INVALID_HANDLE;
};

} // namespace cv4engine
