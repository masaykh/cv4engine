/* layer_overlay.cpp - see layer_overlay.h.
 * SPDX-License-Identifier: Apache-2.0
 *
 * The lines (written by cv4_modhost/cv4_globe.py, lines()):
 *   LAYER  serial name option
 *   LAYERC per width palette cells     see cv4_ipc.h
 *   LAYERT number picture
 *   LAYERI sign x y rrggbb visibility picture
 *
 * The original paints the colours into the picture it lays over the far view's
 * ground and lets the graphics card smooth it. Here each plot is four cells
 * (the culture layer gives four colours for a plot, the others one), and the
 * colour runs smoothly from the middle of one cell to the next.
 *
 * A sign in the original is a round picture of 64 pixels in a ring of the
 * sign's colour, with a tail of that colour to the plot at its lower left
 * (measured on the far-view picture of issue #20; the EXE puts it together from
 * Art/Interface/PlotPicker: PickerBase, PickerArrow, the bevel and the mask).
 * A sign that is always to be seen (PLOT_INDICATOR_VISIBLE_ALWAYS: the enemy
 * units of the unit layer) stays at the window's edge when its plot is outside,
 * its tail turned towards the plot. */
#include "layer_overlay.h"
#include "live_hud.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "imgui/imgui.h"
#include <bgfx/bgfx.h>
#include <bx/math.h>

namespace cv4engine {

bgfx::TextureHandle interfaceTexture(const std::string& ref);    /* hud_renderer.cpp */

namespace {

struct Sign { int number, x, y; ImU32 colour; int visibility; std::string picture; };
struct Layer {
    int serial = -1;
    std::string name;
    int width = 0, height = 0;                   /* in cells: two for each plot, both ways */
    std::vector<ImU32> cells;                    /* empty: no colours */
    std::vector<Sign> signs;
};
struct Hit { float x, y, r; int number; };

Layer g_layer;
std::vector<Hit> g_hits;                         /* the signs drawn last */

ImTextureID texId(bgfx::TextureHandle h)
{
    ImGui::TextureBgfx tx{};
    tx.handle = h; tx.flags = IMGUI_FLAGS_ALPHA_BLEND;
    return bx::bitCast<ImTextureID>(tx);
}

ImU32 colourOf(const char* hex, bool alpha)
{
    unsigned r = 0, g = 0, b = 0, a = 255;
    if (alpha) sscanf(hex, "%2x%2x%2x%2x", &r, &g, &b, &a); else sscanf(hex, "%2x%2x%2x", &r, &g, &b);
    return IM_COL32(r, g, b, a);
}

/* The colours of the plots as cells: two by two for each plot. */
void readColours(Layer& l, const std::vector<std::string>& f, int mapW, int mapH)
{
    const int per = atoi(f[1].c_str()), width = atoi(f[2].c_str());
    const std::string& palette = f[3];
    if (per < 1 || per > 4 || width != mapW || mapW <= 0 || mapH <= 0) return;
    const size_t entry = (size_t)per * 8, entries = palette.size() / entry;
    l.width = mapW * 2; l.height = mapH * 2;
    l.cells.assign((size_t)l.width * l.height, 0);
    int plot = 0;
    for (const char* p = f[4].c_str(); *p && plot < mapW * mapH; ) {
        char* end;
        const long e = strtol(p, &end, 10);
        long run = 1;
        if (end == p) break;
        if (*end == '*') run = strtol(end + 1, &end, 10);
        p = *end == ',' ? end + 1 : end;
        for (; run > 0 && plot < mapW * mapH; --run, ++plot) {
            if (e < 1 || (size_t)e > entries) continue;
            const int x = plot % mapW, y = plot / mapW;
            for (int j = 0; j < 4; ++j) {
                /* Four colours: a square of two by two; fewer: all of the plot alike. */
                const ImU32 c = colourOf(palette.c_str() + (size_t)(e - 1) * entry + (size_t)(per == 4 ? j : 0) * 8, true);
                l.cells[(size_t)(y * 2 + (j >> 1)) * l.width + x * 2 + (j & 1)] = c;
            }
        }
    }
    /* A cell without colour beside a coloured one takes its hue, still clear: the edge
     * then fades out and does not turn dark. */
    std::vector<ImU32> out = l.cells;
    for (int y = 0; y < l.height; ++y) for (int x = 0; x < l.width; ++x) {
        if (l.cells[(size_t)y * l.width + x] >> IM_COL32_A_SHIFT) continue;
        unsigned r = 0, g = 0, b = 0, n = 0;
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            const int ax = x + dx, ay = y + dy;
            if (ax < 0 || ay < 0 || ax >= l.width || ay >= l.height) continue;
            const ImU32 c = l.cells[(size_t)ay * l.width + ax];
            if (!(c >> IM_COL32_A_SHIFT)) continue;
            r += (c >> IM_COL32_R_SHIFT) & 255; g += (c >> IM_COL32_G_SHIFT) & 255; b += (c >> IM_COL32_B_SHIFT) & 255; ++n;
        }
        if (n) out[(size_t)y * l.width + x] = IM_COL32(r / n, g / n, b / n, 0);
    }
    l.cells.swap(out);
}

/* The layer the game shows now; read again when its serial is another one. */
const Layer& layerNow(int mapW, int mapH)
{
    const std::shared_ptr<const MapView> view = liveHudView();
    int serial = -1;
    for (const auto& f : view->layer) if (f[0] == "LAYER" && f.size() >= 4) serial = atoi(f[1].c_str());
    if (serial == g_layer.serial && (g_layer.cells.empty() || g_layer.width == mapW * 2)) return g_layer;
    Layer l;
    l.serial = serial;
    std::map<int, std::string> pictures;
    if (serial >= 0) for (const auto& f : view->layer) {
        if (f[0] == "LAYER" && f.size() >= 4) l.name = f[2];
        else if (f[0] == "LAYERC" && f.size() >= 5) readColours(l, f, mapW, mapH);
        else if (f[0] == "LAYERT" && f.size() >= 3) pictures[atoi(f[1].c_str())] = f[2];
        else if (f[0] == "LAYERI" && f.size() >= 7)
            l.signs.push_back({ atoi(f[1].c_str()), atoi(f[2].c_str()), atoi(f[3].c_str()), colourOf(f[4].c_str(), false),
                                atoi(f[5].c_str()), pictures[atoi(f[6].c_str())] });
    }
    if (serial >= 0)
        fprintf(stderr, "[layer] %s: %d signs, colours %s (serial %d)\n", l.name.c_str(), (int)l.signs.size(),
                l.cells.empty() ? "none" : "yes", serial);
    g_layer = std::move(l);
    return g_layer;
}

bool toScreen(const float vp[16], float W, float H, float x, float y, float z, ImVec2& out)
{
    float o[4];
    for (int c = 0; c < 4; ++c) o[c] = x * vp[c] + y * vp[4 + c] + z * vp[8 + c] + vp[12 + c];
    if (o[3] <= 0.0001f) return false;
    out = ImVec2((0.5f + 0.5f * o[0] / o[3]) * W, (0.5f - 0.5f * o[1] / o[3]) * H);
    return true;
}

} /* namespace */

void layerOverlayTint(const float vp[16], float W, float H, int mapW, int mapH, bool farView,
                      const std::function<float(float, float)>& ground)
{
    if (!farView || mapW <= 0 || mapH <= 0) return;
    const Layer& l = layerNow(mapW, mapH);
    if (l.cells.empty() || l.width != mapW * 2 || l.height != mapH * 2) return;
    const float ox = -0.5f * mapW, oz = -0.5f * mapH;
    /* Where the middle of each cell is in the window; 0: not looked up yet, 1: behind the eye. */
    struct At { ImVec2 p; char state; };
    static std::vector<At> at;
    at.assign(l.cells.size(), At{ ImVec2(0, 0), 0 });
    auto where = [&](int x, int y) -> const At& {
        At& a = at[(size_t)y * l.width + x];
        if (!a.state) {
            const float wx = ox + (x + 0.5f) * 0.5f, wz = oz + (y + 0.5f) * 0.5f;
            a.state = toScreen(vp, W, H, wx, std::max(0.0f, ground(wx, wz)), wz, a.p) ? 2 : 1;
        }
        return a;
    };
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    for (int y = 0; y + 1 < l.height; ++y) for (int x = 0; x + 1 < l.width; ++x) {
        const ImU32 c[4] = { l.cells[(size_t)y * l.width + x], l.cells[(size_t)y * l.width + x + 1],
                             l.cells[(size_t)(y + 1) * l.width + x + 1], l.cells[(size_t)(y + 1) * l.width + x] };
        if (!((c[0] | c[1] | c[2] | c[3]) >> IM_COL32_A_SHIFT)) continue;
        const At* q[4] = { &where(x, y), &where(x + 1, y), &where(x + 1, y + 1), &where(x, y + 1) };
        if (q[0]->state != 2 || q[1]->state != 2 || q[2]->state != 2 || q[3]->state != 2) continue;
        float x0 = q[0]->p.x, x1 = x0, y0 = q[0]->p.y, y1 = y0;
        for (int i = 1; i < 4; ++i) { x0 = std::min(x0, q[i]->p.x); x1 = std::max(x1, q[i]->p.x); y0 = std::min(y0, q[i]->p.y); y1 = std::max(y1, q[i]->p.y); }
        if (x1 < 0 || y1 < 0 || x0 > W || y0 > H) continue;
        dl->PrimReserve(6, 4);
        const ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
        dl->PrimWriteIdx(base); dl->PrimWriteIdx((ImDrawIdx)(base + 1)); dl->PrimWriteIdx((ImDrawIdx)(base + 2));
        dl->PrimWriteIdx(base); dl->PrimWriteIdx((ImDrawIdx)(base + 2)); dl->PrimWriteIdx((ImDrawIdx)(base + 3));
        for (int i = 0; i < 4; ++i) dl->PrimWriteVtx(q[i]->p, white, c[i]);
    }
}

void layerOverlaySigns(const float vp[16], float W, float H, int mapW, int mapH, bool farView,
                       const std::function<float(float, float)>& ground)
{
    g_hits.clear();
    if (mapW <= 0 || mapH <= 0) return;
    const Layer& l = layerNow(mapW, mapH);
    if (l.signs.empty()) return;
    const float ox = -0.5f * mapW, oz = -0.5f * mapH;
    const float d = 64.0f * std::max(1.0f, std::min(W / 1920.0f, H / 1080.0f)), r = d * 0.5f;
    struct Shown { ImVec2 c, tip; const Sign* s; bool edge; };
    std::vector<Shown> shown;
    for (const Sign& s : l.signs) {
        if (s.x < 0 || s.y < 0 || s.x >= mapW || s.y >= mapH) continue;
        /* PlotIndicatorVisibilityFlags: 0 always, 1 only in the window, 2 only outside it,
         * 3 only on the globe, 4 never. */
        if (s.visibility == 4 || (s.visibility == 3 && !farView)) continue;
        const float x = ox + s.x + 0.5f, z = oz + s.y + 0.5f;
        ImVec2 p;
        const bool front = toScreen(vp, W, H, x, std::max(0.0f, ground(x, z)), z, p);
        const bool inside = front && p.x >= 0 && p.y >= 0 && p.x <= W && p.y <= H;
        if (inside) {
            if (s.visibility == 2) continue;
            shown.push_back({ ImVec2(p.x + r, p.y - r), p, &s, false });
        } else if (s.visibility == 0 || s.visibility == 2) {
            if (!front) continue;                /* behind the eye: no side of the window is its own */
            const float m = r + 6;
            shown.push_back({ ImVec2(std::min(std::max(p.x, m), W - m), std::min(std::max(p.y, m), H - m)), p, &s, true });
        }
    }
    /* Those further up are further away: drawn first. */
    std::stable_sort(shown.begin(), shown.end(), [](const Shown& a, const Shown& b) { return a.c.y < b.c.y; });
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (const Shown& q : shown) {
        const ImU32 colour = q.s->colour;
        const ImVec2 c = q.c;
        /* The tail: to the plot at the lower left, or towards a plot outside the window. */
        float ax = -0.7071f, ay = 0.7071f;
        if (q.edge) {
            const float dx = q.tip.x - c.x, dy = q.tip.y - c.y, len = sqrtf(dx * dx + dy * dy);
            if (len > 0.01f) { ax = dx / len; ay = dy / len; }
        }
        const float reach = q.edge ? r * 1.28f : r * 1.45f, half = r * 0.72f;
        const ImVec2 tip(c.x + ax * reach, c.y + ay * reach);
        const ImVec2 a(c.x + ax * r * 0.55f - ay * half, c.y + ay * r * 0.55f + ax * half);
        const ImVec2 b(c.x + ax * r * 0.55f + ay * half, c.y + ay * r * 0.55f - ax * half);
        dl->AddTriangleFilled(tip, a, b, colour);
        dl->AddTriangle(tip, a, b, IM_COL32(0, 0, 0, 110), 1.0f);
        dl->AddCircleFilled(c, r, colour, 48);
        dl->AddCircle(c, r, IM_COL32(0, 0, 0, 140), 48, 1.0f);
        const float in = r * 0.89f;
        dl->AddCircleFilled(c, in, IM_COL32(0, 0, 0, 255), 48);
        const bgfx::TextureHandle t = q.s->picture.empty() ? bgfx::TextureHandle(BGFX_INVALID_HANDLE) : interfaceTexture(q.s->picture);
        if (bgfx::isValid(t)) dl->AddImageRounded(texId(t), ImVec2(c.x - in, c.y - in), ImVec2(c.x + in, c.y + in), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, in);
        g_hits.push_back({ c.x, c.y, r, q.s->number });
    }
}

std::string layerOverlayHelp(float mx, float my, const std::string& other)
{
    /* The one drawn last lies on top. 100004: cv4_globe.HELP, a sign's help text. */
    for (size_t i = g_hits.size(); i-- > 0; ) {
        const Hit& h = g_hits[i];
        if ((mx - h.x) * (mx - h.x) + (my - h.y) * (my - h.y) <= h.r * h.r)
            return "ui\thelp\t100004\t" + std::to_string(h.number) + "\t0";
    }
    return other;
}

} /* namespace cv4engine */
