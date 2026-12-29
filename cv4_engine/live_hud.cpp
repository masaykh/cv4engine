// live_hud.cpp — see live_hud.h
#include "theme.h"
#include "live_hud.h"
#include "nif_model.h"
#include <deque>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "imgui/imgui.h"
#include <bgfx/bgfx.h>
#include <bx/math.h>
#include "asset_roots.h"

extern bgfx::TextureHandle load_texture_from_file(const char* path, uint32_t* w, uint32_t* h);

namespace cv4engine {

/* hud_renderer.cpp: "path" or "path|cols|rows|col|row"; loose file or in a .fpk. */
bgfx::TextureHandle interfaceTexture(const std::string& ref);
/* main.cpp */
void drawMinimap(ImDrawList* dl, float x0, float y0, float x1, float y1);

ImFont* interfaceFont()
{
    static ImFont* font = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        for (const std::string& root : defaultAssetRoots()) {
            const std::string p = root + "/Resource/Fonts/sylfaen.ttf";
            FILE* f = fopen(p.c_str(), "rb");
            if (!f) continue;
            fclose(f);
            font = ImGui::GetIO().Fonts->AddFontFromFileTTF(p.c_str(), 16.0f);
            break;
        }
        fprintf(stderr, "[hud] interface font: %s\n", font ? "Sylfaen" : "not found, using the default");
    }
    return font ? font : ImGui::GetFont();
}

namespace {

struct Widget {
    char kind = 0;
    std::string name, tex, extra, text;
    float x = 0, y = 0, w = 0, h = 0;
    int widget = -1, d1 = -1, d2 = -1;
    bool enabled = true, on = false, clicks = false, hovers = false;
    int just = 1, font = 1;
};
struct Part {                                    /* of a pop-up window */
    int index = 0; char kind = 0;
    int widget = -1, d1 = -1, d2 = -1, just = 1;
    bool on = false;
    std::string tex, text;
};
struct Hud {
    std::string raw;
    bool quit = false, mouse = false, hover = false;     /* mouse: a script asks where it is; hover: it handles all input */
    bool part = false;                           /* the "screen" is the main interface's own lists that scroll */
    int popupEsc = -1;                          /* the item Escape stands for */
    int popup = 0; bool popupOk = false;         /* serial, 0 = none */
    std::vector<Part> parts;
    int helpSeq = 0; float helpX = 0, helpY = 0, helpW = 350;
    std::string help;
    int w = 1296, h = 759, mode = 0, me = -1;
    std::vector<std::pair<int, int>> selected;
    std::vector<Widget> widgets;
    struct Msg { int id, seconds; ImU32 color; std::string text; };
    std::vector<Msg> messages;
    bool city = false; int cityX = 0, cityY = 0;
    std::vector<CityPlot> plots;
    std::vector<MapSign> signs;
    MapView view;
    int look = 0, lookX = 0, lookY = 0;
    bool over = false;                           /* the screen is a window over the map */
    bool beside = false;                         /* map and interface stay in use around it */
    std::vector<MapMark> marks;
    int aimX = -1, aimY = -1;                    /* the plot such a screen wants marked */
    bool world = false;                          /* the map stays in sight around the screen */
    int screen = 0;                              /* serial of the open screen, 0 = none */
    float sx = 0, sy = 0, sw = 0, sh = 0;
    std::vector<Widget> onScreen;
};

std::mutex g_mu;
std::shared_ptr<const Hud> g_hud = std::make_shared<Hud>();
std::shared_ptr<const Hud> current() { std::lock_guard<std::mutex> lk(g_mu); return g_hud; }

/* Where each widget was last drawn, in window pixels. */
struct Hit { const Widget* w; float x0, y0, x1, y1; float left = 0, k = 1; };
std::shared_ptr<const Hud> g_drawn;          /* keeps Hit::w alive */
std::vector<Hit> g_hits;

/* The pop-up as drawn, in window pixels. item: Part::index, -1 = OK. */
struct PopHit { int item; bool keepsOpen; float x0, y0, x1, y1; const Part* p; bool grey = false; };
std::vector<PopHit> g_popHits;
ImVec4 g_popRect;
bool  g_popShown = false;
int   g_popAnswered = 0;                         /* serial already clicked away */
int   g_popSerial = 0;
float g_popScroll = 0, g_popMaxScroll = 0;
/* Text boxes of the open pop-up: part index -> text. */
struct Edit { std::string text; int most; bool fresh; };
std::map<int, Edit> g_edits;
int g_editing = -1;
std::map<int, double> g_msgSince;                /* message id -> when first drawn */

/* The open screen. */
int g_scrSerial = 0, g_scrClosed = 0;            /* last one drawn; one closed here already */
std::vector<Hit> g_scrHits;
std::vector<ImVec4> g_scrPanels;                 /* of a screen beside the map: no clicks through them */
bool g_onBeside = false;                         /* the mouse is on such a screen */
std::map<std::string, int> g_scrChosen;           /* list -> its chosen row */
std::map<std::string, ImVec2> g_scrScroll;       /* area -> how far it is scrolled */
struct Area { std::string name; float x0, y0, x1, y1, moreX, moreY, k; };
std::vector<Area> g_areas;                       /* as drawn; more: how far it can scroll */
struct Bar { std::string name; bool across; float x0, y0, x1, y1, more; };
std::vector<Bar> g_bars;
std::string g_dragName; bool g_dragAcross = false, g_dragging = false;
std::string g_dropOpen; int g_dropFirst = 0;     /* the pull-down that is open */
struct DropHit { int item; float x0, y0, x1, y1; };
std::vector<DropHit> g_dropHits;
std::string g_boxName, g_boxText, g_boxSent;     /* the text box being typed in */
int g_boxMost = 60;
std::string g_overNow, g_overTold;               /* widget the script hears about */
bgfx::TextureHandle g_filmPicture = BGFX_INVALID_HANDLE;
float g_filmAspect = 4.f / 3; int g_filmOver = 0;       /* g_filmOver: the serial of the one that ended */
bool screenShown(const Hud& h) { return h.screen != 0 && h.screen != g_scrClosed; }

/* What the mouse rests on, and the help asked for it. */
std::string g_helpKey;
double g_helpSince = 0;
int    g_helpSeq = 0;
bool   g_helpAsked = false;

std::vector<std::string> split(const std::string& s, char sep)
{
    std::vector<std::string> out(1);
    for (char c : s) if (c == sep) out.emplace_back(); else out.back() += c;
    return out;
}

// ── Text icons ─────────────────────────────────────────────────────────────

/* GameFont.tga: rows of cells below the letters. A cell ends at the column
 * holding a cyan pixel; a few marks are missing, so gaps are filled with the
 * usual width. Rows: 0 yields, 1 commerces, 3 religions, 4 corporations,
 * 9-10 symbols, 11-12 bonuses. */
struct IconSheet {
    bgfx::TextureHandle tex = BGFX_INVALID_HANDLE;
    int width = 1, height = 1, top = 0, pitch = 0;
    enum { ROWS = 48 };
    std::vector<std::pair<int, int>> cells[ROWS];    /* x, width */
    bool ok = false;

    void load(const char* file, int top_, int pitch_, int cell)
    {
        top = top_; pitch = pitch_;
        for (const std::string& root : defaultAssetRoots()) {
            const std::string p = root + "/Assets/res/Fonts/" + file;
            FILE* f = fopen(p.c_str(), "rb");
            if (!f) continue;
            uint8_t hd[18] = {};
            std::vector<uint8_t> px;
            bool read = fread(hd, 18, 1, f) == 1 && hd[2] == 2 && hd[16] == 32;
            if (read) {
                width = hd[12] | hd[13] << 8; height = hd[14] | hd[15] << 8;
                px.resize((size_t)width * height * 4);
                read = fseek(f, hd[0], SEEK_CUR) == 0 && fread(px.data(), px.size(), 1, f) == 1;
            }
            fclose(f);
            if (!read) continue;
            const bool topDown = (hd[17] & 0x20) != 0;
            for (int r = 0; r < ROWS && top + r * pitch < height; ++r) {
                int from = 0;
                for (int x = 0; x < width; ++x) {
                    bool mark = false;
                    for (int k = 0; k < pitch && !mark; ++k) {
                        const int y = top + r * pitch + k;
                        if (y >= height) break;
                        const uint8_t* c = &px[((size_t)(topDown ? y : height - 1 - y) * width + x) * 4];
                        mark = c[0] == 255 && c[1] == 255 && c[2] == 0 && c[3] == 0;
                    }
                    if (!mark) continue;
                    while (x - from > cell * 3 / 2) { cells[r].push_back({from, cell}); from += cell + 1; }
                    if (x > from) cells[r].push_back({from, x - from});
                    from = x + 1;
                }
                while (from + cell < width) { cells[r].push_back({from, cell}); from += cell + 1; }
            }
            uint32_t tw = 0, th = 0;
            tex = load_texture_from_file(p.c_str(), &tw, &th);
            ok = bgfx::isValid(tex);
            break;
        }
        fprintf(stderr, "[hud] text icons %s: %s\n", file, ok ? "loaded" : "MISSING");
    }
};

const IconSheet& iconSheet(bool small)
{
    static IconSheet s[2];
    static bool tried = false;
    if (!tried) {
        tried = true;
        s[0].load("GameFont.tga", 72, 21, 21);
        s[1].load("GameFont_75.tga", 56, 17, 16);
    }
    return s[small ? 1 : 0];
}

/* Character code -> cell, for the codes modhost has the DLL hand out:
 * assignFontIds(8483, 25) for the info classes, 9000 + n for symbols. The
 * original's sheet has 25 cells in a row; AoE's has wide rows in another order. */
bool iconCell(const IconSheet& sh, unsigned c, int& row, int& col)
{
    const bool wide = sh.width > sh.pitch * 40;
    /* Caveman2Cosmos: 25 in a row too, but far more rows, and the DLL numbers
     * every cell of the sheet by its place. */
    if (!wide && sh.height > sh.pitch * 25) {
        if (c < 8483 || c >= 8475 + 25 * IconSheet::ROWS) return false;
        row = (int)(c - 8475) / 25; col = (int)(c - 8475) % 25 - (row == 0 ? 8 : 0);
        return true;
    }
    if (!wide) {
        if (c >= 8483 && c < 8900) { row = (int)(c - 8475) / 25; col = (int)(c - 8475) % 25 - (row == 0 ? 8 : 0); }
        else if (c >= 9000 && c < 9100) { row = 8 + (int)(c - 9000) / 25; col = (int)(c - 9000) % 25; }
        else return false;
        if (row > 12 || (c < 9000 && row > 7)) row = -1;
        return true;
    }
    if      (c >= 8483 && c < 8486) { row = 0; col = c - 8483; }
    else if (c >= 8500 && c < 8504) { row = 1; col = c - 8500; }
    else if (c >= 8550 && c < 8642) { row = 3; col = c - 8550; }
    else if (c >= 8642 && c < 8725) { row = 4; col = c - 8642; }
    else if (c >= 8725 && c < 8900) { col = c - 8725; row = 11 + col / 92; col %= 92; }
    else if (c >= 9000 && c < 9025) { row = 9; col = c - 9000; }
    else if (c >= 9025 && c < 9039) { row = 10; col = c - 9025; }
    else return c >= 9039 && c < 9100 ? (row = -1, true) : false;   /* no picture */
    return true;
}

// ── Text ───────────────────────────────────────────────────────────────────

struct Run { std::string s; int row = -1, col = 0; float px = 16; ImU32 color = 0; bool bold = false; std::string link; float w = 0; };
/* Links to the Civilopedia as drawn in the open screen, in window pixels. */
struct LinkHit { std::string to; float x0, y0, x1, y1; };
std::vector<LinkHit> g_linkHits;
bool g_linksOn = false;
struct Line { std::vector<Run> runs; float w = 0, h = 0; };

unsigned nextChar(const std::string& s, size_t& i)
{
    const unsigned char c = (unsigned char)s[i++];
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    unsigned v = more == 3 ? c & 7 : more == 2 ? c & 15 : more == 1 ? c & 31 : c;
    while (more-- && i < s.size()) v = v << 6 | ((unsigned char)s[i++] & 63);
    return v;
}

float fontPixels(int n) { return n <= 1 ? 12.f : n == 2 ? 14.f : n == 3 ? 16.f : 22.f; }

/* Civ4 markup to lines of runs. wrap: width in layout pixels, 0 = none. */
std::vector<Line> layoutText(const std::string& s, float px, float wrap)
{
    ImFont* font = interfaceFont();
    std::vector<Line> lines(1);
    struct Style { float px; bool bold; };
    std::vector<Style> fonts{{px, false}};
    std::vector<ImU32> colors{IM_COL32(255, 255, 255, 255)};
    std::string word;
    std::string link;                            /* where to, empty = no link */
    auto newLine = [&] { lines.back().h = std::max(lines.back().h, fonts.back().px * 1.25f); lines.emplace_back(); };
    auto put = [&](Run r) {
        Line& l = lines.back();
        l.w += r.w; l.h = std::max(l.h, r.row >= 0 ? std::max(r.px * 1.25f, 0.f) : r.px * 1.25f);
        if (r.row < 0 && !l.runs.empty() && l.runs.back().row < 0 && l.runs.back().px == r.px &&
            l.runs.back().color == r.color && l.runs.back().bold == r.bold && l.runs.back().link == r.link) {
            l.runs.back().s += r.s; l.runs.back().w += r.w;
        } else l.runs.push_back(std::move(r));
    };
    auto flush = [&] {
        if (word.empty()) return;
        Run r; r.s = word; r.px = fonts.back().px; r.bold = fonts.back().bold; r.color = colors.back();
        if (!link.empty()) { r.link = link; r.color = IM_COL32(150, 190, 235, 255); }
        r.w = font->CalcTextSizeA(r.px, 1e9f, 0, word.c_str()).x;
        if (wrap > 0 && lines.back().w > 0 && lines.back().w + r.w > wrap && word != " ") newLine();
        put(r); word.clear();
    };
    for (size_t i = 0; i < s.size(); ) {
        if (s[i] == '<') {
            const size_t e = s.find('>', i);
            if (e != std::string::npos) {
                flush();
                const std::string t = s.substr(i + 1, e - i - 1);
                if (t.compare(0, 5, "font=") == 0)
                    fonts.push_back({t[5] == '+' ? fonts.back().px : fontPixels(atoi(t.c_str() + 5)),
                                     t.find('b', 5) != std::string::npos});
                else if (t == "/font") { if (fonts.size() > 1) fonts.pop_back(); }
                else if (t.compare(0, 6, "color=") == 0) {
                    int c[4] = {255, 255, 255, 255};
                    sscanf(t.c_str() + 6, "%d,%d,%d,%d", c, c + 1, c + 2, c + 3);
                    colors.push_back(IM_COL32(c[0], c[1], c[2], c[3]));
                } else if (t == "/color") { if (colors.size() > 1) colors.pop_back(); }
                else if (t == "/link") link.clear();
                else if (t.compare(0, 5, "link=") == 0) {
                    link = t.substr(5);
                    if (link == "literal") {     /* the shown words are the target */
                        link.clear();
                        const size_t end = s.find("</link>", e);
                        for (size_t j = e + 1; j < s.size() && j < end; ++j) {
                            if (s[j] == '<') { j = s.find('>', j); if (j == std::string::npos) break; }
                            else link += s[j] == '\x01' || s[j] == '\t' ? ' ' : s[j];
                        }
                    }
                }
                i = e + 1;
                continue;
            }
        }
        if (s[i] == '\x01' || s[i] == '\n') { flush(); newLine(); ++i; continue; }
        if (s[i] == '&') {
            static const struct { const char* n; char c; } ent[] = {{"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}};
            bool hit = false;
            for (const auto& en : ent)
                if (s.compare(i, strlen(en.n), en.n) == 0) { word += en.c; i += strlen(en.n); hit = true; break; }
            if (hit) continue;
        }
        const size_t at = i;
        const unsigned c = nextChar(s, i);
        int row, col = 0;
        const IconSheet& sh = iconSheet(fonts.back().px < 15);
        if (iconCell(sh, c, row, col)) {
            flush();
            if (row < 0) continue;
            if (!sh.ok || col >= (int)sh.cells[row].size()) continue;
            Run r; r.row = row; r.col = col; r.px = fonts.back().px;
            r.w = (float)sh.cells[row][col].second;
            if (wrap > 0 && lines.back().w > 0 && lines.back().w + r.w > wrap) newLine();
            put(r);
            continue;
        }
        if (c == ' ') { flush(); word = " "; flush(); continue; }
        word.append(s, at, i - at);
    }
    flush();
    if (lines.size() > 1 && lines.back().runs.empty()) lines.pop_back();
    return lines;
}

ImTextureID texId(bgfx::TextureHandle h)
{
    ImGui::TextureBgfx tx{};
    tx.handle = h; tx.flags = IMGUI_FLAGS_ALPHA_BLEND;
    return bx::bitCast<ImTextureID>(tx);
}

/* ---- boxes with a model ---- */
std::map<std::string, bgfx::TextureHandle> g_pictures;
bgfx::ProgramHandle g_modelProg = BGFX_INVALID_HANDLE;
bgfx::UniformHandle g_modelSampler = BGFX_INVALID_HANDLE;
struct Shown { bgfx::TextureHandle tex; float x0, y0, x1, y1; };
std::deque<Shown> g_shown;                       /* this frame's; callbacks point into it */

/* extra: kind|type|index|tilt|turn|scale|background */
bool modelBox(const Widget& w, float k, ModelBox& b)
{
    const std::vector<std::string> f = split(w.extra, '|');
    if (f.size() < 7) return false;
    b.kind = f[0]; b.type = f[1]; b.index = atoi(f[2].c_str());
    b.tilt = (float)atof(f[3].c_str()); b.turn = (float)atof(f[4].c_str()); b.scale = (float)atof(f[5].c_str());
    b.w = (int)(w.w * k + 0.5f); b.h = (int)(w.h * k + 0.5f);
    b.key = w.extra + "@" + std::to_string(b.w) + "x" + std::to_string(b.h);
    return b.w > 7 && b.h > 7 && b.w < 4096 && b.h < 4096;
}

/* ImGui blends by the picture's alpha; its colours are multiplied already. */
void drawPicture(const ImDrawList*, const ImDrawCmd* cmd)
{
    const Shown& s = *(const Shown*)cmd->UserCallbackData;
    const bgfx::VertexLayout& nl = NifModel::vertexLayout();
    if (!bgfx::isValid(g_modelProg) || bgfx::getAvailTransientVertexBuffer(4, nl) < 4 || bgfx::getAvailTransientIndexBuffer(6) < 6) return;
    const float cx = std::max(0.f, cmd->ClipRect.x), cy = std::max(0.f, cmd->ClipRect.y);
    if (cmd->ClipRect.z <= cx || cmd->ClipRect.w <= cy) return;
    struct V { float x, y, z, nx, ny, nz; uint32_t c; float u, v; };
    static_assert(sizeof(V) == 36, "vertex layout");
    bgfx::TransientVertexBuffer tvb; bgfx::TransientIndexBuffer tib;
    bgfx::allocTransientVertexBuffer(&tvb, 4, nl); bgfx::allocTransientIndexBuffer(&tib, 6);
    const V q[4] = { { s.x0, s.y0, 0, 0, 1, 0, 0xffffffffu, 0, 0 }, { s.x1, s.y0, 0, 0, 1, 0, 0xffffffffu, 1, 0 },
                     { s.x1, s.y1, 0, 0, 1, 0, 0xffffffffu, 1, 1 }, { s.x0, s.y1, 0, 0, 1, 0, 0xffffffffu, 0, 1 } };
    const uint16_t ix[6] = { 0, 1, 2, 0, 2, 3 };
    memcpy(tvb.data, q, sizeof q); memcpy(tib.data, ix, sizeof ix);
    float one[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
    bgfx::setTransform(one);
    bgfx::setVertexBuffer(0, &tvb); bgfx::setIndexBuffer(&tib);
    bgfx::setTexture(0, g_modelSampler, s.tex);
    bgfx::setScissor((uint16_t)cx, (uint16_t)cy, (uint16_t)std::min(65535.f, cmd->ClipRect.z - cx), (uint16_t)std::min(65535.f, cmd->ClipRect.w - cy));
    bgfx::setState(BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_FUNC(BGFX_STATE_BLEND_ONE, BGFX_STATE_BLEND_INV_SRC_ALPHA));
    NifModel::Ground g; g.light = NifModel::LightNone; g.fog = false;
    NifModel::bindGround(g);
    bgfx::submit(255, g_modelProg);              /* ImGui's view: pixels */
}

struct Painter {
    ImDrawList* dl;
    float k;                                     /* window pixels per layout pixel */
    float ox = 0, oy = 0;                        /* where 0,0 is, in layout pixels */
    ImVec2 pt(float x, float y) const { return ImVec2((x + ox) * k, (y + oy) * k); }

    void image(const std::string& ref, float x, float y, float w, float h, ImU32 tint) const
    {
        const bgfx::TextureHandle t = interfaceTexture(ref);
        if (bgfx::isValid(t)) dl->AddImage(texId(t), pt(x, y), pt(x + w, y + h), ImVec2(0, 0), ImVec2(1, 1), tint);
    }

    /* The same for one cell (u0,v0 .. size cw x ch) of a tw x th picture. */
    void cellSlice(const char* path, float tw, float th, float u0, float v0, float cw, float ch,
                   const float (&m)[4], float x, float y, float w, float h, ImU32 tint = IM_COL32_WHITE) const
    {
        const bgfx::TextureHandle t = interfaceTexture(path);
        if (!bgfx::isValid(t)) return;
        const float xs[4] = {x, x + m[0], x + w - m[2], x + w}, us[4] = {u0, u0 + m[0], u0 + cw - m[2], u0 + cw};
        const float ys[4] = {y, y + m[1], y + h - m[3], y + h}, vs[4] = {v0, v0 + m[1], v0 + ch - m[3], v0 + ch};
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                if (xs[i + 1] > xs[i] && ys[j + 1] > ys[j])
                    dl->AddImage(texId(t), pt(xs[i], ys[j]), pt(xs[i + 1], ys[j + 1]),
                                 ImVec2(us[i] / tw, vs[j] / th), ImVec2(us[i + 1] / tw, vs[j + 1] / th), tint);
    }

    /* A panel picture whose margins keep their size and whose middle stretches. */
    void nineSlice(const char* file, float iw, float ih, const float (&m)[4],
                   float x, float y, float w, float h) const
    {
        const bgfx::TextureHandle t = interfaceTexture(std::string("Resource/Civ4/HUD/") + file);
        if (!bgfx::isValid(t)) return;
        const float xs[4] = {x, x + m[0], x + w - m[2], x + w}, us[4] = {0, m[0] / iw, 1 - m[2] / iw, 1};
        const float ys[4] = {y, y + m[1], y + h - m[3], y + h}, vs[4] = {0, m[1] / ih, 1 - m[3] / ih, 1};
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
                if (xs[i + 1] > xs[i] && ys[j + 1] > ys[j])
                    dl->AddImage(texId(t), pt(xs[i], ys[j]), pt(xs[i + 1], ys[j + 1]),
                                 ImVec2(us[i], vs[j]), ImVec2(us[i + 1], vs[j + 1]));
    }

    void model(const Widget& w) const
    {
        ModelBox b;
        if (!modelBox(w, k, b)) return;
        const ImVec2 a = pt(w.x, w.y), e = pt(w.x + w.w, w.y + w.h);
        if (w.extra.back() == '1') {
            dl->AddRectFilledMultiColor(a, e, IM_COL32(58, 66, 78, 255), IM_COL32(58, 66, 78, 255), IM_COL32(20, 22, 26, 255), IM_COL32(20, 22, 26, 255));
            dl->AddRect(a, e, IM_COL32(110, 100, 84, 255));
        }
        const auto it = g_pictures.find(b.key);
        if (it == g_pictures.end() || !bgfx::isValid(it->second)) return;
        g_shown.push_back({ it->second, a.x, a.y, e.x, e.y });
        dl->AddCallback(drawPicture, &g_shown.back());
    }

    /* Returns the drawn rectangle in layout pixels. */
    void icon(const Run& r, float x, float y, float lineH) const
    {
        const IconSheet& s = iconSheet(r.px < 15);
        const auto& c = s.cells[r.row][r.col];
        const float ch = (float)(s.pitch - 1), cy = s.top + (float)r.row * s.pitch;
        const float iy = floorf(y + (lineH - ch) / 2);
        dl->AddImage(texId(s.tex), pt(x, iy), pt(x + c.second, iy + ch),
                     ImVec2((float)c.first / s.width, cy / s.height),
                     ImVec2((float)(c.first + c.second) / s.width, (cy + ch) / s.height));
    }

    ImU32 lit = 0;                               /* overrides a text's colours */
    ImVec4 text(const Widget& w) const
    {
        const float px = w.font == 0 ? 22.f : w.font == 2 ? 14.f : 16.f;
        const std::vector<Line> lines = layoutText(w.text, px, w.kind == 'M' ? w.w : 0);
        float y = w.y, x0 = 1e9f, x1 = -1e9f;
        ImFont* font = interfaceFont();
        float mx = 0, my = 0;
        if (sscanf(w.extra.c_str(), "mid:%f,%f", &mx, &my) == 2) {      /* a number, its digits centred on a point */
            for (const Line& l : lines) for (const Run& r : l.runs) {
                const size_t a = r.s.find_first_not_of(' '), b = r.s.find_last_not_of(' ');
                if (r.row >= 0 || a == std::string::npos) continue;
                const std::string s = r.s.substr(a, b - a + 1);
                const float size = r.px * k;
                const ImFontGlyph* g = font->GetFontBaked(size)->FindGlyph('0');
                const ImVec2 c = pt(mx, my);
                const ImVec2 at(floorf(c.x - font->CalcTextSizeA(size, FLT_MAX, 0, s.c_str()).x / 2 + 0.5f), floorf(c.y - (g->Y0 + g->Y1) / 2 + 0.5f));
                dl->AddText(font, size, ImVec2(at.x + k, at.y + k), IM_COL32(0, 0, 0, 230), s.c_str());
                dl->AddText(font, size, at, r.color, s.c_str());
                return ImVec4(mx - l.w / 2, my - l.h / 2, mx + l.w / 2, my + l.h / 2);
            }
        }
        for (const Line& l : lines) {
            if (w.kind == 'M' && w.h > 0 && y + l.h > w.y + w.h + 4 && y > w.y) break;
            /* A text's x is its left end, middle or right end. */
            float x = w.x;
            if (w.kind == 'M' && w.w > 0) x += w.just == 2 ? w.w - l.w : w.just == 4 ? (w.w - l.w) / 2 : 0;
            else x -= w.just == 2 ? l.w : w.just == 4 ? l.w / 2 : 0;
            if (k == 1) x = floorf(x + 0.5f);
            x0 = std::min(x0, x); x1 = std::max(x1, x + l.w);
            for (const Run& r : l.runs) {
                if (r.row >= 0) {
                    icon(r, x, y, l.h);
                } else {
                    const float ty = floorf(y + (l.h - r.px * 1.25f) / 2 + 0.5f);
                    const ImU32 shade = IM_COL32(0, 0, 0, (r.color >> IM_COL32_A_SHIFT & 255) * 9 / 10);
                    const bool dark = w.extra == "dark";      /* on parchment */
                    if (!dark) dl->AddText(font, r.px * k, pt(x + 1, ty + 1), shade, r.s.c_str());
                    dl->AddText(font, r.px * k, pt(x, ty), dark ? IM_COL32(40, 26, 14, 255) : lit ? lit : r.color, r.s.c_str());
                    if (g_linksOn && !r.link.empty()) {
                        const ImVec2 a = pt(x, y), b = pt(x + r.w, y + l.h);
                        const ImVec2 c0 = dl->GetClipRectMin(), c1 = dl->GetClipRectMax();
                        if (a.x < c1.x && b.x > c0.x && a.y < c1.y && b.y > c0.y)
                            g_linkHits.push_back({r.link, std::max(a.x, c0.x), std::max(a.y, c0.y),
                                                  std::min(b.x, c1.x), std::min(b.y, c1.y)});
                    }
                    if (!r.link.empty()) dl->AddLine(pt(x, ty + r.px * 1.12f), pt(x + r.w, ty + r.px * 1.12f), r.color, k);
                    if (r.bold) dl->AddText(font, r.px * k, pt(x + 0.6f, ty), r.color, r.s.c_str());
                }
                x += r.w;
            }
            y += l.h;
        }
        if (x1 < x0) return ImVec4(w.x, w.y, w.x, w.y);
        return ImVec4(x0, w.y, x1, y);
    }

    /* extra: "fraction:r,g,b,a;..." from left to right. */
    void bar(const Widget& w) const
    {
        const bool thin = w.w < 60;              /* health under a unit button */
        const float bh = thin ? 5.f : std::min(w.h - 6, 21.f), y = w.y + (w.h - bh) / 2;
        const float x = w.x + (thin ? 1 : 3), bw = w.w - (thin ? 2 : 6);
        dl->AddRectFilled(pt(x - 1, y - 1), pt(x + bw + 1, y + bh + 1), IM_COL32(0, 0, 0, 190), thin ? 0 : 3 * k);
        float at = 0;
        for (const std::string& part : split(w.extra, ';')) {
            float f = 0; int c[4] = {0, 0, 0, 0};
            if (sscanf(part.c_str(), "%f:%d,%d,%d,%d", &f, c, c + 1, c + 2, c + 3) != 5) continue;
            f = std::min(std::max(f, 0.f), 1 - at);
            if (f <= 0) continue;
            const ImU32 lit = IM_COL32(c[0], c[1], c[2], c[3] * 9 / 10);
            const ImU32 dim = IM_COL32(c[0] / 2, c[1] / 2, c[2] / 2, c[3] * 9 / 10);
            const float mid = pt(0, y + bh * 0.4f).y;
            const ImVec2 a = pt(x + at * bw, y), b = pt(x + (at + f) * bw, y + bh);
            dl->AddRectFilledMultiColor(a, ImVec2(b.x, mid), dim, dim, lit, lit);
            dl->AddRectFilledMultiColor(ImVec2(a.x, mid), b, lit, lit, dim, dim);
            at += f;
        }
    }

    void button(const Widget& w, bool hover) const
    {
        const ImU32 tint = w.enabled ? IM_COL32_WHITE : IM_COL32(110, 110, 110, 170);
        const ImVec2 a = pt(w.x, w.y), b = pt(w.x + w.w, w.y + w.h);
        if (w.extra.compare(0, 8, "endturn:") == 0) {
            const bool ready = w.extra.compare(8, 5, "Green") == 0;
            image("Resource/Civ4/HUD/HUD_endturn.tga", w.x, w.y, w.w, w.h, IM_COL32_WHITE);
            const ImVec2 c((a.x + b.x) / 2, (a.y + b.y) / 2);
            const float glow = 0.6f + 0.4f * sinf((float)ImGui::GetTime() * 3);
            const int al = (int)(150 * (ready ? glow : 0.7f)) + (hover ? 60 : 0);
            dl->AddCircle(c, w.w * k * 0.40f, ready ? IM_COL32(90, 255, 90, al) : IM_COL32(255, 60, 40, al), 0, 4 * k);
            return;
        }
        /* A button without a picture can still have a look from the mod's theme. */
        const ThemeSkin* skin = nullptr;
        if (w.tex.empty() && w.extra.size() > 6 && w.extra[0] != '#') {
            const std::string in = "GFC_CtrlTheme_Bitmap_Control_Button_Skin_";
            if (hover && w.enabled && w.clicks) skin = theme().skin(w.extra, in + "Rollover");
            if (!skin) skin = theme().skin(w.extra, in + "Default");
        }
        if (skin) drawSkin(dl, k, skin, w.x + ox, w.y + oy, w.w, w.h);
        else if (!w.tex.empty()) image(w.tex, w.x, w.y, w.w, w.h, tint);
        else if (w.extra == "#22" || w.extra == "#23") {
            const float cx = (a.x + b.x) / 2, cy = (a.y + b.y) / 2, r = 4 * k;
            dl->AddRectFilled(a, b, IM_COL32(40, 30, 20, 200), 3 * k);
            dl->AddRect(a, b, IM_COL32(190, 160, 100, 220), 3 * k);
            dl->AddLine(ImVec2(cx - r, cy), ImVec2(cx + r, cy), IM_COL32_WHITE, 2 * k);
            if (w.extra == "#22") dl->AddLine(ImVec2(cx, cy - r), ImVec2(cx, cy + r), IM_COL32_WHITE, 2 * k);
        }
        if (w.extra == "pulse") {
            const int al = (int)(130 + 110 * sinf((float)ImGui::GetTime() * 5));
            dl->AddRect(a, b, IM_COL32(120, 220, 255, al), 2 * k, 0, 3 * k);
        }
        if (w.on)              dl->AddRect(a, b, IM_COL32(255, 240, 60, 255), 2 * k, 0, 2 * k);
        if (hover && w.enabled && w.clicks) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, skin ? 20 : 45), 2 * k);
    }

    void panel(const Widget& w) const
    {
        if (w.extra == "Panel_Game_HudStat_Style")
            nineSlice("HUD_stat.tga", 14, 34, {8, 24, 0, 8}, w.x, w.y, w.w, w.h);
        else if (w.extra == "Panel_Game_HudMap_Style")
            nineSlice("HUD_map.tga", 18, 26, {8, 17, 8, 7}, w.x, w.y, w.w, w.h);
        else if (w.extra.compare(0, 1, "=") == 0) themed(w);
        else if (const ThemeSkin* skin = theme().skin(w.extra, "GFC_CtrlTheme_Bitmap_Control_Panel_Skin_Inner_Default"))
            drawSkin(dl, k, skin, w.x + ox, w.y + oy, w.w, w.h);
        else {                                   /* a style the theme doesn't know: only its colour */
            int r = 0, g = 0, b = 0;
            const bool colored = sscanf(w.text.c_str(), "%d,%d,%d", &r, &g, &b) == 3;
            dl->AddRectFilled(pt(w.x, w.y), pt(w.x + w.w, w.y + w.h), IM_COL32(r, g, b, colored ? 255 : 90), std::min(6.f, w.h / 3) * k);
        }
    }

    void fade(float x, float y, float w, float h, ImU32 tl, ImU32 tr, ImU32 br, ImU32 bl) const
    {
        dl->AddRectFilledMultiColor(pt(x, y), pt(x + w, y + h), tl, tr, br, bl);
    }

    /* A PanelStyles panel, "=MAIN". Pictures and margins are the mod's theme's
     * (Resource/Themes/Civ4); the bars' colours were taken from the original. */
    void themed(const Widget& w) const
    {
        const std::string s = w.extra.substr(1);
        const float x = w.x, y = w.y, ww = w.w, h = w.h;
        if (ww <= 0 || h <= 0 || s == "EMPTY" || s == "EXTERNAL") return;
        int r = 138, g = 97, b = 52;
        const bool colored = sscanf(w.text.c_str(), "%d,%d,%d", &r, &g, &b) == 3;
        const ImU32 tint = IM_COL32(r, g, b, 255);
        const std::string dir = "Resource/Civ4/";
        auto cell = [&](const char* file, int rows, int row, float cw, float ch, const float (&m)[4], ImU32 c, bool add) {
            const std::string ref = dir + file + "|1|" + std::to_string(rows) + "|0|" + std::to_string(row) + (add ? "|+" : "");
            cellSlice(ref.c_str(), cw, ch, 0, 0, cw, ch, m, x, y, ww, h, c);
        };
        if (s == "TOPBAR") {
            fade(x, y, ww, h - 3, IM_COL32(98, 69, 37, 255), IM_COL32(98, 69, 37, 255), IM_COL32(83, 65, 40, 255), IM_COL32(83, 65, 40, 255));
            dl->AddRectFilled(pt(x, y + h - 3), pt(x + ww, y + h - 1), IM_COL32(249, 223, 191, 255));
        } else if (s == "BOTTOMBAR") {
            dl->AddRectFilled(pt(x, y + 1), pt(x + ww, y + 3), IM_COL32(249, 223, 191, 255));
            fade(x, y + 3, ww, h - 3, IM_COL32(65, 46, 22, 255), IM_COL32(65, 46, 22, 255), IM_COL32(96, 67, 37, 255), IM_COL32(96, 67, 37, 255));
        } else if (s == "TECH") {
            cell("Custom/tech_panel01.tga", 2, 0, 40, 40, {12, 12, 12, 12}, tint, false);
            cell("Custom/tech_panel01.tga", 2, 1, 40, 40, {12, 12, 12, 12}, IM_COL32_WHITE, true);
        } else if (s == "BLUELARGE") {
            cell("Custom/bluelarge.tga", 2, 0, 40, 40, {12, 12, 12, 12}, IM_COL32_WHITE, false);
        } else if (s == "HEAD") {
            fade(x, y, ww, h, IM_COL32(228, 201, 150, 255), IM_COL32(228, 201, 150, 255), IM_COL32(165, 148, 126, 255), IM_COL32(165, 148, 126, 255));
        } else if (s == "SPLIT") {
            dl->AddRectFilled(pt(x, y), pt(x + 1, y + h), IM_COL32(90, 68, 44, 255));
        } else if (s == "TABLE") {
            fade(x, y, ww, h, IM_COL32(66, 46, 25, 235), IM_COL32(66, 46, 25, 235), IM_COL32(54, 38, 20, 235), IM_COL32(54, 38, 20, 235));
            dl->AddRect(pt(x, y), pt(x + ww, y + h), IM_COL32(122, 105, 86, 255));
        } else if (s == "BUTTON") {
            cellSlice("Resource/Civ4/Custom/button_flat.tga", 69, 96, 0, 0, 69, 24, {8, 8, 8, 8}, x, y, ww, h);
        } else if (s == "MAIN" || s == "STANDARD" || s == "SOLID" || s == "DEFAULT" || s == "OUT" || s == "STONE"
                   || s == "CIVILPEDIA" || s == "UNITSTAT") {
            cell("Custom/main_menu01.tga", 2, 0, 96, 96, {20, 20, 20, 20}, tint, false);
            cell("Custom/main_menu01.tga", 2, 1, 96, 96, {20, 20, 20, 20}, tint, true);
        } else {                                 /* IN, FLAT, BLUE50, the MAIN_ shades ... */
            const bool white = s.find("WHITE") != std::string::npos, tan = s.find("TAN") != std::string::npos;
            const int a = s.find("50") != std::string::npos ? 128 : 64;
            const ImU32 fill = colored ? IM_COL32(r, g, b, 128) : s == "BLUE50" ? IM_COL32(60, 80, 130, 128)
                             : white ? IM_COL32(255, 255, 255, 40) : tan ? IM_COL32(190, 150, 100, 60) : IM_COL32(0, 0, 0, a);
            dl->AddRectFilled(pt(x, y), pt(x + ww, y + h), fill, 5 * k);
            dl->AddRect(pt(x, y), pt(x + ww, y + h), IM_COL32(150, 122, 84, 170), 5 * k);
        }
    }
};

/* Text in a box: Civ4 justify 2 right, 4 centre. Returns its height. */
float boxText(const Painter& p, const std::string& s, float x, float y, float w, int just, int font)
{
    Widget t;
    t.kind = 'M'; t.text = s; t.x = x; t.y = y; t.w = w; t.just = just; t.font = font;
    const ImVec4 r = p.text(t);
    return r.w - r.y;
}
float textHeight(const std::string& s, float px, float wrap, float* width = nullptr)
{
    float h = 0, w = 0;
    for (const Line& l : layoutText(s, px, wrap)) { h += l.h; w = std::max(w, l.w); }
    if (width) *width = w;
    return h;
}

/* The DLL's pop-up window: title, texts and answers from top to bottom. */
void drawPopup(const Painter& p, const Hud& h, float W, float H, float mx, float my)
{
    g_popHits.clear();
    g_popShown = h.popup != 0 && h.popup != g_popAnswered;
    if (!g_popShown) return;
    if (g_popSerial != h.popup) {
        g_popSerial = h.popup; g_popScroll = 0;
        g_edits.clear(); g_editing = -1;
        for (const Part& q : h.parts) if (q.kind == 'e') {
            g_edits[q.index] = {q.text, q.d1 > 0 ? std::min(q.d1, 60) : 60, true};
            if (g_editing < 0) g_editing = q.index;
        }
    }

    const float pad = 18, icon = 32, gap = 4;
    float inner = 320, widest = 560;
    for (const Part& q : h.parts) {
        float w = 0;
        textHeight(q.text, q.kind == 't' ? 22.f : 16.f, 0, &w);
        if (q.kind == 'b') w += q.tex.empty() ? 28 : icon + 28;
        if (q.kind == 'c' || q.kind == 'r') w += 30;
        if (q.kind == 'v') w += 230;
        if (q.kind == 'i') { w = (float)q.d1; widest = std::max(widest, w + 4); }
        inner = std::max(inner, w + 4);
    }
    inner = std::min(inner, std::min(widest, W - 80));

    std::vector<float> hs;
    float total = 0;
    for (const Part& q : h.parts) {
        float ph = 0;
        switch (q.kind) {
        case 't': ph = textHeight(q.text, 22, inner) + 8; break;
        case 'x': ph = textHeight(q.text, 16, inner) + 8; break;
        case 'b': ph = std::max(textHeight(q.text, 16, inner - (q.tex.empty() ? 24 : icon + 24)) + 8,
                                q.tex.empty() ? 28.f : icon + 4) + gap; break;
        case 'c': case 'r': case 'e': case 'v': ph = 26; break;
        case 's': ph = 10; break;
        case 'i': ph = q.d2 + 8.f; break;
        }
        hs.push_back(ph); total += ph;
    }
    const float okH = h.popupOk ? 36.f : 0.f;
    const float view = std::min(total, H - 160 - okH);
    g_popMaxScroll = std::max(0.f, total - view);
    g_popScroll = std::min(std::max(g_popScroll, 0.f), g_popMaxScroll);
    const float w = inner + 2 * pad + (g_popMaxScroll > 0 ? 12 : 0), hh = view + okH + 2 * pad;
    const float x = floorf((W - w) / 2), y = floorf((H - hh) * 0.4f);
    const float k = p.k;
    g_popRect = ImVec4(x * k, y * k, (x + w) * k, (y + hh) * k);

    p.dl->AddRectFilled(p.pt(x + 4, y + 4), p.pt(x + w - 4, y + hh - 4), IM_COL32(24, 18, 12, 235), 6 * k);
    p.cellSlice("Resource/Civ4/win_border.tga", 104, 78, 0, 0, 52, 39, {7, 16, 41, 19}, x, y, w, hh);
    const bool over = mx >= g_popRect.x && mx < g_popRect.z && my >= g_popRect.y && my < g_popRect.w;

    const float top = y + pad;
    auto button = [&](float bx, float by, float bw, float bh, int item, bool keepsOpen, const Part* q) {
        const float y0 = std::max(by, q ? top : by), y1 = std::min(by + bh, q ? top + view : by + bh);
        if (y1 <= y0) return;
        const bool grey = q && (q->kind == 'b' ? !q->on : q->just == 99);
        const bool hot = !grey && over && mx >= bx * k && mx < (bx + bw) * k && my >= y0 * k && my < y1 * k;
        if (!keepsOpen)
            p.cellSlice("Resource/Civ4/Custom/button_flat.tga", 69, 96, 0, hot ? 24.f : 0.f, 69, 24,
                        {8, 8, 8, 8}, bx, by, bw, bh);
        g_popHits.push_back({item, keepsOpen, bx * k, y0 * k, (bx + bw) * k, y1 * k, q, grey});
    };
    p.dl->PushClipRect(p.pt(x, top), p.pt(x + w, top + view), true);
    float cy = top - g_popScroll;
    const float cx = x + pad;
    for (size_t i = 0; i < h.parts.size(); ++i) {
        const Part& q = h.parts[i];
        const float ph = hs[i];
        if (cy + ph > top && cy < top + view) switch (q.kind) {
        case 't': boxText(p, q.text, cx, cy, inner, 4, 0); break;
        case 'x': boxText(p, q.text, cx, cy, inner, q.just, 3); break;
        case 'b': {
            const float bh = ph - gap, tx = q.tex.empty() ? 12.f : icon + 12, tw = inner - tx - 12;
            button(cx, cy, inner, bh, q.index, false, &q);
            if (!q.tex.empty()) p.image(q.tex, cx + 4, cy + (bh - icon) / 2, icon, icon, IM_COL32_WHITE);
            const float th = textHeight(q.text, 16, tw);
            boxText(p, q.text, cx + tx, cy + (bh - th) / 2 + 2, tw, q.tex.empty() ? q.just : 1, 3);
            break;
        }
        case 'c': case 'r': {
            button(cx, cy, inner, ph, q.index, true, &q);
            const ImVec2 a = p.pt(cx + 2, cy + 5), b = p.pt(cx + 18, cy + 21);
            if (q.kind == 'r') {
                const ImVec2 o((a.x + b.x) / 2, (a.y + b.y) / 2);
                p.dl->AddCircleFilled(o, 8 * k, IM_COL32(0, 0, 0, 160));
                p.dl->AddCircle(o, 8 * k, IM_COL32(200, 170, 110, 255));
                if (q.on) p.dl->AddCircleFilled(o, 4 * k, IM_COL32(255, 220, 120, 255));
                boxText(p, q.text, cx + 26, cy + 3, inner - 26, 1, 3);
                break;
            }
            p.dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 160));
            p.dl->AddRect(a, b, IM_COL32(200, 170, 110, 255));
            if (q.on) p.dl->AddRectFilled(p.pt(cx + 6, cy + 9), p.pt(cx + 14, cy + 17), IM_COL32(255, 220, 120, 255));
            boxText(p, q.text, cx + 26, cy + 3, inner - 26, 1, 3);
            break;
        }
        case 'e': {
            const auto e = g_edits.find(q.index);
            const bool here = g_editing == q.index;
            /* Plain text: a typed '<' is no markup. */
            const std::string s = e != g_edits.end() ? e->second.text : q.text;
            const float px = 16 * k, tw = interfaceFont()->CalcTextSizeA(px, 1e9f, 0, s.c_str()).x;
            const ImVec2 at = p.pt(cx + 6, cy + 2);
            p.dl->AddRectFilled(p.pt(cx, cy), p.pt(cx + inner, cy + 22), IM_COL32(0, 0, 0, 190));
            p.dl->AddRect(p.pt(cx, cy), p.pt(cx + inner, cy + 22),
                          here ? IM_COL32(255, 220, 120, 255) : IM_COL32(200, 170, 110, 160));
            /* All of it is marked until something is typed. */
            if (here && e != g_edits.end() && e->second.fresh && tw > 0)
                p.dl->AddRectFilled(ImVec2(at.x - 1, at.y), ImVec2(at.x + tw + 1, at.y + 18 * k), IM_COL32(110, 90, 40, 255));
            p.dl->AddText(interfaceFont(), px, at, IM_COL32_WHITE, s.c_str());
            if (here && fmod(ImGui::GetTime(), 1.0) < 0.5)
                p.dl->AddLine(ImVec2(at.x + tw + 1, at.y), ImVec2(at.x + tw + 1, at.y + 18 * k), IM_COL32_WHITE);
            g_popHits.push_back({q.index, true, cx * k, cy * k, (cx + inner) * k, (cy + 22) * k, nullptr});
            break;
        }
        case 'v': {                                      /* a slider: d1 of d2 */
            const float bw = 200, bx = cx + inner - bw, y0 = cy + 5, y1 = cy + 19;
            boxText(p, q.text, cx + 4, cy + 3, inner - bw - 12, 1, 3);
            p.dl->AddRectFilled(p.pt(bx, y0), p.pt(bx + bw, y1), IM_COL32(0, 0, 0, 160));
            if (q.d2 > 0) p.dl->AddRectFilled(p.pt(bx + 2, y0 + 2), p.pt(bx + 2 + (bw - 4) * q.d1 / q.d2, y1 - 2), IM_COL32(200, 160, 80, 255));
            p.dl->AddRect(p.pt(bx, y0), p.pt(bx + bw, y1), IM_COL32(200, 170, 110, 255));
            if (cy >= top - 1 && cy + ph <= top + view + 1)
                g_popHits.push_back({q.index, true, bx * k, cy * k, (bx + bw) * k, (cy + ph) * k, &q});
            break;
        }
        case 's': p.dl->AddLine(p.pt(cx, cy + 5), p.pt(cx + inner, cy + 5), IM_COL32(190, 160, 110, 160), k); break;
        case 'i': p.image(q.tex, cx + (inner - q.d1) / 2, cy, (float)q.d1, (float)q.d2, IM_COL32_WHITE); break;
        }
        if (q.kind == 'b' ? !q.on : q.kind == 'c' && q.just == 99)     /* can't be chosen */
            p.dl->AddRectFilled(p.pt(cx, cy), p.pt(cx + inner, cy + ph - (q.kind == 'b' ? gap : 0)), IM_COL32(24, 18, 12, 150));
        cy += ph;
    }
    p.dl->PopClipRect();
    if (g_popMaxScroll > 0) {
        const float bx = x + w - pad, bar = std::max(24.f, view * view / total);
        const float by = top + (view - bar) * g_popScroll / g_popMaxScroll;
        p.dl->AddRectFilled(p.pt(bx, top), p.pt(bx + 6, top + view), IM_COL32(0, 0, 0, 120), 3 * k);
        p.dl->AddRectFilled(p.pt(bx, by), p.pt(bx + 6, by + bar), IM_COL32(200, 170, 110, 230), 3 * k);
    }
    if (h.popupOk) {
        const float bw = 110, bx = x + (w - bw) / 2, by = y + hh - pad - 28;
        button(bx, by, bw, 28, -1, false, nullptr);
        boxText(p, "OK", bx, by + 6, bw, 4, 3);
    }
}

/* Newest at the bottom, under the bar at the top of the screen. */
void drawMessages(const Painter& p, const Hud& h, float W)
{
    const double now = ImGui::GetTime();
    std::vector<std::pair<const Hud::Msg*, float>> shown;
    for (const Hud::Msg& m : h.messages) {
        const auto it = g_msgSince.emplace(m.id, now).first;
        const float left = (float)(it->second + m.seconds - now);
        if (left > 0) shown.push_back({&m, std::min(1.f, left)});
    }
    while (g_msgSince.size() > 200) g_msgSince.erase(g_msgSince.begin());
    if (shown.size() > 8) shown.erase(shown.begin(), shown.end() - 8);
    float y = h.city ? 126 : 58;
    for (const auto& [m, a] : shown) {
        const ImU32 dim = IM_COL32(255, 255, 255, (int)(255 * a));
        for (Line& l : layoutText(m->text, 16, W * 0.6f)) {
            float x = floorf((W - l.w) / 2);
            for (const Run& r : l.runs) {
                if (r.row < 0) {
                    const ImU32 c = r.color == IM_COL32_WHITE ? m->color : r.color;
                    p.dl->AddText(interfaceFont(), r.px * p.k, p.pt(x + 1, y + 1), IM_COL32(0, 0, 0, (int)(230 * a)), r.s.c_str());
                    p.dl->AddText(interfaceFont(), r.px * p.k, p.pt(x, y), (c & 0x00ffffffu) | (dim & 0xff000000u), r.s.c_str());
                } else p.icon(r, x, y, l.h);
                x += r.w;
            }
            y += l.h;
        }
    }
}

void drawHelp(const Painter& p, const Hud& h, float W, float H, float mx, float my)
{
    if (h.help.empty() || !g_helpAsked || h.helpSeq != g_helpSeq) return;
    float tw = 0;
    const float th = textHeight(h.help, 14, h.helpW, &tw);
    const float w = std::max(tw, 150.f) + 14, hh = th + 10;
    float x = h.helpX, y = h.helpY - hh;
    if (g_popShown || (screenShown(h) && (!h.beside || g_onBeside))) {          /* beside the pointer */
        x = mx / p.k + 18; y = my / p.k + 18;
        if (x + w > W - 4) x = mx / p.k - w - 10;
        if (y + hh > H - 4) y = H - 4 - hh;
    }
    x = std::max(x, 2.f); y = std::max(y, 2.f);
    p.dl->AddRectFilled(p.pt(x, y), p.pt(x + w, y + hh), IM_COL32(10, 12, 20, 215), 3 * p.k);
    p.dl->AddRect(p.pt(x, y), p.pt(x + w, y + hh), IM_COL32(150, 160, 190, 150), 3 * p.k);
    boxText(p, h.help, x + 7, y + 5, w - 14 + 1, 1, 2);
}

/* A replay's map: the picture, over it who owned what, and where things happened. */
static void replayMap(const Painter& p, const Widget& w, ImVec2 a, ImVec2 b)
{
    p.dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));
    if (!w.tex.empty()) p.image(w.tex, w.x, w.y, w.w, w.h, IM_COL32_WHITE);
    const int W = w.d1, H = w.d2;
    if (W <= 0 || H <= 0) return;
    const float cw = (b.x - a.x) / W, ch = (b.y - a.y) / H;
    int at = 0;
    for (const char* s = w.text.c_str(); *s && at < W * H; ) {
        char* e = nullptr;
        int n = (int)strtol(s, &e, 10);
        if (e == s || *e != ':' || n <= 0) break;
        const char* c0 = e + 1;
        const unsigned long c = *c0 && *c0 != ' ' ? strtoul(c0, &e, 16) : 0;
        const bool owned = *c0 && *c0 != ' ';
        if (!owned) e = (char*)c0;
        for (n = std::min(n, W * H - at); n > 0; ) {      /* one bar per line of the map */
            const int x = at % W, y = at / W, k = std::min(n, W - x);
            if (owned) p.dl->AddRectFilled(ImVec2(a.x + x * cw, b.y - (y + 1) * ch), ImVec2(a.x + (x + k) * cw, b.y - y * ch),
                                           IM_COL32(c >> 16 & 255, c >> 8 & 255, c & 255, 153));
            at += k; n -= k;
        }
        s = *e == ' ' ? e + 1 : e;
    }
    const float beat = 0.5f + 0.5f * sinf((float)ImGui::GetTime() * 8);
    for (const std::string& f : split(w.extra, ';')) {
        int x, y;
        if (sscanf(f.c_str(), "%d,%d", &x, &y) != 2 || x < 0 || y < 0 || x >= W || y >= H) continue;
        const ImVec2 c(a.x + (x + .5f) * cw, b.y - (y + .5f) * ch);
        const float r = std::max(3 * p.k, cw);
        p.dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), IM_COL32(255, 255, 255, 60 + (int)(195 * beat)), 0, 0, 1.5f * p.k);
    }
    p.dl->AddRect(a, b, IM_COL32(200, 170, 110, 220));
}

/* Layers in order, each filled from its line down to the bottom. */
static void graph(const Painter& p, const Widget& w, ImVec2 a, ImVec2 b)
{
    const std::vector<std::string> label = split(w.extra, '\x02');
    p.dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 120));
    const ImVec2 lo(a.x + 22 * p.k, a.y + 6 * p.k), hi(b.x - 6 * p.k, b.y - 22 * p.k);
    const ImDrawListFlags flags = p.dl->Flags;
    p.dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;     /* no seams between the pieces */
    if (!w.text.empty()) for (const std::string& l : split(w.text, '\x02')) {
        int c[4] = {255, 255, 255, 255};
        sscanf(l.c_str(), "%d,%d,%d,%d", c, c + 1, c + 2, c + 3);
        const size_t cut = l.find(';');
        if (cut == std::string::npos) continue;
        std::vector<float> v;
        for (const char* s = l.c_str() + cut + 1; *s; ) {
            char* e = nullptr;
            const long n = strtol(s, &e, 10);
            if (e == s) break;
            v.push_back(hi.y - (hi.y - lo.y) * std::clamp(n / 1000.f, 0.f, 1.f));
            s = *e == ' ' ? e + 1 : e;
        }
        const ImU32 col = IM_COL32(c[0], c[1], c[2], 255);
        const float step = v.size() > 1 ? (hi.x - lo.x) / (v.size() - 1) : 0;
        for (size_t i = 0; i + 1 < v.size(); ++i)
            p.dl->AddQuadFilled(ImVec2(lo.x + i * step, v[i]), ImVec2(lo.x + (i + 1) * step, v[i + 1]),
                                ImVec2(lo.x + (i + 1) * step, hi.y), ImVec2(lo.x + i * step, hi.y), col);
    }
    p.dl->Flags = flags;
    p.dl->AddRect(lo, hi, IM_COL32(200, 170, 110, 220));
    p.dl->AddRect(a, b, IM_COL32(200, 170, 110, 160));
    if (!label.empty()) boxText(p, label[0], w.x + 22, w.y + w.h - 21, w.w - 28, 4, 2);
    if (label.size() > 1) {                      /* turned a quarter to the left */
        ImFont* f = interfaceFont();
        const float px = 14 * p.k, len = f->CalcTextSizeA(px, 1e9f, 0, label[1].c_str()).x;
        const ImVec2 at(a.x + 4 * p.k, (lo.y + hi.y) / 2 + len / 2);
        const int first = p.dl->VtxBuffer.Size;
        p.dl->AddText(f, px, at, IM_COL32(255, 255, 255, 255), label[1].c_str());
        for (int i = first; i < p.dl->VtxBuffer.Size; ++i) {
            ImVec2& q = p.dl->VtxBuffer[i].pos;
            q = ImVec2(at.x + (q.y - at.y), at.y - (q.x - at.x));
        }
    }
}

/* The open screen: its widgets in order, areas that scroll clipped to their place. */
void drawScreen(const Painter& base, const Hud& h, float mx, float my)
{
    const float W = h.w, H = h.h;
    float k = base.k;
    g_scrHits.clear(); g_scrPanels.clear(); g_areas.clear(); g_bars.clear(); g_dropHits.clear();
    if (g_scrSerial != h.screen) {
        g_scrSerial = h.screen; g_scrScroll.clear(); g_dropOpen.clear(); g_dragging = false;
        g_overTold.clear(); g_overNow.clear();
    }
    Painter p = base;
    p.ox = h.sx; p.oy = h.sy;
    /* Made for 1024 x 768 at least: in a smaller window, shrink it to fit. */
    if (h.sy < 0 || h.sx < 0 || h.sy + h.sh > H + 1 || h.sx + h.sw > W + 1) {
        const float fit = std::min(1.f, std::min(W / h.sw, H / h.sh));
        p.k = k = base.k * fit;
        p.ox = std::max(0.f, (W / fit - h.sw) / 2); p.oy = std::max(0.f, (H / fit - h.sh) / 2);
    }
    struct Frame { Painter before; ImVec4 clip; const Widget* w; };
    std::vector<Frame> stack;
    const ImVec2 c0 = p.pt(0, 0), c1 = p.pt(h.sw, h.sh);
    ImVec4 clip(c0.x, c0.y, c1.x, c1.y);
    p.dl->PushClipRect(c0, c1, true);
    const Widget* drop = nullptr; ImVec4 dropAt;
    bool boxHere = false;
    const bool down = ImGui::GetIO().MouseDown[0];

    auto put = [&](const Widget& w, float x0, float y0, float x1, float y1) {
        x0 = std::max(x0, clip.x); y0 = std::max(y0, clip.y); x1 = std::min(x1, clip.z); y1 = std::min(y1, clip.w);
        if (x1 > x0 && y1 > y0) g_scrHits.push_back({&w, x0, y0, x1, y1, p.pt(w.x, 0).x, k});
        return mx >= x0 && mx < x1 && my >= y0 && my < y1;
    };
    for (const Widget& w : h.onScreen) {
        const ImVec2 a = p.pt(w.x, w.y), b = p.pt(w.x + w.w, w.y + w.h);
        if (w.kind == 'V') {
            stack.push_back({p, clip, &w});
            /* Room for the bars: a bar one way takes space the other way. */
            bool down1 = w.d2 > w.h, over = w.d1 > w.w - (down1 ? 14 : 0);
            down1 = w.d2 > w.h - (over ? 14 : 0);
            const float vw = w.w - (down1 ? 14 : 0), vh = w.h - (over ? 14 : 0);
            const float moreX = std::max(0.f, w.d1 - vw), moreY = std::max(0.f, w.d2 - vh);
            ImVec2& s = g_scrScroll[w.name];
            s.x = std::min(std::max(s.x, 0.f), moreX); s.y = std::min(std::max(s.y, 0.f), moreY);
            g_areas.push_back({w.name, std::max(a.x, clip.x), std::max(a.y, clip.y), std::min(b.x, clip.z),
                               std::min(b.y, clip.w), moreX, moreY, k});
            auto bar = [&](bool across, float bx, float by, float bw, float bh, float view, float all, float at, float more) {
                const ImVec2 q0 = p.pt(bx, by), q1 = p.pt(bx + bw, by + bh);
                const float len = across ? bw : bh, grip = std::max(24.f, len * view / all), pos = (len - grip) * at / more;
                p.dl->AddRectFilled(q0, q1, IM_COL32(20, 14, 8, 200), 3 * k);
                p.dl->AddRect(q0, q1, IM_COL32(110, 88, 60, 200), 3 * k);
                const ImVec2 g0 = across ? p.pt(bx + pos, by + 1) : p.pt(bx + 1, by + pos);
                const ImVec2 g1 = across ? p.pt(bx + pos + grip, by + bh - 1) : p.pt(bx + bw - 1, by + pos + grip);
                p.dl->AddRectFilled(g0, g1, IM_COL32(176, 140, 92, 255), 3 * k);
                g_bars.push_back({w.name, across, q0.x, q0.y, q1.x, q1.y, more});
                if (down && g_dragging && g_dragName == w.name && g_dragAcross == across) {
                    const float f = across ? (mx - q0.x) / k - grip / 2 : (my - q0.y) / k - grip / 2;
                    (across ? s.x : s.y) = std::min(std::max(f / std::max(1.f, len - grip), 0.f), 1.f) * more;
                }
            };
            if (moreY > 0) bar(false, w.x + w.w - 12, w.y, 12, vh, vh, w.d2, s.y, moreY);
            if (moreX > 0) bar(true, w.x, w.y + w.h - 12, vw, 12, vw, w.d1, s.x, moreX);
            const ImVec2 e = p.pt(w.x + vw, w.y + vh);
            clip = ImVec4(std::max(clip.x, a.x), std::max(clip.y, a.y), std::min(clip.z, e.x), std::min(clip.w, e.y));
            p.dl->PushClipRect(ImVec2(clip.x, clip.y), ImVec2(std::max(clip.x, clip.z), std::max(clip.y, clip.w)), false);
            p.ox -= floorf(s.x); p.oy -= floorf(s.y);
            continue;
        }
        if (w.kind == 'v') {
            if (stack.empty()) continue;
            p.dl->PopClipRect();
            p = stack.back().before; clip = stack.back().clip; stack.pop_back();
            continue;
        }
        /* Newly chosen, perhaps by a link: bring it into view once. */
        if (w.kind == 'R' && w.on && !stack.empty() && stack.back().w->name == w.name) {
            auto it = g_scrChosen.find(w.name);
            if (it == g_scrChosen.end() || it->second != w.d1) {
                g_scrChosen[w.name] = w.d1;
                const Widget& v = *stack.back().w;
                ImVec2& s = g_scrScroll[w.name];
                const float at = w.y - v.y;
                if (at < s.y || at + w.h > s.y + v.h) s.y = std::max(0.f, at - v.h / 2);
            }
        }
        /* Out of sight. How wide a text is only shows when it is laid out. */
        const bool loose = w.kind == 'T' || w.kind == 'l';
        const float slack = loose ? 1500 * k : 0;
        if (a.x - slack > clip.z || a.y > clip.w + (loose ? slack : 0) || b.x + slack < clip.x
            || b.y + (w.kind == 'T' ? 60 * k : loose ? slack : 0) < clip.y) continue;
        switch (w.kind) {
        case 'P': p.panel(w); g_scrPanels.push_back(ImVec4(a.x, a.y, b.x, b.y)); if (w.widget >= 0) put(w, a.x, a.y, b.x, b.y); break;
        case 'I': p.image(w.tex, w.x, w.y, w.w, w.h, IM_COL32_WHITE); put(w, a.x, a.y, b.x, b.y); break;
        case 'Y':
            if (w.d2 == 1) break;                /* over everything, below */
            p.dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 255));
            if (bgfx::isValid(g_filmPicture)) p.dl->AddImage(texId(g_filmPicture), a, b);
            break;
        case 'B': {
            const bool hot = put(w, a.x, a.y, b.x, b.y);
            p.button(w, hot);
            if (!w.text.empty()) boxText(p, w.text, w.x + 4, w.y + (w.h - 20) / 2, w.w - 8, 4, 3);
            break;
        }
        case 'S':
            p.bar(w);
            if (!w.text.empty()) boxText(p, w.text, w.x, w.y + (w.h - 20) / 2, w.w, 4, 3);
            put(w, a.x, a.y, b.x, b.y);
            break;
        case 'R': {                              /* a table's row */
            const bool hot = put(w, a.x, a.y, b.x, b.y);
            if (w.on) p.dl->AddRectFilled(a, b, IM_COL32(98, 96, 109, 255));
            else if (hot && w.clicks && w.extra != "text") p.dl->AddRectFilled(a, b, IM_COL32(255, 235, 200, 28));
            p.lit = hot && w.extra == "text" ? IM_COL32(255, 235, 110, 255) : 0;     /* its text lights up instead */
            break;
        }
        case 'T': case 'M': {
            const ImVec4 r = p.text(w);
            p.lit = 0;
            const ImVec2 q0 = p.pt(r.x, r.y), q1 = p.pt(r.z, r.w);
            if (put(w, q0.x, q0.y, q1.x, q1.y) && w.clicks && w.kind == 'T')
                p.dl->AddRectFilled(q0, q1, IM_COL32(255, 255, 255, 22), 2 * k);
            break;
        }
        case 'l': {
            int c[4] = {255, 255, 255, 255};
            sscanf(w.extra.c_str(), "%d,%d,%d,%d", c, c + 1, c + 2, c + 3);
            p.dl->AddLine(a, b, IM_COL32(c[0], c[1], c[2], c[3]), 1.5f * k);
            break;
        }
        case 'D': {
            const std::vector<std::string> o = split(w.text, '\x02');
            p.dl->AddRectFilled(a, b, IM_COL32(36, 26, 15, 240), 3 * k);
            p.dl->AddRect(a, b, IM_COL32(200, 170, 110, 220), 3 * k);
            const float cx = b.x - 12 * k, cy = (a.y + b.y) / 2;
            p.dl->AddTriangleFilled(ImVec2(cx - 5 * k, cy - 3 * k), ImVec2(cx + 5 * k, cy - 3 * k), ImVec2(cx, cy + 4 * k), IM_COL32(230, 200, 140, 255));
            if (w.d1 >= 0 && w.d1 < (int)o.size()) {
                p.dl->PushClipRect(a, ImVec2(b.x - 22 * k, b.y), true);
                boxText(p, o[w.d1], w.x + 7, w.y + 3, 0, 1, 3);
                p.dl->PopClipRect();
            }
            put(w, a.x, a.y, b.x, b.y);
            if (w.name == g_dropOpen) { drop = &w; dropAt = ImVec4(a.x / base.k, a.y / base.k, (b.x - a.x) / base.k, (b.y - a.y) / base.k); }
            break;
        }
        case 'E': {                              /* a box to type in */
            const bool here = w.name == g_boxName;
            boxHere = boxHere || here;
            p.dl->AddRectFilled(a, b, IM_COL32(20, 14, 8, 240), 3 * k);
            p.dl->AddRect(a, b, here ? IM_COL32(255, 225, 150, 255) : IM_COL32(200, 170, 110, 220), 3 * k);
            const std::string& s = here ? g_boxText : w.text;
            const float tw = liveHudTextWidth(s, 16), over = std::max(0.f, tw - (w.w - 16));
            p.dl->PushClipRect(ImVec2(a.x + 3 * k, a.y), ImVec2(b.x - 3 * k, b.y), true);
            boxText(p, s, w.x + 7 - over, w.y + (w.h - 20) / 2, 0, 1, 3);
            if (here && fmod(ImGui::GetTime(), 1.0) < 0.6)
                p.dl->AddLine(p.pt(w.x + 8 - over + tw, w.y + 5), p.pt(w.x + 8 - over + tw, w.y + w.h - 5), IM_COL32(255, 235, 200, 255), 1.5f * k);
            p.dl->PopClipRect();
            put(w, a.x, a.y, b.x, b.y);
            break;
        }
        case 'U': p.model(w); put(w, a.x, a.y, b.x, b.y); break;
        case 'N': drawMinimap(p.dl, a.x, a.y, b.x, b.y); put(w, a.x, a.y, b.x, b.y); break;
        case 'C': replayMap(p, w, a, b); break;
        case 'K': graph(p, w, a, b); break;
        case 'H': {                              /* a slider: stop d1 of d2 */
            put(w, a.x, a.y, b.x, b.y);
            const float cy = (a.y + b.y) / 2, r = (b.y - a.y) / 2;
            p.dl->AddRectFilled(ImVec2(a.x, cy - 2 * k), ImVec2(b.x, cy + 2 * k), IM_COL32(36, 26, 15, 255), 2 * k);
            p.dl->AddRect(ImVec2(a.x, cy - 2 * k), ImVec2(b.x, cy + 2 * k), IM_COL32(200, 170, 110, 220), 2 * k);
            for (int i = 0; i <= w.d2; ++i) {
                const float x = a.x + r + (b.x - a.x - 2 * r) * i / std::max(1, w.d2);
                if (i == w.d1) p.dl->AddCircleFilled(ImVec2(x, cy), r, IM_COL32(230, 200, 140, 255));
                else if (w.d2 <= 40) p.dl->AddCircleFilled(ImVec2(x, cy), 2 * k, IM_COL32(200, 170, 110, 220));
            }
            break;
        }
        default: break;
        }
    }
    while (!stack.empty()) { p.dl->PopClipRect(); stack.pop_back(); }
    p.dl->PopClipRect();
    if (!down) g_dragging = false;
    if (!boxHere) g_boxName.clear();

    if (!drop) g_dropOpen.clear();
    else {                                       /* the open pull-down's list */
        const std::vector<std::string> o = split(drop->text, '\x02');
        const int fit = std::max(3, std::min((int)o.size(), (int)((H - 20) / 22)));
        g_dropFirst = std::min(std::max(g_dropFirst, 0), std::max(0, (int)o.size() - fit));
        const int n = std::min(fit, (int)o.size());
        float y = dropAt.y + dropAt.w;
        if (y + n * 22 > H - 4) y = std::max(4.f, H - 4 - n * 22);
        base.dl->AddRectFilled(base.pt(dropAt.x, y), base.pt(dropAt.x + dropAt.z, y + n * 22), IM_COL32(36, 26, 15, 250));
        for (int i = 0; i < n; ++i) {
            const ImVec2 a = base.pt(dropAt.x, y + i * 22), b = base.pt(dropAt.x + dropAt.z, y + (i + 1) * 22);
            const bool hot = mx >= a.x && mx < b.x && my >= a.y && my < b.y;
            if (hot || i + g_dropFirst == drop->d1)
                base.dl->AddRectFilled(a, b, hot ? IM_COL32(120, 96, 60, 255) : IM_COL32(98, 96, 109, 255));
            base.dl->PushClipRect(a, b, true);
            boxText(base, o[i + g_dropFirst], dropAt.x + 7, y + i * 22 + 1, 0, 1, 3);
            base.dl->PopClipRect();
            g_dropHits.push_back({i + g_dropFirst, a.x, a.y, b.x, b.y});
        }
        base.dl->AddRect(base.pt(dropAt.x, y), base.pt(dropAt.x + dropAt.z, y + n * 22), IM_COL32(200, 170, 110, 220));
    }

    g_overNow.clear();
    if (!drop) for (size_t i = g_scrHits.size(); i-- > 0; ) {
        const Hit& q = g_scrHits[i];
        if (mx < q.x0 || mx >= q.x1 || my < q.y0 || my >= q.y1) continue;
        if (!q.w->clicks) continue;
        if (q.w->hovers) g_overNow = q.w->name + "\t" + std::to_string(q.w->widget) + "\t" +
                                     std::to_string(q.w->d1) + "\t" + std::to_string(q.w->d2);
        break;
    }
}

bool visiblePanel(const Widget& w) { return w.extra != "#2"; }

} // namespace

/* The host counts pop-ups and messages from 1 again. The render thread does
 * the forgetting, as it owns all but g_hud. */
static std::atomic<bool> g_reset{false};
void liveHudReset()
{
    { std::lock_guard<std::mutex> lk(g_mu); g_hud = std::make_shared<Hud>(); }
    g_reset = true;
}

void liveHudIngest(const char* text, size_t n)
{
    auto h = std::make_shared<Hud>();
    h->raw.assign(text, n);
    bool first = true;
    for (const std::string& line : split(h->raw, '\n')) {
        const std::vector<std::string> f = split(line, '\t');
        if (first) {
            first = false;
            if (f.size() < 5 || f[0] != "HUD") { fprintf(stderr, "[hud] bad interface text\n"); return; }
            h->w = std::max(1, atoi(f[1].c_str())); h->h = std::max(1, atoi(f[2].c_str()));
            for (const std::string& u : split(f[3], ',')) {
                int o, id;
                if (sscanf(u.c_str(), "%d:%d", &o, &id) == 2) h->selected.push_back({o, id});
            }
            h->mode = atoi(f[4].c_str());
            if (f.size() > 5) h->me = atoi(f[5].c_str());
            continue;
        }
        if (f[0] == "CITY" && f.size() >= 3) {
            h->city = true; h->cityX = atoi(f[1].c_str()); h->cityY = atoi(f[2].c_str());
            continue;
        }
        if (f[0] == "WORK" && f.size() >= 7) {
            h->plots.push_back({atoi(f[1].c_str()), atoi(f[2].c_str()), f[3] == "1",
                                {atoi(f[4].c_str()), atoi(f[5].c_str()), atoi(f[6].c_str())}});
            continue;
        }
        if (f[0] == "VIEW" && f.size() >= 2) { h->view.mask = atoi(f[1].c_str()); continue; }
        if (f[0] == "ICON" && f.size() >= 4) { (f[1] == "b" ? h->view.bonus : h->view.unit)[atoi(f[2].c_str())] = f[3]; continue; }
        if (f[0] == "YIELDS" && f.size() >= 2) { h->view.yields = f[1]; continue; }
        if (f[0] == "SIGN" && f.size() >= 5) {
            h->signs.push_back({atoi(f[1].c_str()), atoi(f[2].c_str()), atoi(f[3].c_str()), f[4]});
            continue;
        }
        if (f[0] == "LOOK" && f.size() >= 4) {
            h->look = atoi(f[1].c_str()); h->lookX = atoi(f[2].c_str()); h->lookY = atoi(f[3].c_str());
            continue;
        }
        if (f[0] == "QUIT") { h->quit = true; continue; }
        if (f[0] == "MOUSE") { h->mouse = true; continue; }
        if (f[0] == "HOVER") { h->hover = true; continue; }
        if (f[0] == "SCREEN" && f.size() >= 6) {
            h->screen = atoi(f[1].c_str());
            h->sx = (float)atof(f[2].c_str()); h->sy = (float)atof(f[3].c_str());
            h->sw = (float)atof(f[4].c_str()); h->sh = (float)atof(f[5].c_str());
            h->over = f.size() > 6 && (f[6] == "1" || f[6] == "4");   /* 4: over black */
            h->world = f.size() > 6 && f[6] != "0" && f[6] != "4";
            h->part = f.size() > 6 && f[6] == "5";
            h->beside = h->part || (f.size() > 6 && f[6] == "3");
            continue;
        }
        if (f[0] == "MARK" && f.size() >= 3) {
            unsigned c = 0xffffff;
            sscanf(f[1].c_str(), "%x", &c);
            MapMark m{0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff), {}};
            for (const std::string& r : split(f[2], ' ')) {
                int a = 0, n = 1;
                if (sscanf(r.c_str(), "%d:%d", &a, &n) >= 1) m.runs.push_back({a, n});
            }
            h->marks.push_back(std::move(m));
            continue;
        }
        if (f[0] == "AIM" && f.size() >= 3) { h->aimX = atoi(f[1].c_str()); h->aimY = atoi(f[2].c_str()); continue; }
        if (f[0] == "MSG" && f.size() >= 5) {
            int r = 255, g = 255, b = 255;
            sscanf(f[3].c_str(), "%d,%d,%d", &r, &g, &b);
            h->messages.push_back({atoi(f[1].c_str()), atoi(f[2].c_str()), IM_COL32(r, g, b, 255), f[4]});
            continue;
        }
        if (f[0] == "POPUP" && f.size() >= 3) {
            h->popup = atoi(f[1].c_str()); h->popupOk = f[2] == "1";
            if (f.size() > 3) h->popupEsc = atoi(f[3].c_str());
            continue;
        }
        if (f[0] == "PART" && f.size() >= 10 && f[2].size() == 1) {
            Part q;
            q.index = atoi(f[1].c_str()); q.kind = f[2][0]; q.widget = atoi(f[3].c_str());
            q.d1 = atoi(f[4].c_str()); q.d2 = atoi(f[5].c_str()); q.on = f[6] == "1";
            q.just = atoi(f[7].c_str()); q.tex = f[8]; q.text = f[9];
            h->parts.push_back(std::move(q));
            continue;
        }
        if (f[0] == "HELP" && f.size() >= 6) {
            h->helpSeq = atoi(f[1].c_str());
            h->helpX = (float)atof(f[2].c_str()); h->helpY = (float)atof(f[3].c_str());
            h->helpW = std::max(100.f, (float)atof(f[4].c_str())); h->help = f[5];
            continue;
        }
        if (f.size() < 15 || f[0].size() != 1) continue;
        Widget w;
        w.kind = f[0][0]; w.name = f[1];
        w.x = (float)atof(f[2].c_str()); w.y = (float)atof(f[3].c_str());
        w.w = (float)atof(f[4].c_str()); w.h = (float)atof(f[5].c_str());
        w.tex = f[6]; w.widget = atoi(f[7].c_str()); w.d1 = atoi(f[8].c_str()); w.d2 = atoi(f[9].c_str());
        const int fl = atoi(f[10].c_str());
        w.enabled = fl & 1; w.on = fl & 2; w.clicks = fl & 4; w.hovers = fl & 8;
        w.just = atoi(f[11].c_str()); w.font = atoi(f[12].c_str());
        w.extra = f[13]; w.text = f[14];
        (h->screen ? h->onScreen : h->widgets).push_back(std::move(w));
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_hud->widgets.empty())
        fprintf(stderr, "[hud] interface received: %zu widgets for %dx%d\n", h->widgets.size(), h->w, h->h);
    g_hud = h;
}

std::string liveHudText() { return current()->raw; }

bool liveHudFilm(FilmBox& film)
{
    const std::shared_ptr<const Hud> h = current();
    if (!screenShown(*h)) return false;
    for (const Widget& w : h->onScreen) if (w.kind == 'Y') { film = { w.d1, w.text, w.d2 == 1 }; return true; }
    return false;
}
void liveHudFilmPicture(bgfx::TextureHandle picture, float aspect) { g_filmPicture = picture; g_filmAspect = aspect; }
bool liveHudFilmEnded(int serial) { return g_filmOver == serial; }
std::string liveHudFilmOver(int serial)
{
    if (g_filmOver == serial) return "";
    g_filmOver = serial;
    return "screen\tfilm\t" + std::to_string(serial);
}

void liveHudLayoutSize(int W, int H, int& w, int& h)
{
    /* CvMainInterface overlaps itself below 1024 x 700. */
    const float k = std::min(1.f, std::min(W / 1024.f, H / 700.f));
    w = (int)(W / k + 0.5f); h = (int)(H / k + 0.5f);
}

std::vector<ModelBox> liveHudModelBoxes(int W, int H)
{
    std::vector<ModelBox> out;
    const std::shared_ptr<const Hud> h = current();
    const bool screen = screenShown(*h);
    float k = std::min((float)W / h->w, (float)H / h->h);
    const float hudK = k;
    if (screen && (h->sy < 0 || h->sx < 0 || h->sy + h->sh > h->h + 1 || h->sx + h->sw > h->w + 1))
        k *= std::min(1.f, std::min(h->w / h->sw, h->h / h->sh));       /* as drawScreen() */
    auto add = [&](const std::vector<Widget>& from, float scale) {
        for (const Widget& w : from) {
            ModelBox b;
            if ((w.kind != 'U' && w.kind != 'F') || !modelBox(w, scale, b)) continue;
            bool twice = false;
            for (const ModelBox& o : out) twice |= o.key == b.key;
            if (!twice) out.push_back(b);
        }
    };
    if (screen) add(h->onScreen, k);
    if (!screen || h->world) add(h->widgets, hudK);         /* still in sight around the screen */
    return out;
}
void liveHudModelPicture(const std::string& key, bgfx::TextureHandle picture)
{
    if (bgfx::isValid(picture)) g_pictures[key] = picture; else g_pictures.erase(key);
}
void liveHudModelProgram(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler) { g_modelProg = prog; g_modelSampler = sampler; }

void liveHudAdopt()
{
    if (g_reset.exchange(false)) {
        g_popShown = false; g_popAnswered = g_popSerial = 0; g_editing = -1;
        g_edits.clear(); g_msgSince.clear(); g_helpKey.clear();
        g_scrSerial = g_scrClosed = g_filmOver = 0;
    }
    g_drawn = current();
}
void liveHudRender(int W, int H, float mx, float my)
{
    liveHudAdopt();
    g_hits.clear(); g_shown.clear();
    if (g_drawn->widgets.empty() && !screenShown(*g_drawn)) return;
    /* Until modhost has laid it out for a new window size, squeeze the old one. */
    const float k = std::min((float)W / g_drawn->w, (float)H / g_drawn->h);
    Painter p{ImGui::GetBackgroundDrawList(), k};
    const bool screen = screenShown(*g_drawn);
    /* Most screens ask not to have the world drawn behind them. */
    const float away = screen && !g_drawn->beside ? 1e6f : 0;
    mx += away;
    if (screen && !g_drawn->world) p.dl->AddRectFilled(ImVec2(0, 0), ImVec2((float)W, (float)H), IM_COL32(0, 0, 0, 255));

    const Widget* hover = nullptr;
    for (const Widget& w : g_drawn->widgets)
        if (w.kind == 'B' && mx >= w.x * k && mx < (w.x + w.w) * k && my >= w.y * k && my < (w.y + w.h) * k) hover = &w;

    for (const Widget& w : g_drawn->widgets) {
        if (screen && g_drawn->over && !g_drawn->world) break;     /* only black around a talk */
        ImVec4 r(w.x, w.y, w.x + w.w, w.y + w.h);
        switch (w.kind) {
        case 'P': if (!visiblePanel(w)) continue; p.panel(w); break;
        case 'I': p.image(w.tex, w.x, w.y, w.w, w.h, IM_COL32_WHITE); break;
        case 'B': p.button(w, &w == hover); break;
        case 'S': p.bar(w); break;
        case 'T': case 'M': r = p.text(w); break;
        case 'Z': {                              /* a list that scrolls */
            int at, shown, all;
            if (sscanf(w.extra.c_str(), "table:%d:%d:%d", &at, &shown, &all) == 3 && all > shown && shown > 0) {
                const float x1 = w.x + w.w - 2, x0 = x1 - 5, span = w.h - 4;
                p.dl->AddRectFilled(p.pt(x0, w.y + 2), p.pt(x1, w.y + 2 + span), IM_COL32(0, 0, 0, 110), 2);
                p.dl->AddRectFilled(p.pt(x0, w.y + 2 + span * at / all), p.pt(x1, w.y + 2 + span * (at + shown) / all),
                                    IM_COL32(190, 160, 110, 220), 2);
            }
            break;
        }
        case 'N': drawMinimap(p.dl, r.x * k, r.y * k, r.z * k, r.w * k); break;
        case 'U': p.model(w); continue;          /* clicks go to the map behind */
        case 'F': p.model(w); break;             /* the player's flag; a click shows the capital */
        default: continue;
        }
        g_hits.push_back({&w, r.x * k, r.y * k, r.z * k, r.w * k});
    }
    if (screen) {
        mx -= away;
        if (g_drawn->beside) drawMessages(p, *g_drawn, W / k);
        g_popShown = false;                      /* waits until the screen is closed */
        g_linkHits.clear(); g_linksOn = true;
        const bool dim = g_drawn->over;
        if (dim) p.dl->AddRectFilled(ImVec2(0, 0), ImVec2((float)W, (float)H), IM_COL32(0, 0, 0, 120));
        drawScreen(p, *g_drawn, mx, my);
        for (const Widget& w : g_drawn->onScreen) if (w.kind == 'Y' && w.d2 == 1) {
            p.dl->AddRectFilled(ImVec2(0, 0), ImVec2((float)W, (float)H), IM_COL32(0, 0, 0, 255));
            if (g_filmOver == w.d1 || !bgfx::isValid(g_filmPicture)) continue;
            const float fw = std::min((float)W, H * g_filmAspect), fh = fw / g_filmAspect;
            p.dl->AddImage(texId(g_filmPicture), ImVec2((W - fw) / 2, (H - fh) / 2), ImVec2((W + fw) / 2, (H + fh) / 2));
        }
        g_linksOn = false;
        if (dim || g_drawn->beside) drawPopup(p, *g_drawn, W / k, H / k, mx, my);
    } else {
        drawMessages(p, *g_drawn, W / k);
        drawPopup(p, *g_drawn, W / k, H / k, mx, my);
    }
    drawHelp(p, *g_drawn, W / k, H / k, mx, my);
}

bool liveHudPopup() { return g_popShown; }
int liveHudMe() { return current()->me; }

/* Such a screen leaves the keys, the camera and the rest of the window alone. */
static bool shownBeside() { return g_drawn && g_drawn->beside && screenShown(*g_drawn); }
bool liveHudBeside() { return shownBeside() && !g_drawn->part; }
bool liveHudAim(int& x, int& y)
{
    if (!liveHudBeside() || g_drawn->aimX < 0) return false;
    x = g_drawn->aimX; y = g_drawn->aimY;
    return true;
}
static bool onBeside(float mx, float my)
{
    if (!shownBeside() || g_popShown) return false;
    if (!g_dropOpen.empty()) return true;        /* its list may hang out of the panel */
    for (const ImVec4& r : g_scrPanels) if (mx >= r.x && mx < r.z && my >= r.y && my < r.w) return true;
    for (const Hit& h : g_scrHits)
        if ((strchr("BDHER", h.w->kind) || (h.w->clicks && h.w->widget >= 0 && h.w->widget != 35)) && mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1) return true;
    return false;
}
bool liveHudScreen() { return g_drawn && screenShown(*g_drawn) && !g_drawn->beside && !(g_drawn->over && g_popShown); }

static std::string screenAction(const char* verb, const Widget& w)
{
    return std::string("screen\t") + verb + "\t" + w.name + "\t" + std::to_string(w.widget) + "\t" +
           std::to_string(w.d1) + "\t" + std::to_string(w.d2);
}

bool liveHudScreenClick(float mx, float my, bool left, std::string& action)
{
    action.clear();
    g_boxName.clear();
    if (!liveHudScreen() && !onBeside(mx, my)) return false;
    if (FilmBox f; liveHudFilm(f) && f.full) { action = liveHudFilmOver(f.serial); return true; }
    if (!g_dropOpen.empty()) {
        for (const DropHit& h : g_dropHits)
            if (mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1)
                action = "screen\tpick\t" + g_dropOpen + "\t" + std::to_string(h.item);
        g_dropOpen.clear();
        return true;
    }
    if (left) for (const Bar& b : g_bars)
        if (mx >= b.x0 && mx < b.x1 && my >= b.y0 && my < b.y1) {
            g_dragging = true; g_dragName = b.name; g_dragAcross = b.across;
            return true;
        }
    if (left) for (const LinkHit& h : g_linkHits)
        if (mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1) {
            action = "screen\tlink\t" + h.to;
            return true;
        }
    const int general = 35;
    for (size_t i = g_scrHits.size(); i-- > 0; ) {
        const Hit& h = g_scrHits[i];
        if (mx < h.x0 || mx >= h.x1 || my < h.y0 || my >= h.y1) continue;
        const Widget& w = *h.w;
        const bool does = w.widget >= 0 && w.widget != general;
        if (w.kind == 'D') { if (left) { g_dropOpen = w.name; g_dropFirst = 0; } return true; }
        if (w.kind == 'E') { if (left) { g_boxName = w.name; g_boxText = g_boxSent = w.text; g_boxMost = std::max(1, w.d1); } return true; }
        if (w.kind == 'H') {
            const float r = (h.y1 - h.y0) / 2, len = std::max(1.f, h.x1 - h.x0 - 2 * r);
            const int stop = std::clamp((int)lroundf((mx - h.x0 - r) / len * w.d2), 0, std::max(0, w.d2));
            if (left) action = "screen\tslide\t" + w.name + "\t" + std::to_string(stop);
            return true;
        }
        if (w.kind == 'R') {
            if (!w.clicks) continue;
            if (left) action = "screen\trow\t" + w.name + "\t" + std::to_string(w.d1) + "\t" +
                               std::to_string((int)((mx - h.left) / h.k));
            return true;
        }
        if (w.kind == 'B') {
            if (!w.clicks) continue;             /* the mouse goes through it */
            if (w.enabled) action = screenAction(left ? "click" : "rclick", w);
            return true;
        }
        if (w.clicks && w.enabled && (does || w.kind == 'T')) {
            action = screenAction(left ? "click" : "rclick", w);
            return true;
        }
    }
    return true;
}

void liveHudScreenClose(std::string& action)
{
    action.clear();
    if (!liveHudScreen()) return;
    if (FilmBox f; liveHudFilm(f) && f.full) { action = liveHudFilmOver(f.serial); return; }
    if (!g_dropOpen.empty()) { g_dropOpen.clear(); return; }
    g_scrClosed = g_drawn->screen;
    action = "screen\tclose";
}

void liveHudScreenScroll(float dx, float dy)
{
    const Area* best = nullptr; float size = 0;
    for (const Area& a : g_areas) {
        const float s = (a.x1 - a.x0) * (a.y1 - a.y0);
        if ((dx != 0 ? a.moreX : a.moreY) > 0 && s > size) { best = &a; size = s; }
    }
    if (best) { ImVec2& s = g_scrScroll[best->name]; s.x += dx; s.y += dy; }
}

bool liveHudScreenHover(std::string& action)
{
    action.clear();
    if (!liveHudScreen()) {                      /* the main interface, for scripts that want to know */
        if (!g_drawn || !g_drawn->hover) return false;
        const ImVec2 at = ImGui::GetIO().MousePos;
        if (!g_drawn->part || !onBeside(at.x, at.y)) g_overNow.clear();      /* else drawScreen() found it */
        if (!g_popShown && g_overNow.empty()) for (size_t i = g_hits.size(); i-- > 0; ) {
            const Hit& q = g_hits[i];
            if (at.x < q.x0 || at.x >= q.x1 || at.y < q.y0 || at.y >= q.y1 || !q.w->clicks) continue;
            if (q.w->kind == 'P' || q.w->kind == 'N') continue;
            g_overNow = q.w->name + "\t" + std::to_string(q.w->widget) + "\t" + std::to_string(q.w->d1) + "\t" + std::to_string(q.w->d2);
            break;
        }
    }
    if (g_overNow == g_overTold) return false;
    /* First what was left, then what was entered. */
    if (!g_overTold.empty()) { action = "screen\toff\t" + g_overTold; g_overTold.clear(); }
    else { action = "screen\ton\t" + g_overNow; g_overTold = g_overNow; }
    return true;
}

bool liveHudPopupClick(float mx, float my, bool left, std::string& action)
{
    action.clear();
    if (!g_popShown) return false;
    if (left) for (const PopHit& h : g_popHits) {
        if (mx < h.x0 || mx >= h.x1 || my < h.y0 || my >= h.y1) continue;
        if (h.grey) break;
        if (g_edits.count(h.item)) {
            g_editing = h.item;
            Edit& e = g_edits[h.item];
            if (e.text != "*****") e.fresh = false;       /* a password: typing replaces the stars */
            break;
        }
        int item = h.item;
        /* A slider's answer carries where it was clicked. */
        if (h.p && h.p->kind == 'v') item += 1000 * (1 + (int)lroundf(h.p->d2 * (mx - h.x0) / (h.x1 - h.x0)));
        action = "ui\tpopup\t" + std::to_string(g_popSerial) + "\t" + std::to_string(item);
        if (!h.keepsOpen) g_popAnswered = g_popSerial;
        break;
    }
    /* The research icons along the top answer the research question too, and
     * the advisors may be looked at before answering. */
    if (left && action.empty() && (mx < g_popRect.x || mx >= g_popRect.z || my < g_popRect.y || my >= g_popRect.w)) {
        std::string hud;
        if (liveHudClick(mx, my, hud) && (hud.compare(0, 18, "hud\tResearchButton") == 0 || hud.find("AdvisorButton\t") != std::string::npos)) return false;
    }
    return true;
}

bool liveHudPopupKept() { return g_popAnswered != g_popSerial; }

bool liveHudQuit() { return g_drawn && g_drawn->quit; }

bool liveHudPopupKey(bool escape, std::string& action)
{
    action.clear();
    if (!g_popShown) return false;
    if (g_drawn && g_drawn->popupOk && !(escape && g_drawn->popupEsc >= 0)) {
        action = "ui\tpopup\t" + std::to_string(g_popSerial) + "\t-1";
        g_popAnswered = g_popSerial;
    } else if (escape && g_drawn && g_drawn->popupEsc >= 0) {
        action = "ui\tpopup\t" + std::to_string(g_popSerial) + "\t" + std::to_string(g_drawn->popupEsc);
        g_popAnswered = g_popSerial;
    }
    return true;
}

static bool boxTyping() { return !g_popShown && !g_boxName.empty(); }
bool liveHudTyping() { return boxTyping() || (g_popShown && g_edits.count(g_editing) != 0); }
static std::string boxAction(bool enter)
{
    std::string hex;
    char b[3];
    for (unsigned char c : g_boxText) { snprintf(b, sizeof b, "%02x", c); hex += b; }
    g_boxSent = g_boxText;
    return "screen\tedit\t" + g_boxName + "\t" + hex + "\t" + (enter ? "1" : "0");
}
bool liveHudBoxKey(bool enter, std::string& action)
{
    action.clear();
    if (!boxTyping()) return false;
    if (enter) action = boxAction(true);
    g_boxName.clear();
    return true;
}
bool liveHudMouse(float mx, float my, int buttons, float wheel, float W, float H, double now, std::string& action)
{
    static int x = -1, y = -1, held = 0; static float turned = 0; static double next = 0;
    turned += wheel;
    if (!g_drawn || !g_drawn->mouse) { turned = 0; return false; }
    const float k = std::min(W / g_drawn->w, H / g_drawn->h);
    const int nx = (int)(mx / k), ny = (int)(my / k);
    if (nx == x && ny == y && buttons == held && turned == 0) return false;
    if (buttons == held && now < next) return false;            /* a press is told at once */
    next = now + 0.15; x = nx; y = ny; held = buttons;
    action = "ui\tmouse\t" + std::to_string(x) + "\t" + std::to_string(y) + "\t" + std::to_string(held) + "\t" + std::to_string((int)(turned * 120));
    turned = 0;
    return true;
}
bool liveHudBoxTold(std::string& action)
{
    if (!boxTyping() || g_boxSent == g_boxText) return false;
    action = boxAction(false);
    return true;
}
std::vector<MapMark> liveHudMarks() { return liveHudBeside() ? g_drawn->marks : std::vector<MapMark>(); }
void liveHudType(const char* utf8)
{
    if (!liveHudTyping()) return;
    Edit box{g_boxText, g_boxMost, false};
    Edit& e = boxTyping() ? box : g_edits[g_editing];
    if (e.fresh) { e.text.clear(); e.fresh = false; }
    int letters = 0;
    for (char c : e.text) letters += (c & 0xC0) != 0x80;
    /* 90 bytes: what fits one action as hex. */
    for (size_t i = 0; utf8[i]; ) {
        size_t j = i + 1;
        while ((utf8[j] & 0xC0) == 0x80) ++j;
        if (letters < e.most && e.text.size() + (j - i) <= 90 && (unsigned char)utf8[i] >= 32) {
            e.text.append(utf8 + i, j - i); ++letters;
        }
        i = j;
    }
    if (&e == &box) g_boxText = box.text;
}
void liveHudBackspace()
{
    if (!liveHudTyping()) return;
    std::string* t = &g_boxText;
    if (!boxTyping()) {
        Edit& e = g_edits[g_editing];
        if (e.fresh) { e.text.clear(); e.fresh = false; return; }
        t = &e.text;
    }
    while (!t->empty()) {
        const char c = t->back();
        t->pop_back();
        if ((c & 0xC0) != 0x80) break;
    }
}
std::vector<std::string> liveHudPopupEdits()
{
    std::vector<std::string> out;
    for (const auto& [i, e] : g_edits) {
        std::string s = "ui\tedit\t" + std::to_string(g_popSerial) + "\t" + std::to_string(i) + "\t";
        for (unsigned char c : e.text) { char b[3]; snprintf(b, sizeof b, "%02x", c); s += b; }
        out.push_back(s);
    }
    return out;
}

bool liveHudWheel(float dy, float mx, float my, std::string& action)
{
    action.clear();
    if (liveHudScreen() || onBeside(mx, my)) {
        if (!g_dropOpen.empty()) { g_dropFirst -= dy > 0 ? 3 : -3; return true; }
        for (size_t i = g_areas.size(); i-- > 0; ) {         /* innermost first */
            const Area& a = g_areas[i];
            if (mx < a.x0 || mx >= a.x1 || my < a.y0 || my >= a.y1) continue;
            ImVec2& s = g_scrScroll[a.name];
            if (a.moreY > 0 && !ImGui::GetIO().KeyShift) { s.y -= dy * 60; return true; }
            if (a.moreX > 0) { s.x -= dy * 120; return true; }
        }
        return true;
    }
    if (!g_popShown) {
        for (const Hit& h : g_hits)
            if (h.w->kind == 'Z' && mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1) {
                const int lines = (dy > 0 ? -1 : 1) * (h.w->extra.empty() ? 1 : 3);
                action = "ui\tscroll\t" + std::to_string(h.w->d1) + "\t" + std::to_string(lines);
                return true;
            }
        return false;
    }
    g_popScroll = std::min(std::max(g_popScroll - dy * 48, 0.f), g_popMaxScroll);
    return true;
}

bool liveHudHover(float mx, float my, std::string& key)
{
    key.clear();
    const int general = 35;
    auto ask = [&](int w, int a, int b) {
        if (w >= 0 && w != general)
            key = "ui\thelp\t" + std::to_string(w) + "\t" + std::to_string(a) + "\t" + std::to_string(b);
    };
    g_onBeside = onBeside(mx, my);
    if (liveHudScreen() || g_onBeside) {
        if (g_dropOpen.empty()) for (size_t i = g_scrHits.size(); i-- > 0 && key.empty(); ) {
            const Hit& h = g_scrHits[i];
            if (mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1 && h.w->kind != 'R') ask(h.w->widget, h.w->d1, h.w->d2);
        }
        return true;
    }
    if (g_popShown) {
        for (const PopHit& h : g_popHits)
            if (h.p && mx >= h.x0 && mx < h.x1 && my >= h.y0 && my < h.y1) ask(h.p->widget, h.p->d1, h.p->d2);
        return true;
    }
    bool solid = false;
    for (size_t i = g_hits.size(); i-- > 0; ) {
        const Hit& h = g_hits[i];
        if (mx < h.x0 || mx >= h.x1 || my < h.y0 || my >= h.y1) continue;
        const Widget& w = *h.w;
        if (w.kind == 'N') return true;
        ask(w.widget, w.d1, w.d2);
        if (!key.empty() || w.kind == 'B') return true;
        solid = solid || (w.clicks && (w.kind == 'I' || (w.kind == 'P' && w.extra.compare(0, 6, "Panel_") == 0)));
    }
    return solid;
}

bool liveHudHelp(const std::string& key, double now, std::string& action)
{
    if (key != g_helpKey) { g_helpKey = key; g_helpSince = now; g_helpAsked = false; }
    if (g_helpAsked || key.empty() || now - g_helpSince < 0.3) return false;
    g_helpAsked = true;
    action = key + "\t" + std::to_string(++g_helpSeq);
    return true;
}

bool liveHudClick(float mx, float my, std::string& action)
{
    action.clear();
    for (size_t i = g_hits.size(); i-- > 0; ) {
        const Hit& h = g_hits[i];
        if (mx < h.x0 || mx >= h.x1 || my < h.y0 || my >= h.y1) continue;
        const Widget& w = *h.w;
        const int general = 35;                  /* WIDGET_GENERAL: does nothing by itself */
        if (w.kind == 'N') {
            char b[64];
            snprintf(b, sizeof b, "minimap\t%.4f\t%.4f", (mx - h.x0) / (h.x1 - h.x0), (my - h.y0) / (h.y1 - h.y0));
            action = b;
            return true;
        }
        if (w.kind == 'B') {
            if (w.enabled && w.clicks)
                action = "hud\t" + w.name + "\t" + std::to_string(w.widget) + "\t" +
                         std::to_string(w.d1) + "\t" + std::to_string(w.d2);
            return true;
        }
        const bool own = g_drawn && g_drawn->hover && w.kind == 'T';      /* the script knows it by its name */
        if (w.kind != 'P' && w.clicks && w.enabled && w.widget >= 0 && (w.widget != general || own)) {
            action = "hud\t" + w.name + "\t" + std::to_string(w.widget) + "\t" +
                     std::to_string(w.d1) + "\t" + std::to_string(w.d2);
            return true;
        }
        /* Solid parts keep the click from the map; text and shades don't. */
        if (w.clicks && (w.kind == 'I' || (w.kind == 'P' && w.extra.compare(0, 6, "Panel_") == 0))) return true;
    }
    return false;
}

bool liveHudIsSelected(int owner, int id)
{
    const auto h = current();
    return std::find(h->selected.begin(), h->selected.end(), std::make_pair(owner, id)) != h->selected.end();
}
bool liveHudHasSelection() { return !current()->selected.empty(); }
bool liveHudHead(int& owner, int& id)
{
    const auto h = current();
    if (h->selected.empty()) return false;
    owner = h->selected[0].first; id = h->selected[0].second;
    return true;
}
int liveHudMode() { return current()->mode; }
bool liveHudScripted() { return current()->hover; }

bool liveHudCity(int& x, int& y)
{
    const auto h = current();
    if (h->city) { x = h->cityX; y = h->cityY; }
    return h->city;
}
std::vector<CityPlot> liveHudCityPlots() { return current()->plots; }
std::vector<MapSign> liveHudSigns() { return current()->signs; }
bool liveHudReady() { return current()->widgets.size() > 20; }
std::shared_ptr<const MapView> liveHudView() { const auto h = current(); return std::shared_ptr<const MapView>(h, &h->view); }
void liveHudDrawMapIcon(const std::string& picture, float cx, float cy, float size, unsigned frame)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const float r = size * 0.5f;
    dl->AddCircleFilled(ImVec2(cx, cy), r + 2, IM_COL32(0, 0, 0, 170));
    const bgfx::TextureHandle t = interfaceTexture(picture);
    if (bgfx::isValid(t)) dl->AddImageRounded(texId(t), ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, r);
    dl->AddCircle(ImVec2(cx, cy), r, frame, 0, std::max(1.5f, size * 0.06f));
}
float liveHudTextWidth(const std::string& text, float px) { return layoutText(text, 14, 0)[0].w * px / 14; }
void liveHudDrawText(const std::string& text, float cx, float cy, float px)
{
    const float k = px / 14;
    Painter p{ImGui::GetBackgroundDrawList(), k};
    Widget w;
    w.kind = 'T'; w.text = text; w.font = 2; w.just = 4;
    w.x = cx / k; w.y = cy / k - 14 * 1.25f * 0.5f;
    const bool links = g_linksOn; g_linksOn = false;
    p.text(w);
    g_linksOn = links;
}

bool liveHudCityStep(int dir, std::string& action)
{
    const auto h = current();
    for (const Widget& w : h->widgets)
        if (w.name == (dir > 0 ? "CityScrollPlus" : "CityScrollMinus") && w.enabled && w.clicks) {
            action = "hud\t" + w.name + "\t" + std::to_string(w.widget) + "\t" +
                     std::to_string(w.d1) + "\t" + std::to_string(w.d2);
            return true;
        }
    return false;
}

void liveHudDrawYield(const CityPlot& p, float sx, float sy, float size)
{
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    const IconSheet& s = iconSheet(size < 60);
    if (!s.ok) return;
    const float h = std::min(std::max(size * 0.20f, 10.f), 24.f), step = h * 0.62f;
    const ImU32 tint = p.worked ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 170);
    int rows = 0;
    for (int n : p.yield) rows += n > 0;
    float y = sy - rows * h * 0.5f;
    for (int i = 0; i < 3; ++i) {
        const int n = p.yield[i];
        if (n <= 0 || i >= (int)s.cells[0].size()) continue;
        const auto& c = s.cells[0][i];
        const float ch = (float)(s.pitch - 1), w = h * c.second / ch;
        const ImVec2 u0((float)c.first / s.width, (float)s.top / s.height),
                     u1((float)(c.first + c.second) / s.width, (s.top + ch) / s.height);
        /* More than five are one icon and a number. */
        const int shown = n > 5 ? 1 : n;
        float x = sx - (w + step * (shown - 1) + (n > 5 ? h * 0.7f : 0)) * 0.5f;
        for (int k = 0; k < shown; ++k, x += step)
            dl->AddImage(texId(s.tex), ImVec2(x, y), ImVec2(x + w, y + h), u0, u1, tint);
        if (n > 5) {
            const std::string t = std::to_string(n);
            x += w - step;
            dl->AddText(interfaceFont(), h, ImVec2(x + 1, y + 1), IM_COL32(0, 0, 0, 220), t.c_str());
            dl->AddText(interfaceFont(), h, ImVec2(x, y), tint, t.c_str());
        }
        y += h;
    }
}

bool liveHudLook(int& x, int& y)
{
    static int seen = 0;
    const auto h = current();
    if (h->look == 0 || h->look == seen) return false;
    seen = h->look; x = h->lookX; y = h->lookY;
    return true;
}

} // namespace cv4engine
