// menu.cpp — see menu.h.
#include "menu.h"
#include "platform.h"
#include "asset_roots.h"
#include "live_hud.h"
#include "map_layers.h"
#include "settings.h"
#include "setup_data.h"
#include "theme.h"
#include <random>
#include <SDL3/SDL.h>
#include <imgui/imgui.h>
#include <pugixml.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>

namespace cv4engine {
namespace {

pugi::xml_document g_doc;
pugi::xml_node g_root;
std::string g_page = "main", g_from = "main";     /* g_from: the page a screen goes back to */
std::string g_action, g_sound;

/* ---- controls ------------------------------------------------------------- */

const char* const kBtn = "GFC_CtrlTheme_Bitmap_Control_Button_Skin_";
const ImU32 kWhite = IM_COL32(255, 255, 255, 255), kGrey = IM_COL32(160, 150, 135, 255);
enum Align { Left, Middle, Right };

struct Ui {
    ImDrawList* dl = nullptr;
    float k = 1, w = 0, h = 0, mx = 0, my = 0, wheel = 0;
    bool click = false, held = false, twice = false, under = false;       /* under: an open list takes the mouse */
    float cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;                             /* what can be seen and hit */

    struct List { std::string id; float x = 0, y = 0, w = 0; std::vector<std::string> items; int sel = -1; float scroll = 0; bool fresh = false; } list;
    std::string picked; int pickedAt = -1;
    std::string drag; float dragOff = 0;

    void begin(float W, float H, float wh)
    {
        ImGuiIO& io = ImGui::GetIO();
        k = std::max(H / 1080.0f, 1.0f);
        k = std::max(0.5f, std::min(k, std::min(W / 1000.0f, H / 660.0f)));
        w = W / k; h = H / k; mx = io.MousePos.x / k; my = io.MousePos.y / k; wheel = wh;
        click = io.MouseClicked[0]; held = io.MouseDown[0]; twice = io.MouseDoubleClicked[0];
        if (!held) drag.clear();
        cx0 = cy0 = 0; cx1 = w; cy1 = h;
        under = !list.id.empty();
        ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(W, H));
        ImGui::Begin("##menu", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground
                                      | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        dl = ImGui::GetWindowDrawList();
    }
    void end() { drawList(); ImGui::End(); }

    bool over(float x, float y, float ww, float hh) const
    {
        return !under && mx >= std::max(x, cx0) && mx < std::min(x + ww, cx1) && my >= std::max(y, cy0) && my < std::min(y + hh, cy1);
    }
    bool visible(float y, float hh) const { return y + hh > cy0 && y < cy1; }
    void clip(float x, float y, float ww, float hh)
    {
        cx0 = x; cy0 = y; cx1 = x + ww; cy1 = y + hh;
        dl->PushClipRect(ImVec2(x * k, y * k), ImVec2(cx1 * k, cy1 * k), true);
    }
    void unclip() { dl->PopClipRect(); cx0 = cy0 = 0; cx1 = w; cy1 = h; }

    static float width(const std::string& s, float px) { return interfaceFont()->CalcTextSizeA(px, 1e9f, 0, s.c_str()).x; }
    /* `room`: longer texts end in "..." */
    void text(float x, float y, const std::string& s, float px, ImU32 c = kWhite, Align a = Left, float room = 0, bool shadow = true)
    {
        std::string t = s;
        if (room > 0 && width(t, px) > room) {
            while (!t.empty() && width(t + "...", px) > room) { t.pop_back(); while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back(); if (!t.empty() && (unsigned char)t.back() >= 0xC0) t.pop_back(); }
            t += "...";
        }
        if (a != Left) x -= width(t, px) * (a == Middle ? 0.5f : 1.0f);
        ImFont* f = interfaceFont();
        const ImVec2 at(floorf(x * k), floorf((y - px * 0.42f) * k));         /* y: the middle of the line */
        if (shadow) dl->AddText(f, px * k, ImVec2(at.x + k, at.y + k), IM_COL32(0, 0, 0, c >> 24), t.c_str());
        dl->AddText(f, px * k, at, c, t.c_str());
    }
    float paragraph(float x, float y, float room, const std::string& s, float px, ImU32 c = kWhite)
    {
        ImFont* f = interfaceFont();
        const ImVec2 sz = f->CalcTextSizeA(px * k, 1e9f, room * k, s.c_str());
        dl->AddText(f, px * k, ImVec2(x * k + k, y * k + k), IM_COL32(0, 0, 0, 255), s.c_str(), nullptr, room * k);
        dl->AddText(f, px * k, ImVec2(x * k, y * k), c, s.c_str(), nullptr, room * k);
        return sz.y / k;
    }
    bool skin(const std::string& style, const std::string& prop, float x, float y, float ww, float hh)
    {
        const ThemeSkin* s = theme().skin(style, prop);
        drawSkin(dl, k, s, x, y, ww, hh);
        return s != nullptr;
    }
    void panel(const std::string& style, float x, float y, float ww, float hh)
    {
        if (!skin(style, "GFC_CtrlTheme_Bitmap_Control_Panel_Skin_Inner_Default", x, y, ww, hh))
            dl->AddRectFilled(ImVec2(x * k, y * k), ImVec2((x + ww) * k, (y + hh) * k), IM_COL32(40, 28, 16, 170), 6 * k);
    }
    void line(float x0, float y0, float x1, float y1) { dl->AddLine(ImVec2(x0 * k, y0 * k), ImVec2(x1 * k, y1 * k), IM_COL32(214, 190, 150, 110), 1); }

    bool button(float x, float y, float ww, const std::string& label, bool on = true)
    {
        const float hh = 31; const bool o = on && over(x, y, ww, hh);
        const char* st = !on ? "Disable" : o && held ? "Press" : o ? "Rollover" : "Default";
        if (!skin("StandardButton", std::string(kBtn) + st, x, y, ww, hh))
            dl->AddRectFilled(ImVec2(x * k, y * k), ImVec2((x + ww) * k, (y + hh) * k), IM_COL32(120, 96, 60, o ? 255 : 210), 4 * k);
        text(x + ww / 2, y + hh / 2 - 1 + (o && held ? 1 : 0), label, 16,
             on ? theme().color("StandardButton", "GFC_Control_Button_Color_Text_Default", IM_COL32(64, 40, 38, 255)) : IM_COL32(120, 105, 90, 255), Middle, ww - 12, false);
        if (o && click) { g_sound = "AS2D_IF_SELECT"; click = false; return true; }
        return false;
    }
    /* A line of text that is a button. */
    bool words(float x, float y, const std::string& label, float px, bool on)
    {
        const float ww = std::max(200.0f, width(label, px) + 24), hh = px * 1.7f;
        const bool o = over(x - ww / 2, y - hh / 2, ww, hh);
        const char* s = "Button_MainMenuSelection";
        ImU32 c = theme().color(s, "GFC_Control_Button_Color_Text_Default", kWhite);
        if (!on) c = IM_COL32(150, 145, 140, 170);
        else if (o) c = held ? theme().color(s, "GFC_Control_Button_Color_Text_Press", kWhite) : theme().color("", "SF_CtrlTheme_Civ4_Control_Color_SelectText", IM_COL32(255, 229, 121, 255));
        text(x, y, label, px, c, Middle);
        if (o && on && click) { g_sound = "AS2D_IF_SCREENSELECT"; click = false; return true; }
        return false;
    }
    bool check(float x, float y, const std::string& label, bool& v, bool on = true, float room = 0)
    {
        if (!visible(y - 14, 28)) return false;
        const float ww = 30 + (room > 0 ? std::min(room - 30, width(label, 16)) : width(label, 16));
        const bool o = on && over(x, y - 13, ww, 26);
        const std::string st = std::string(v ? "Toggle" : "") + (!on ? "Disable" : o ? "Rollover" : v ? "" : "Default");
        if (!skin("StandardCheckBox", std::string(kBtn) + "Image_" + st, x, y - 12, 24, 24)) {
            dl->AddRect(ImVec2((x + 5) * k, (y - 7) * k), ImVec2((x + 19) * k, (y + 7) * k), kWhite, 2);
            if (v) dl->AddRectFilled(ImVec2((x + 8) * k, (y - 4) * k), ImVec2((x + 16) * k, (y + 4) * k), IM_COL32(230, 90, 20, 255));
        }
        text(x + 28, y, label, 16, on ? kWhite : kGrey, Left, room > 0 ? room - 30 : 0);
        if (o && click) { v = !v; g_sound = "AS2D_IF_CHECKBOX"; click = false; return true; }
        return false;
    }
    /* A pull-down. `dark`: as in the player table. Returns the new choice, or -1. */
    int combo(const std::string& id, float x, float y, float ww, const std::vector<std::string>& items, int sel, bool on = true, bool dark = false)
    {
        const float hh = 30;
        int got = -1;
        if (picked == id) { got = pickedAt; picked.clear(); if (got == sel) got = -1; }
        if (!visible(y - hh / 2, hh)) return got;
        const bool o = on && over(x, y - hh / 2, ww, hh);
        const std::string now = sel >= 0 && sel < (int)items.size() ? items[(size_t)sel] : "";
        if (dark) {
            if (on) dl->AddRect(ImVec2(x * k, (y - 13) * k), ImVec2((x + ww) * k, (y + 13) * k), o ? IM_COL32(214, 190, 150, 255) : IM_COL32(150, 125, 90, 200), 3 * k);
            if (on) for (int i = -1; i <= 1; i += 2)
                dl->AddLine(ImVec2((x + ww - 13) * k, (y + 3) * k), ImVec2((x + ww - 13 + 5 * i) * k, (y - 2) * k), IM_COL32(190, 165, 125, 255), 1.5f * k);
        } else {
            const std::string st = !on ? "Disable" : o ? "Rollover" : "Default";
            if (!skin("StandardComboBox", "GFC_CtrlTheme_Bitmap_Control_ComboBox_Skin_ViewItem_" + st, x, y - hh / 2, ww, hh))
                dl->AddRectFilled(ImVec2(x * k, (y - 13) * k), ImVec2((x + ww) * k, (y + 13) * k), IM_COL32(222, 190, 130, on ? 255 : 90), 3 * k);
            skin("ComboBox_Standard_PopupButton", std::string(kBtn) + st, x + ww - 25, y - hh / 2, 25, hh);
        }
        const ImU32 c = dark ? (on ? kWhite : kGrey) : on ? theme().color("StandardComboBox", "GFC_Control_ComboBox_Color_Text_Default", IM_COL32(64, 40, 38, 255)) : IM_COL32(110, 100, 85, 255);
        text(x + 8, y - 1, now, 16, c, Left, ww - 36, dark);
        if (o && click) {
            list = List(); list.id = id; list.x = x; list.y = y + hh / 2; list.w = ww; list.items = items; list.sel = sel; list.fresh = true;
            const float r = rowsShown(); if (sel > r - 2) list.scroll = std::min((float)items.size() - r, sel - r / 2);
            list.scroll = std::max(0.0f, floorf(list.scroll));
            g_sound = "AS2D_IF_SELECT"; click = false;
        }
        return got;
    }
    float rowsShown() const { return std::min((float)list.items.size(), std::max(6.0f, std::min(18.0f, floorf((h * 0.6f) / 24)))); }
    void drawList()
    {
        if (list.id.empty()) return;
        const float rows = rowsShown(), hh = rows * 24 + 12;
        float y = list.y; if (y + hh > h - 4) y = std::max(4.0f, list.y - 30 - hh);
        under = false; cx0 = cy0 = 0; cx1 = w; cy1 = h;
        dl->AddRectFilled(ImVec2(list.x * k, y * k), ImVec2((list.x + list.w) * k, (y + hh) * k), IM_COL32(52, 36, 20, 250));
        skin("ComboBox_Standard_PopupBoxTableBorder", "GFC_CtrlTheme_Bitmap_Control_Border_Skin_Full_Default", list.x, y, list.w, hh);
        const float most = std::max(0.0f, (float)list.items.size() - rows);
        if (wheel != 0) list.scroll -= 3 * wheel;
        if (most > 0) bar("list", list.x + list.w - 20, y + 4, hh - 8, list.scroll, most, rows / list.items.size());
        list.scroll = std::max(0.0f, std::min(most, floorf(list.scroll + 0.5f)));
        const float ww = list.w - (most > 0 ? 24 : 8);
        for (int i = 0; i < (int)rows; ++i) {
            const int n = i + (int)list.scroll; const float ry = y + 6 + 24 * i;
            const bool o = over(list.x + 4, ry, ww, 24);
            if (o || n == list.sel) dl->AddRectFilled(ImVec2((list.x + 4) * k, ry * k), ImVec2((list.x + 4 + ww - 4) * k, (ry + 24) * k), o ? IM_COL32(180, 140, 80, 150) : IM_COL32(150, 115, 70, 90));
            text(list.x + 10, ry + 12, list.items[(size_t)n], 16, kWhite, Left, ww - 14);
            if (o && click && !list.fresh) { picked = list.id; pickedAt = n; g_sound = "AS2D_IF_SELECT"; list.id.clear(); click = false; return; }
        }
        if (click && !list.fresh && !over(list.x, y, list.w, hh)) { list.id.clear(); click = false; }
        list.fresh = false;
    }
    /* A scroll bar; at: 0..most. */
    void bar(const std::string& id, float x, float y, float hh, float& at, float most, float share)
    {
        if (!skin("StandardScroll", "GFC_CtrlTheme_Bitmap_Control_Scroll_Skin_VShaft_Default", x, y, 16, hh))
            dl->AddRectFilled(ImVec2(x * k, y * k), ImVec2((x + 16) * k, (y + hh) * k), IM_COL32(0, 0, 0, 90), 6 * k);
        const float gh = std::max(28.0f, hh * std::min(1.0f, share)), room = hh - gh;
        float gy = y + (most > 0 ? room * std::max(0.0f, std::min(1.0f, at / most)) : 0);
        if (over(x, y, 16, hh) && click) { drag = id; dragOff = my >= gy && my < gy + gh ? my - gy : gh / 2; click = false; }
        if (drag == id && room > 0) { at = most * std::max(0.0f, std::min(1.0f, (my - dragOff - y) / room)); gy = y + room * at / most; }
        if (!skin("Scroll_VGripButton", std::string(kBtn) + (drag == id ? "Press" : "Default"), x, gy, 16, gh))
            dl->AddRectFilled(ImVec2((x + 3) * k, gy * k), ImVec2((x + 13) * k, (gy + gh) * k), IM_COL32(214, 180, 130, 255), 5 * k);
    }
    /* An area with more in it than fits. Between scrollBegin and scrollEnd, draw at y - scroll. */
    std::map<std::string, float> scrolls;
    float scrollBegin(const std::string& id, float x, float y, float ww, float hh, float content)
    {
        float& s = scrolls[id];
        const float most = std::max(0.0f, content - hh);
        if (over(x, y, ww, hh) && wheel != 0) s -= wheel * 70;
        s = std::max(0.0f, std::min(most, s));
        if (most > 0) { bar(id, x + ww - 18, y, hh, s, most, hh / content); }
        const float at = s;
        clip(x, y, ww - (most > 0 ? 22 : 0), hh);
        return at;
    }
    bool vslider(const std::string& id, float x, float y, float hh, int& v, int most, bool on)
    {
        /* x: the middle */
        const float gy = y + hh * (1 - (float)v / most);
        if (!skin("StandardSlider", std::string("GFC_CtrlTheme_Bitmap_Control_Slider_Skin_VTrack_Inner_") + (on ? "Default" : "Disable"), x - 6, y, 12, hh))
            dl->AddRectFilled(ImVec2((x - 2) * k, y * k), ImVec2((x + 2) * k, (y + hh) * k), IM_COL32(90, 60, 40, 255));
        if (on) skin("StandardSlider", "GFC_CtrlTheme_Bitmap_Control_Slider_Skin_VTrack_Fill_Default", x - 6, gy, 12, y + hh - gy);
        if (!skin("Slider_VGripButton_Normal", std::string(kBtn) + (on ? "Default" : "Disable"), x - 16, gy - 8, 32, 16))
            dl->AddRectFilled(ImVec2((x - 11) * k, (gy - 5) * k), ImVec2((x + 11) * k, (gy + 5) * k), IM_COL32(240, 215, 180, on ? 255 : 120), 3 * k);
        if (on && click && over(x - 18, y - 10, 36, hh + 20)) { drag = id; click = false; }
        if (drag != id) return false;
        const int n = (int)floorf(most * (1 - std::max(0.0f, std::min(1.0f, (my - y) / hh))) + 0.5f);
        if (n == v) return false;
        v = n; return true;
    }
    /* A window with a title bar. */
    void window(float x, float y, float ww, float hh, const std::string& title)
    {
        /* The body lies inside the frame and lets a little of the background through. */
        const ThemeSkin* body = theme().skin("Window_Standard", "GFC_CtrlTheme_Bitmap_Control_Window_Skin_Inner_Default");
        if (body) drawSkin(dl, k, body, x + 12, y + 36, ww - 24, hh - 51, 0.92f);
        else dl->AddRectFilled(ImVec2(x * k, y * k), ImVec2((x + ww) * k, (y + hh) * k), IM_COL32(44, 30, 17, 225));
        skin("Window_Standard_InFrameBorder_Normal", "GFC_CtrlTheme_Bitmap_Control_Border_Skin_Full_Default", x, y + 28, ww, hh - 28);
        if (!skin("", "SF_CtrlTheme_Civ4_Control_Window_Skin_Standard_TitleBar_Full_Default", x, y, ww, 30))
            dl->AddRectFilled(ImVec2(x * k, y * k), ImVec2((x + ww) * k, (y + 28) * k), IM_COL32(225, 196, 140, 255));
        text(x + 12, y + 14, title, 16, theme().color("", "SF_CtrlTheme_Civ4_Control_Color_AltText", IM_COL32(64, 40, 38, 255)), Left, ww - 30, false);
    }
    /* A list to choose from. True: a click on a row; `sel` is it. */
    bool rows(const std::string& id, float x, float y, float ww, float hh, const std::vector<std::string>& items, int& sel, const std::vector<std::string>* right = nullptr)
    {
        const float s = scrollBegin(id, x, y, ww, hh, items.size() * 28.0f), inner = cx1 - cx0;
        bool hit = false;
        for (size_t i = 0; i < items.size(); ++i) {
            const float ry = y + 28 * i - s;
            if (!visible(ry, 28)) continue;
            const bool o = over(x, ry, inner, 28);
            if ((int)i == sel) dl->AddRectFilled(ImVec2(x * k, ry * k), ImVec2((x + inner) * k, (ry + 27) * k), IM_COL32(190, 145, 80, 150), 3 * k);
            else if (o) dl->AddRectFilled(ImVec2(x * k, ry * k), ImVec2((x + inner) * k, (ry + 27) * k), IM_COL32(190, 145, 80, 70), 3 * k);
            const float extra = right ? 150 : 0;
            text(x + 10, ry + 14, items[i], 17, kWhite, Left, inner - 20 - extra);
            if (right) text(x + inner - 10, ry + 14, (*right)[i], 14, IM_COL32(214, 200, 180, 255), Right);
            if (o && click) { sel = (int)i; hit = true; g_sound = "AS2D_IF_SELECT"; }
        }
        unclip();
        return hit;
    }
};
Ui ui;

/* ---- the choices for a new game -------------------------------------------- */

struct Slot { int who = 1, team = 0, civ = -1, leader = -1, hcap = -1; };      /* who: 0 a person, 1 AI, 2 closed */
struct Game {
    int serial = -1;
    std::map<std::string, int> pick;             /* "worldsize" -> index in its section */
    std::string script;
    std::map<int, bool> opt, vic;
    std::map<std::string, std::map<int, int>> mapopt;       /* script -> option -> value */
    std::vector<Slot> slots;
    std::map<std::string, uint64_t> asked;       /* map scripts modhost was asked about, and when */
} game;

std::string bindOf(const std::string& key)
{
    for (const auto& n : g_doc.select_nodes("//*[@bind and @key]"))
        if (key == n.node().attribute("key").value()) return n.node().attribute("bind").value();
    return "";
}
void playersFor(int size)
{
    const SetupRow* r = setup().row("WORLDSIZE", size);
    const int n = std::max(2, r ? r->num(2, 7) : 7);
    for (size_t i = 0; i < game.slots.size(); ++i) {
        Slot& s = game.slots[i];
        if ((int)i < n) { if (s.who == 2) s.who = 1; } else if (s.who == 1) s.who = 2;
    }
}
void askScript()
{
    if (game.script.empty() || setup().scripts.count(game.script)) return;
    /* Asked, and no answer yet. An answer can be lost: the game rules program was
     * not ready, or it is a new one after a game (which also forgets every answer
     * given before). So ask again after a while: without the answer the script's
     * own options are missing from the screen (issue #41). */
    const auto was = game.asked.find(game.script);
    const uint64_t now = SDL_GetTicks();
    if (was != game.asked.end() && now - was->second < 4000) return;
    if (!g_action.empty()) return;
    game.asked[game.script] = now;
    g_action = "mapinfo " + game.script;
}
const MapScript* scriptInfo()
{
    const auto i = setup().scripts.find(game.script);
    return i == setup().scripts.end() ? nullptr : &i->second;
}
/* What the player chose last time, else what the original offers. */
void gameDefaults()
{
    const Setup& s = setup();
    static const std::map<std::string, std::string> usual = {
        {"WORLDSIZE", "STANDARD"}, {"CLIMATE", "TEMPERATE"}, {"SEALEVEL", "MEDIUM"}, {"ERA", "ANCIENT"}, {"GAMESPEED", "NORMAL"}, {"HANDICAP", "NOBLE"}};
    for (const auto& u : usual) {
        std::string key = u.first; for (char& c : key) c = (char)tolower(c);
        const std::string last = settingText("GAME_" + u.first, "");
        int at = -1;
        for (const SetupRow& r : s.rows(u.first)) if (!last.empty() && r.type == last) at = r.index;
        game.pick[key] = at >= 0 ? at : s.find(u.first, u.second);
    }
    const std::string last = settingText("GAME_MAPSCRIPT", modQuirk("game", "map_script", g_root.child("CustomGame").attribute("map").as_string("Continents")));
    game.script.clear();
    for (const SetupRow& r : s.rows("MAPSCRIPT")) if (r.type == last) game.script = r.type;
    if (game.script.empty() && !s.rows("MAPSCRIPT").empty()) game.script = s.rows("MAPSCRIPT")[0].type;
    game.opt.clear(); game.vic.clear();
    const std::string on = "," + settingText("GAME_OPTIONS", "") + ",", won = "," + settingText("GAME_VICTORIES", "") + ",";
    for (const SetupRow& r : s.rows("OPTION")) game.opt[r.index] = settingKnown("GAME_OPTIONS") ? on.find("," + r.type + ",") != std::string::npos : r.num(0) != 0;
    const std::string not1 = g_doc.select_node("//Checks[@bind='VICTORY']").node().attribute("not").as_string("QUICK");
    for (const SetupRow& r : s.rows("VICTORY")) game.vic[r.index] = settingKnown("GAME_VICTORIES") ? won.find("," + r.type + ",") != std::string::npos : r.type.find(not1) == std::string::npos;
    game.slots.assign((size_t)std::max(2, s.constant("MAX_CIV_PLAYERS", 18)), Slot());
    for (size_t i = 0; i < game.slots.size(); ++i) { game.slots[i].team = (int)i; game.slots[i].who = i ? 2 : 0; game.slots[i].hcap = game.pick["handicap"]; }
    playersFor(game.pick["worldsize"]);
    game.asked.clear(); game.mapopt.clear();
}
void rememberGame()
{
    for (const auto& p : game.pick) {
        std::string sec = p.first; for (char& c : sec) c = (char)toupper(c);
        if (const SetupRow* r = setup().row(sec, p.second)) settingPut("GAME_" + sec, r->type);
    }
    settingPut("GAME_MAPSCRIPT", game.script);
    auto names = [](const char* sec, const std::map<int, bool>& on) {
        std::string t;
        for (const SetupRow& r : setup().rows(sec)) { const auto i = on.find(r.index); if (i != on.end() && i->second) t += (t.empty() ? "" : ",") + r.type; }
        return t.empty() ? std::string("-") : t;
    };
    settingPut("GAME_OPTIONS", names("OPTION", game.opt)); settingPut("GAME_VICTORIES", names("VICTORY", game.vic));
}
std::string startAction(bool hotseat)
{
    std::string a = "startgame\tscript=" + game.script;
    auto put = [&](const std::string& k, int v) { a += "\t" + k + "=" + std::to_string(v); };
    const MapScript* m = scriptInfo();
    for (const auto& p : game.pick) if (p.second >= 0) put(p.first, p.second);
    /* Closed rows don't count; a team goes by its first member's number. */
    std::vector<const Slot*> in; std::map<int, int> teams;
    for (const Slot& s : game.slots) if (s.who != 2) in.push_back(&s);
    put("players", (int)in.size());
    int people = 0;
    for (size_t i = 0; i < in.size(); ++i) {
        const std::string n = std::to_string(i);
        if (!teams.count(in[i]->team)) teams[in[i]->team] = (int)i;
        if (teams[in[i]->team] != (int)i) put("team" + n, teams[in[i]->team]);
        if (in[i]->civ >= 0) put("civ" + n, in[i]->civ);
        if (in[i]->leader >= 0) put("leader" + n, in[i]->leader);
        if (in[i]->who == 0) { ++people; put("human" + n, 1); if (in[i]->hcap >= 0) put("hcap" + n, in[i]->hcap); }
    }
    if (hotseat && people > 1) put("hotseat", 1);
    for (const auto& o : game.opt) if (o.second || (setup().row("OPTION", o.first) && setup().row("OPTION", o.first)->num(0))) put("opt" + std::to_string(o.first), o.second);
    for (const auto& o : game.vic) put("vic" + std::to_string(o.first), o.second);
    if (m) for (const MapOption& o : m->options) if (!o.name.empty()) {
        const auto& chosen = game.mapopt[game.script]; const auto i = chosen.find(o.index);
        /* "Random" is the entry after the script's own: the draw is made here, at the start. */
        int v = i != chosen.end() ? i->second : o.chosen;
        if (o.random && !o.values.empty() && v >= (int)o.values.size()) v = (int)(std::random_device{}() % o.values.size());
        if (v != o.chosen) put("mapopt" + std::to_string(o.index), v);
    }
    return a;
}

/* Civilizations for a person or the AI, "Random" first; leaders of one. */
struct Named { std::vector<std::string> names; std::vector<int> index; int at(int v) const { for (size_t i = 0; i < index.size(); ++i) if (index[i] == v) return (int)i; return 0; } };
Named civs(bool person)
{
    /* By name, as the original lists them: a mod's "@Random (by Alignment)" counts on it. */
    std::vector<std::pair<std::string, int>> all;
    for (const SetupRow& r : setup().rows("CIV")) if (r.num(person ? 0 : 1)) all.push_back({r.extra.size() > 4 && !r.extra[4].empty() ? r.extra[4] : r.desc, r.index});
    std::stable_sort(all.begin(), all.end(), [](const std::pair<std::string, int>& a, const std::pair<std::string, int>& b) { return a.first < b.first; });
    Named n; n.names.push_back("Random"); n.index.push_back(-1);
    for (const auto& a : all) { n.names.push_back(a.first); n.index.push_back(a.second); }
    return n;
}
Named leaders(int civ)
{
    Named n; n.names.push_back("Random"); n.index.push_back(-1);
    bool any = false;
    for (const SetupRow& r : setup().rows("OPTION")) if (r.type == "GAMEOPTION_LEAD_ANY_CIV") any = game.opt[r.index];
    std::set<int> of;
    for (const SetupRow& r : setup().rows("CIV")) if ((any && (r.num(0) || r.num(1))) || r.index == civ) {
        const std::string l = r.extra.size() > 2 ? r.extra[2] : "";
        for (size_t p = 0; p < l.size();) { of.insert(atoi(l.c_str() + p)); p = l.find(',', p); if (p == std::string::npos) break; ++p; }
    }
    for (int i : of) if (const SetupRow* r = setup().row("LEADER", i)) { n.names.push_back(r->desc); n.index.push_back(i); }
    return n;
}

std::set<int> leadersOf(const SetupRow& civ)
{
    std::set<int> of;
    const std::string l = civ.extra.size() > 2 ? civ.extra[2] : "";
    for (size_t p = 0; p < l.size();) { of.insert(atoi(l.c_str() + p)); p = l.find(',', p); if (p == std::string::npos) break; ++p; }
    return of;
}
/* Every leader of the civilizations a person or the AI may have, as the original shows them:
 * in the order of the mod's XML (which puts its "Random Good / Neutral / Evil Leader" first)
 * and with the traits behind the name. */
Named allLeaders(bool person)
{
    std::set<int> of;
    for (const SetupRow& r : setup().rows("CIV")) if (r.num(person ? 0 : 1)) of.merge(leadersOf(r));
    Named n; n.names.push_back("Random"); n.index.push_back(-1);
    for (int i : of) if (const SetupRow* r = setup().row("LEADER", i)) {
        n.names.push_back(r->desc + (r->extra.empty() ? "" : " [" + r->extra[0] + "]")); n.index.push_back(i);
    }
    return n;
}
bool anyLeader()
{
    for (const SetupRow& r : setup().rows("OPTION")) if (r.type == "GAMEOPTION_LEAD_ANY_CIV") return game.opt[r.index];
    return false;
}
bool leads(int leader, int civ) { const SetupRow* r = setup().row("CIV", civ); return r && leadersOf(*r).count(leader); }
/* A leader brings their civilization along, a civilization keeps only a leader of its own. */
void chooseLeader(Slot& p, int leader)
{
    p.leader = leader;
    if (leader < 0 || (p.civ >= 0 && anyLeader()) || leads(leader, p.civ)) return;
    for (const SetupRow& r : setup().rows("CIV")) if (r.num(p.who == 0 ? 0 : 1) && leadersOf(r).count(leader)) { p.civ = r.index; return; }
}
void chooseCiv(Slot& p, int civ)
{
    p.civ = civ;
    if (civ < 0 || (!anyLeader() && !leads(p.leader, civ))) p.leader = -1;
}

/* A pull-down for a section; `off`: this map script has no use for it. */
void sectionCombo(const std::string& bind, const std::string& key, float x, float y, float w)
{
    std::vector<std::string> names; std::vector<int> index; int sel = -1;
    const MapScript* m = scriptInfo();
    const bool on = !(m && ((key == "climate" && !m->climate) || (key == "sealevel" && !m->sealevel)));
    for (const SetupRow& r : setup().rows(bind)) {
        if (key == "script" ? r.type == game.script : r.index == game.pick[key]) sel = (int)names.size();
        names.push_back(r.desc); index.push_back(r.index);
    }
    const int got = ui.combo("set/" + key, x, y, w, names, sel, on);
    if (got < 0 || got >= (int)index.size()) return;
    if (key == "script") game.script = setup().rows(bind)[(size_t)got].type;
    else { game.pick[key] = index[(size_t)got]; if (key == "worldsize") playersFor(index[(size_t)got]); }
}

void leave() { g_page = g_from; g_sound = "AS2D_IF_SCREENBACK"; }

/* ---- Custom Game, Hot Seat --------------------------------------------------- */

void drawCustom(bool hotseat)
{
    const pugi::xml_node x = g_root.child("CustomGame");
    const float W = ui.w, H = ui.h;
    ui.dl->AddRectFilled(ImVec2(0, 0), ImVec2(W * ui.k, H * ui.k), IM_COL32(60, 42, 24, 235));
    ui.panel("Panel_Main", 0, 0, W, H);
    ui.text(W / 2, 20, x.attribute(hotseat ? "hotseat" : "title").value(), 22, kWhite, Middle);

    /* The players. */
    const float top = 42, split = floorf(H * 0.42f);
    const float s = ui.scrollBegin("players", 10, top, W - 20, split - top, game.slots.size() * 42.0f);
    const float iw = ui.cx1 - ui.cx0 - 4;
    /* The original's columns: who, team, leader (wide: it carries the traits), civilization, difficulty. */
    const float cw[5] = {iw * 0.225f, iw * 0.135f, iw * 0.34f, iw * 0.135f, iw * 0.14f};
    std::vector<std::string> teams; for (size_t i = 0; i < game.slots.size(); ++i) teams.push_back("Team " + std::to_string(i + 1));
    std::vector<std::string> hcaps; std::vector<int> hidx; for (const SetupRow& r : setup().rows("HANDICAP")) { hcaps.push_back(r.desc); hidx.push_back(r.index); }
    /* "Unrestricted Leaders" may have been taken back. */
    if (!anyLeader()) for (Slot& p : game.slots) if (p.leader >= 0 && p.civ >= 0 && !leads(p.leader, p.civ)) p.leader = -1;
    const Named forPerson = civs(true), forAi = civs(false), leadPerson = allLeaders(true), leadAi = allLeaders(false);
    static const std::vector<std::string> kinds = {"Human", "AI", "Closed"}, kinds1 = {"AI", "Closed"};
    for (size_t i = 0; i < game.slots.size(); ++i) {
        const float ry = top + 42 * i - s;
        if (!ui.visible(ry, 42)) continue;
        Slot& p = game.slots[i];
        const std::string id = "slot" + std::to_string(i) + "/";
        ui.panel("Panel_StagingRoom", 12, ry, iw, 40);
        float cx = 20; const float cy = ry + 20;
        const bool in = p.who != 2;
        if (i == 0) ui.text(cx + 8, cy, "Human", 16);
        else if (hotseat) { const int g = ui.combo(id + "who", cx, cy, cw[0] - 10, kinds, p.who, true, true); if (g >= 0) p.who = g; }
        else { const int g = ui.combo(id + "who", cx, cy, cw[0] - 10, kinds1, p.who - 1, true, true); if (g >= 0) p.who = g + 1; }
        cx += cw[0];
        { const int g = ui.combo(id + "team", cx, cy, cw[1] - 8, teams, p.team, in, true); if (g >= 0) p.team = g; }
        cx += cw[1];
        /* With a leader chosen: that leader's civilizations; "Random" brings all back. */
        Named own;
        if (p.leader >= 0 && !anyLeader()) {
            const Named& all = p.who == 0 ? forPerson : forAi;
            for (size_t n = 0; n < all.index.size(); ++n)
                if (all.index[n] < 0 || leads(p.leader, all.index[n])) { own.names.push_back(all.names[n]); own.index.push_back(all.index[n]); }
        }
        const Named& c = !own.index.empty() ? own : p.who == 0 ? forPerson : forAi;
        const Named& l = p.who == 0 ? leadPerson : leadAi;
        { const int g = ui.combo(id + "leader", cx, cy, cw[2] - 8, l.names, l.at(p.leader), in && l.names.size() > 1, true); if (g >= 0) chooseLeader(p, l.index[(size_t)g]); }
        cx += cw[2];
        { const int g = ui.combo(id + "civ", cx, cy, cw[3] - 8, c.names, c.at(p.civ), in, true); if (g >= 0) chooseCiv(p, c.index[(size_t)g]); }
        cx += cw[3];
        int hs = 0; for (size_t n = 0; n < hidx.size(); ++n) if (hidx[n] == p.hcap) hs = (int)n;
        if (p.who == 0) { const int g = ui.combo(id + "hcap", cx, cy, iw - (cx - 12) - 10, hcaps, hs, true, true);
                          if (g >= 0) { p.hcap = hidx[(size_t)g]; if (i == 0) game.pick["handicap"] = p.hcap; } }
        else { const int noble = setup().find("HANDICAP", "NOBLE"); const SetupRow* r = setup().row("HANDICAP", noble); ui.text(cx + 8, cy, r ? r->desc : "", 16, kGrey); }
    }
    ui.unclip();

    /* Three columns below. */
    const float y0 = split + 10, foot = 46, hh = H - foot - y0;
    ui.panel("Panel_TanT", 6, y0, W - 12, hh);
    std::vector<pugi::xml_node> cols; for (pugi::xml_node c : x.children("Column")) cols.push_back(c);
    static const float share[3] = {0.365f, 0.36f, 0.275f};
    float cx = 14;
    for (size_t n = 0; n < cols.size() && n < 3; ++n) {
        const float w = (W - 28) * share[n], yb = y0 + 30, bh = hh - 36;
        ui.text(cx + 4, y0 + 16, cols[n].attribute("title").value(), 16);
        ui.panel("Panel_Black25", cx, yb, w - 8, bh);
        struct Row { int kind; std::string label, bind, key; int index = 0; };
        std::vector<Row> rows;
        const MapScript* m = scriptInfo();
        for (pugi::xml_node e : cols[n].children()) {
            const std::string t = e.name(), bind = e.attribute("bind").value(), key = e.attribute("key").value();
            if (t == "Choice") rows.push_back({0, std::string(e.attribute("label").value()) + ":", bind, key});
            if (t == "MapOptions" && m) for (const MapOption& o : m->options) if (!o.name.empty() && !o.values.empty()) rows.push_back({1, o.name, "", "", o.index});
            if (t == "Checks") for (const SetupRow& r : setup().rows(bind)) if (bind != "OPTION" || r.num(1, 1)) {
                rows.push_back({2, r.desc, bind, key, r.index});
                /* An amount that belongs to an option shows while that is on. */
                for (pugi::xml_node a : cols[n].children("Amount"))
                    if (r.type == a.attribute("option").value() && game.opt[r.index])
                        rows.push_back({3, std::string(a.attribute("label").value()) + ":", a.attribute("values").value(), a.attribute("key").value()});
            }
        }
        const float sc = ui.scrollBegin("col" + std::to_string(n), cx + 4, yb + 5, w - 16, bh - 10, rows.size() * 35.0f + 8);
        const float inner = ui.cx1 - ui.cx0, lab = std::min(190.0f, inner * 0.4f);
        for (size_t i = 0; i < rows.size(); ++i) {
            const Row& r = rows[i]; const float ry = yb + 5 + 20 + 35 * i - sc;
            if (r.kind != 2) ui.text(cx + 4 + lab - 8, ry, r.label, 16, kWhite, Right, lab - 12);
            if (r.kind == 0) sectionCombo(r.bind, r.key, cx + 4 + lab, ry, inner - lab - 6);
            if (r.kind == 1) for (const MapOption& o : m->options) if (o.index == r.index) {
                auto& chosen = game.mapopt[game.script]; const auto i1 = chosen.find(o.index);
                std::vector<std::string> names = o.values;
                if (o.random) names.push_back("Random");
                const int g = ui.combo("map/" + game.script + std::to_string(o.index), cx + 4 + lab, ry, inner - lab - 6, names, i1 == chosen.end() ? o.chosen : i1->second);
                if (g >= 0) chosen[o.index] = g;
            }
            if (r.kind == 3) {                           /* values="number=text|..." */
                std::vector<std::string> names; std::vector<int> numbers; int sel = 0;
                const auto now = game.pick.find(r.key);
                for (size_t at = 0; at < r.bind.size(); ) {
                    const size_t end = std::min(r.bind.find('|', at), r.bind.size()), eq = r.bind.find('=', at);
                    if (eq >= end) break;
                    numbers.push_back(atoi(r.bind.c_str() + at)); names.push_back(r.bind.substr(eq + 1, end - eq - 1));
                    if (now != game.pick.end() && now->second == numbers.back()) sel = (int)names.size() - 1;
                    at = end + 1;
                }
                const int g = ui.combo("amount/" + r.key, cx + 4 + lab, ry, inner - lab - 6, names, sel);
                if (g >= 0) game.pick[r.key] = numbers[(size_t)g];
            }
            if (r.kind == 2) { bool& v = (r.bind == "VICTORY" ? game.vic : game.opt)[r.index]; ui.check(cx + 12, ry, r.label, v, true, inner - 16); }
        }
        ui.unclip();
        if (n == 0 && m && !m->error.empty()) ui.text(cx + 12, yb + bh - 14, "This map can't be used: " + m->error, 13, IM_COL32(255, 150, 120, 255), Left, w - 30);
        cx += w;
    }
    int people = 0, all = 0; for (const Slot& p : game.slots) { people += p.who == 0; all += p.who != 2; }
    const bool ok = all >= 2 && (!hotseat || people > 1);
    if (!ok) ui.text(W / 2, H - 22, hotseat ? "Hot Seat needs at least two humans." : "A game needs at least two players.", 16, IM_COL32(255, 210, 150, 255), Middle);
    if (ui.button(14, H - 39, 130, "Back")) leave();
    if (ui.button(W - 164, H - 39, 150, "Start", ok && !game.script.empty())) { rememberGame(); g_action = startAction(hotseat); }
}

/* ---- Play Now ----------------------------------------------------------------- */

int g_step = 0;
bool stepUsed(const pugi::xml_node& n)
{
    const std::string key = n.attribute("key").value(); const MapScript* m = scriptInfo();
    return !(m && ((key == "climate" && !m->climate) || (key == "sealevel" && !m->sealevel)));
}
void drawPlayNow()
{
    const pugi::xml_node x = g_root.child("PlayNow");
    std::vector<pugi::xml_node> steps; for (pugi::xml_node s : x.children("Step")) if (stepUsed(s)) steps.push_back(s);
    if (steps.empty()) { leave(); return; }
    g_step = std::max(0, std::min((int)steps.size() - 1, g_step));
    const pugi::xml_node st = steps[(size_t)g_step];
    const float ww = std::min(860.0f, ui.w - 20), hh = std::min(600.0f, ui.h - 20), wx = (ui.w - ww) / 2, wy = (ui.h - hh) / 2;
    ui.window(wx, wy, ww, hh, std::string(x.attribute("title").value()) + "  (" + std::to_string(g_step + 1) + " / " + std::to_string(steps.size()) + ")");
    ui.text(wx + ww / 2, wy + 58, st.attribute("title").value(), 22, theme().color("", "SF_CtrlTheme_Civ4_Control_Color_HeaderText", kWhite), Middle);
    const float ly = wy + 84, lh = hh - 84 - 64, lw = (ww - 60) * 0.5f, rx = wx + 30 + lw;
    ui.panel("Panel_Black25", wx + 20, ly, lw, lh); ui.panel("Panel_Black25", rx, ly, lw + 10, lh);
    Slot& me = game.slots[0];
    if (std::string(st.attribute("kind").value()) == "civ") {
        const Named c = civs(true); int sel = c.at(me.civ);
        if (ui.rows("pn/civ", wx + 26, ly + 6, lw - 12, lh - 12, c.names, sel)) { me.civ = c.index[(size_t)sel]; me.leader = -1; ui.scrolls["pn/leader"] = 0; }
        const Named l = leaders(me.civ); int ls = l.at(me.leader);
        ui.text(rx + 12, ly + 18, "Leader", 16, theme().color("", "SF_CtrlTheme_Civ4_Control_Color_HeaderText", kWhite));
        if (ui.rows("pn/leader", rx + 6, ly + 34, lw - 2, lh - 40, l.names, ls)) me.leader = l.index[(size_t)ls];
    } else {
        const std::string bind = st.attribute("bind").value(), key = st.attribute("key").value();
        std::vector<std::string> names; int sel = -1;
        for (const SetupRow& r : setup().rows(bind)) { if (key == "script" ? r.type == game.script : r.index == game.pick[key]) sel = (int)names.size(); names.push_back(r.desc); }
        if (ui.rows("pn/" + key, wx + 26, ly + 6, lw - 12, lh - 12, names, sel)) {
            const SetupRow& r = setup().rows(bind)[(size_t)sel];
            if (key == "script") game.script = r.type; else game.pick[key] = r.index;
            if (key == "worldsize") playersFor(r.index);
            if (key == "handicap") me.hcap = r.index;
        }
        std::string about;
        if (const SetupRow* r = key == "script" ? nullptr : setup().row(bind, game.pick[key])) {
            about = r->desc;
            if (key == "worldsize") about += "\n\n" + std::to_string(r->num(0) * setup().constant("PLOTS_PER_CELL_X", 4)) + " x " + std::to_string(r->num(1) * setup().constant("PLOTS_PER_CELL_Y", 4))
                                          + " plots\n" + std::to_string(r->num(2)) + " civilizations";
        }
        if (key == "script") { const MapScript* m = scriptInfo(); about = game.script + "\n\n" + (m ? m->error.empty() ? m->desc : "This map can't be used:\n" + m->error : std::string("...")); }
        ui.clip(rx, ly, lw + 10, lh); ui.paragraph(rx + 14, ly + 12, lw - 18, about, 17); ui.unclip();
    }
    const float by = wy + hh - 48;
    if (ui.button(wx + 24, by, 130, "Back")) { if (g_step) --g_step; else leave(); }
    const bool last = g_step + 1 == (int)steps.size();
    if (ui.button(wx + ww - 154, by, 130, last ? "Start" : "Next", scriptInfo() == nullptr || scriptInfo()->error.empty())) {
        if (!last) ++g_step;
        else {
            for (size_t i = 0; i < game.slots.size(); ++i) game.slots[i].team = (int)i;
            game.slots[0].who = 0;
            for (size_t i = 1; i < game.slots.size(); ++i) if (game.slots[i].who == 0) game.slots[i].who = 1;
            playersFor(game.pick["worldsize"]);
            rememberGame(); g_action = startAction(false);
        }
    }
}

/* ---- Play Scenario --------------------------------------------------------------- */

struct ScenarioPlayer { int slot; std::string name; };
std::vector<ScenarioPlayer> playersOf(const SetupRow& r)       /* "0;The Khazad (Kandros)|2;..." */
{
    std::vector<ScenarioPlayer> out; const std::string t = r.extra.size() > 1 ? r.extra[1] : "";
    for (size_t p = 0; p < t.size();) {
        const size_t e = std::min(t.find('|', p), t.size()), m = t.find(';', p);
        if (m < e) out.push_back({atoi(t.c_str() + p), t.substr(m + 1, e - m - 1)});
        p = e + 1;
    }
    return out;
}
int g_scenario = 0, g_scenarioCiv = 0;
void drawScenario()
{
    const SetupRows& all = setup().rows("SCENARIO");
    const float ww = std::min(900.0f, ui.w - 20), hh = std::min(620.0f, ui.h - 20), wx = (ui.w - ww) / 2, wy = (ui.h - hh) / 2;
    ui.window(wx, wy, ww, hh, "Play Scenario");
    const float ly = wy + 44, lh = hh - 44 - 64, lw = (ww - 60) * 0.42f, rx = wx + 30 + lw, rw = ww - 50 - lw;
    ui.panel("Panel_Black25", wx + 20, ly, lw, lh); ui.panel("Panel_Black25", rx, ly, rw, lh);
    std::vector<std::string> names; for (const SetupRow& r : all) names.push_back(r.desc);
    if (names.empty()) ui.text(wx + 34, ly + 20, "This mod has no scenarios.", 16);
    if (ui.rows("sc/list", wx + 26, ly + 6, lw - 12, lh - 12, names, g_scenario)) { g_scenarioCiv = 0; ui.scrolls["sc/text"] = 0; }
    g_scenario = std::max(0, std::min((int)all.size() - 1, g_scenario));
    std::vector<ScenarioPlayer> who;
    if (!all.empty()) {
        const SetupRow& r = all[(size_t)g_scenario]; who = playersOf(r);
        const float th = lh * 0.5f - 10; std::string about = r.extra.empty() ? "" : r.extra[0];
        for (size_t n; (n = about.find("[NEWLINE]")) != std::string::npos; ) about.replace(n, 9, "\n");
        const float tall = interfaceFont()->CalcTextSizeA(16, 1e9f, rw - 46, about.c_str()).y + 10;
        const float s = ui.scrollBegin("sc/text", rx + 8, ly + 8, rw - 14, th, tall);
        ui.paragraph(rx + 12, ly + 8 - s, rw - 46, about, 16); ui.unclip();
        const ImU32 head = theme().color("", "SF_CtrlTheme_Civ4_Control_Color_HeaderText", kWhite);
        ui.text(rx + 12, ly + th + 26, "Play as", 16, head);
        std::vector<std::string> pn; for (const ScenarioPlayer& p : who) pn.push_back(p.name);
        ui.rows("sc/civ", rx + 8, ly + th + 42, rw - 14, lh - th - 42 - 46, pn, g_scenarioCiv);
        ui.text(rx + 12, ly + lh - 22, "Difficulty", 16, head);
        std::vector<std::string> h; int sel = -1;
        for (const SetupRow& q : setup().rows("HANDICAP")) { if (q.index == game.pick["handicap"]) sel = (int)h.size(); h.push_back(q.desc); }
        const int g = ui.combo("sc/hcap", rx + 100, ly + lh - 22, rw - 112, h, sel);
        if (g >= 0) game.pick["handicap"] = setup().rows("HANDICAP")[(size_t)g].index;
    }
    if (ui.button(wx + 24, wy + hh - 48, 130, "Back")) leave();
    if (ui.button(wx + ww - 154, wy + hh - 48, 130, "Start", !who.empty())) {
        g_scenarioCiv = std::max(0, std::min((int)who.size() - 1, g_scenarioCiv));
        g_action = "startgame\tscenario=" + all[(size_t)g_scenario].type + "\thumanslot=" + std::to_string(who[(size_t)g_scenarioCiv].slot) + "\thandicap=" + std::to_string(game.pick["handicap"]);
    }
}

/* ---- Load Game -------------------------------------------------------------------- */

struct SaveFile { std::string path, name; std::filesystem::file_time_type when; };
std::vector<SaveFile> g_saves; int g_save = -1;
void listSaves()
{
    namespace fs = std::filesystem;
    g_saves.clear(); g_save = -1;
    fs::path top;
    if (!menuSaveFolder().empty()) top = menuSaveFolder();
    else if (const char* t = getenv("CV4_SAVE_DIR")) top = nativePath(t);      /* Linux: the host's variable holds a Windows path */
    else if (const char* d = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS)) top = fs::u8path(d) / "My Games" / "Beyond the Sword" / "Saves" / "single";
    const std::string m = assetFolders().mod, kMod = "Mods\\" + m.substr(m.find_last_of("/\\") + 1) + "\\";
    for (const char* sub : { "", "auto", "quick" }) {
        std::error_code ec;
        for (const auto& f : fs::directory_iterator(top / sub, ec)) {
            if (f.path().extension() != ".CivBeyondSwordSave") continue;
            char head[256] = {};                                  /* u32 302, then the mod's name behind its length */
            FILE* fp = fopen(f.path().string().c_str(), "rb");
            if (!fp) continue;
            const size_t n = fread(head, 1, sizeof head, fp); fclose(fp);
            if (n < 8 + kMod.size() || kMod.compare(0, kMod.size(), head + 8, std::min(kMod.size(), sizeof head - 8)) != 0) continue;
            try { g_saves.push_back({ f.path().string(), (const char*)f.path().stem().u8string().c_str(), f.last_write_time(ec) }); } catch (const std::exception&) {}
        }
    }
    std::sort(g_saves.begin(), g_saves.end(), [](const SaveFile& a, const SaveFile& b) { return a.when > b.when; });
}
void drawLoad()
{
    const float ww = std::min(760.0f, ui.w - 20), hh = std::min(620.0f, ui.h - 20), wx = (ui.w - ww) / 2, wy = (ui.h - hh) / 2;
    ui.window(wx, wy, ww, hh, "Load Game");
    ui.panel("Panel_Black25", wx + 20, wy + 44, ww - 40, hh - 108);
    std::vector<std::string> names, dates;
    for (const SaveFile& s : g_saves) {
        names.push_back(s.name);
        const auto sys = std::chrono::time_point_cast<std::chrono::system_clock::duration>(s.when - std::filesystem::file_time_type::clock::now() + std::chrono::system_clock::now());
        const time_t t = std::chrono::system_clock::to_time_t(sys); char b[40] = "";
        if (const tm* l = localtime(&t)) strftime(b, sizeof b, "%Y-%m-%d  %H:%M", l);
        dates.push_back(b);
    }
    if (names.empty()) ui.text(wx + 34, wy + 66, "There are no saved games of this mod yet.", 16);
    const bool twice = ui.twice, hit = ui.rows("load", wx + 26, wy + 50, ww - 52, hh - 120, names, g_save, &dates);
    if (ui.button(wx + 24, wy + hh - 48, 130, "Back")) { leave(); return; }
    if (ui.button(wx + ww - 154, wy + hh - 48, 130, "Load", g_save >= 0) || (hit && twice)) g_action = "loadgame " + g_saves[(size_t)g_save].path;
}

/* ---- Settings ----------------------------------------------------------------------- */

typedef std::vector<std::pair<std::string, std::string>> Values;     /* value, name */
Values valuesOf(const std::string& spec)
{
    Values v;
    if (spec == "@modes") {
        int n = 0; std::set<std::pair<int, int>> seen;
        if (SDL_DisplayMode** m = SDL_GetFullscreenDisplayModes(SDL_GetPrimaryDisplay(), &n)) {
            for (int i = 0; i < n; ++i) if (m[i]->w >= 1024 && m[i]->h >= 700 && seen.insert({m[i]->w, m[i]->h}).second)
                v.push_back({std::to_string(m[i]->w) + "x" + std::to_string(m[i]->h), std::to_string(m[i]->w) + " x " + std::to_string(m[i]->h)});
            SDL_free(m);
        }
    } else if (spec == "@menus") { for (const MenuBack& b : menuBacks()) v.push_back({b.type, b.name}); }
    else if (spec.compare(0, 3, "@0-") == 0) { for (int i = 0; i <= atoi(spec.c_str() + 3); ++i) { char b[8]; snprintf(b, sizeof b, "%02d", i); v.push_back({std::to_string(i), b}); } }
    else for (size_t p = 0; p < spec.size();) {
        const size_t e = std::min(spec.find('|', p), spec.size()), q = spec.find('=', p);
        if (q < e) v.push_back({spec.substr(q + 1, e - q - 1), spec.substr(p, q - p)});
        p = e + 1;
    }
    return v;
}
int g_tab = 0;
void changed() { if (g_action.empty()) g_action = "settings"; }
void drawSettings()
{
    const pugi::xml_node x = g_root.child("Settings");
    const float ww = 800, hh = 610, wx = floorf((ui.w - ww) / 2), wy = floorf((ui.h - hh) / 2);
    ui.window(wx, wy, ww, hh, x.attribute("title").value());
    std::vector<pugi::xml_node> tabs; for (pugi::xml_node t : x.children("Tab")) tabs.push_back(t);
    float tx = wx + 14;
    for (size_t i = 0; i < tabs.size(); ++i) {
        const std::string label = tabs[i].attribute("label").value(); const float tw = Ui::width(label, 16) + 22;
        const bool o = ui.over(tx, wy + 42, tw, 30), on = (int)i == g_tab;
        const std::string st = on ? "Select" : o ? "Rollover" : "Default";
        if (!ui.skin("GFC_Control_StandardTab_Style/GFC_CtrlTheme_Bitmap_Control_Tab_SkinStyle_Top_Begin_BaseLevel_Single", "GFC_CtrlTheme_Bitmap_Control_Tab_Skin_Full_" + st, tx, wy + 42, tw, 30))
            ui.dl->AddRectFilled(ImVec2(tx * ui.k, (wy + 42) * ui.k), ImVec2((tx + tw) * ui.k, (wy + 72) * ui.k), on ? IM_COL32(250, 225, 170, 255) : IM_COL32(185, 170, 145, 255), 4 * ui.k);
        ui.text(tx + tw / 2, wy + 57, label, 16, IM_COL32(64, 40, 38, 255), Middle, 0, false);
        if (o && ui.click) { g_tab = (int)i; g_sound = "AS2D_IF_SELECT"; ui.click = false; }
        tx += tw + 2;
    }
    ui.line(wx + 14, wy + 72, wx + ww - 14, wy + 72);
    const float px = wx + 28, py = wy + 86, pw = ww - 56, ph = hh - 86 - 84;
    ui.panel("Panel_Black25", px, py, pw, ph);
    const pugi::xml_node tab = tabs[(size_t)g_tab];
    const std::string name = tab.attribute("label").value();
    float ly = py + 26, ry = py + 24, sx = 0; const float half = px + pw * 0.56f;
    const bool other = tab.child("Heading"), sliders = tab.child("Slider");
    std::string help;
    auto isOff = [](const pugi::xml_node& e) { return e.attribute("off").as_bool(); };
    for (pugi::xml_node e : tab.children()) {
        const std::string t = e.name(), key = e.attribute("key").value(), label = e.attribute("label").value();
        if (t == "Checks") {
            const SetupRows& r = setup().rows(e.attribute("bind").value());
            const size_t col = (r.size() + 1) / 2; const float step = std::min(31.0f, (ph - 24) / std::max<size_t>(1, col));
            for (size_t i = 0; i < r.size(); ++i) {
                bool v = setting(r[i].type, r[i].num(0)) != 0;
                const float bx = px + 8 + (i >= col ? pw / 2 : 0), by = py + 20 + step * (i % col);
                if (ui.check(bx, by, r[i].desc, v, !r[i].num(2), pw / 2 - 12)) { settingPut(r[i].type, v ? 1 : 0); changed(); }
                if (ui.over(bx, by - 13, pw / 2 - 12, 26) && r[i].extra.size() > 1) help = r[i].extra[1];
            }
        } else if (t == "Check") {
            bool v = key.empty() ? e.attribute("default").as_bool() : setting(key, e.attribute("default").as_int()) != 0;
            const float bx = other ? px + 24 : half + 14; float& y = other ? ly : ry;
            if (ui.check(bx, y, label, v, !isOff(e))) { settingPut(key, v ? 1 : 0); changed(); }
            y += 31;
        } else if (t == "Choice") {
            const Values v = valuesOf(e.attribute("values").value()); std::vector<std::string> names; int sel = -1;
            std::string now = key.empty() ? e.attribute("default").value() : settingText(key, e.attribute("default").value());
            if (now.empty() && std::string(e.attribute("values").value()) == "@menus" && menuBack()) now = menuBack()->type;
            for (size_t i = 0; i < v.size(); ++i) { names.push_back(v[i].second); if (v[i].first == now) sel = (int)i; }
            if (sel < 0 && key == "VIDEO_SIZE") {
                int W = 0, H = 0; for (SDL_Window** l = SDL_GetWindows(nullptr); l; ) { if (l[0]) SDL_GetWindowSize(l[0], &W, &H); SDL_free(l); break; }
                names.push_back(std::to_string(W) + " x " + std::to_string(H)); sel = (int)names.size() - 1;
            }
            ui.text(px + 10, ly, label, 16, isOff(e) ? kGrey : kWhite);
            const int g = ui.combo("opt/" + label, px + 215, ly, 180, names, sel, !isOff(e));
            if (g >= 0 && g < (int)v.size()) { settingPut(key, v[(size_t)g].first); changed(); }
            ly += 37;
        } else if (t == "Heading") { ly += ly > py + 30 ? 14 : 0; ui.text(px + 10, ly, label, 17, theme().color("", "SF_CtrlTheme_Civ4_Control_Color_HeaderText", kWhite)); ui.line(px + 10, ly + 14, px + pw - 10, ly + 14); ly += 34; }
        else if (t == "Slider") {
            const float mid = px + 62 + sx; sx += (pw - 20) / 6;
            int v = setting(key, e.attribute("default").as_int(19)); bool off = setting(key + "_OFF", 0) != 0;
            ui.text(mid, py + 26, label, 16, kWhite, Middle);
            if (ui.vslider(key, mid, py + 52, 170, v, 19, !off)) { settingPut(key, v); changed(); }
            if (ui.check(mid - 52, py + 256, "No Sound", off)) { settingPut(key + "_OFF", off ? 1 : 0); changed(); }
        }
    }
    if (!other && !sliders && tab.child("Choice")) ui.line(half, py + 10, half, py + ph - 10);
    if (g_page == "settings" && name == "Graphics") ui.text(px + 10, py + ph - 18, "Anti-aliasing and full screen are used at once.", 13, IM_COL32(214, 200, 180, 255));
    if (!help.empty()) ui.text(wx + ww / 2, wy + hh - 66, help, 14, IM_COL32(230, 215, 190, 255), Middle, ww - 60);
    ui.line(wx + 20, wy + hh - 56, wx + ww - 20, wy + hh - 56);
    if (ui.button(wx + ww / 2 - 98, wy + hh - 46, 126, "Restore Defaults")) {
        for (pugi::xml_node e : tab.children()) {
            if (std::string(e.name()) == "Checks") for (const SetupRow& r : setup().rows(e.attribute("bind").value())) settingRemove(r.type);
            else if (e.attribute("key")) { settingRemove(e.attribute("key").value()); settingRemove(std::string(e.attribute("key").value()) + "_OFF"); }
        }
        changed();
    }
    if (ui.button(wx + ww / 2 + 38, wy + hh - 46, 62, "Exit")) leave();
}

/* ---- Mods ----------------------------------------------------------------------------- */

struct Mod { std::string folder, name, about; bool ownDll = false; };
std::vector<Mod> g_mods; int g_mod = -1;
std::string lower(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
std::string folderName(const std::string& p) { return p.substr(p.find_last_of("/\\") + 1); }
void listMods()
{
    namespace fs = std::filesystem;
    g_mods.clear(); g_mod = -1;
    std::error_code ec;
    for (const auto& d : fs::directory_iterator(fs::path(assetFolders().bts) / "Mods", ec)) {
        if (!d.is_directory(ec)) continue;
        Mod m; m.folder = d.path().string(); m.name = d.path().filename().string();
        for (char& c : m.folder) if (c == '\\') c = '/';
        std::error_code e2;
        m.ownDll = fs::exists(d.path() / "Assets" / "CvGameCoreDLL.dll", e2);
        if (!m.ownDll && !fs::is_directory(d.path() / "Assets", e2)) continue;
        for (const auto& f : fs::directory_iterator(d.path(), e2)) if (lower(f.path().extension().string()) == ".ini") {
            if (FILE* h = fopen(f.path().string().c_str(), "rb")) {
                char b[1024];
                while (fgets(b, sizeof b, h)) {
                    std::string l = b; const size_t q = l.find('='); if (q == std::string::npos) continue;
                    std::string k = lower(l.substr(0, q)), v = l.substr(q + 1);
                    auto trim = [](std::string& s) { while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back(); while (!s.empty() && isspace((unsigned char)s[0])) s.erase(0, 1); };
                    trim(k); trim(v);
                    if (k == "description" && v != "0" && v.compare(0, 7, "TXT_KEY") != 0) m.about = v;
                }
                fclose(h);
            }
            if (!m.about.empty()) break;
        }
        g_mods.push_back(m);
    }
    std::sort(g_mods.begin(), g_mods.end(), [](const Mod& a, const Mod& b) { return lower(a.name) < lower(b.name); });
    Mod plain; plain.folder = assetFolders().bts; plain.ownDll = true; plain.about = "The game itself, without a mod.";
    for (char& c : plain.folder) if (c == '\\') c = '/';
    plain.name = folderName(plain.folder);
    g_mods.insert(g_mods.begin(), plain);
    for (size_t i = 0; i < g_mods.size(); ++i) if (lower(g_mods[i].name) == lower(folderName(assetFolders().mod))) g_mod = (int)i;
}
void drawMods(bool ready, const std::string& status)
{
    const float ww = std::min(880.0f, ui.w - 20), hh = std::min(600.0f, ui.h - 20), wx = (ui.w - ww) / 2, wy = (ui.h - hh) / 2;
    ui.window(wx, wy, ww, hh, "Mods");
    const ImU32 head = theme().color("", "SF_CtrlTheme_Civ4_Control_Color_HeaderText", kWhite);
    ui.panel("Panel_Black25", wx + 20, wy + 42, ww - 40, 178);
    ui.text(wx + 34, wy + 60, "Running now", 17, head);
    float y = wy + 86;
    auto row = [&](const std::string& a, const std::string& b) { ui.text(wx + 34, y, a, 15, IM_COL32(214, 200, 180, 255)); ui.text(wx + 170, y, b, 15, kWhite, Left, ww - 210); y += 23; };
    row("Mod", folderName(assetFolders().mod)); row("Folder", assetFolders().mod);
    for (const SetupRow& r : setup().rows("HOSTINFO")) row(r.type, r.desc);
    row("State", ready ? "Ready to play" : status.empty() ? "Loading..." : status);
    const float ly = wy + 230, lh = hh - 230 - 64, lw = (ww - 50) * 0.45f, rx = wx + 30 + lw;
    ui.panel("Panel_Black25", wx + 20, ly, lw, lh); ui.panel("Panel_Black25", rx, ly, ww - 50 - lw, lh);
    std::vector<std::string> names; for (const Mod& m : g_mods) names.push_back(m.name);
    ui.rows("mods", wx + 26, ly + 6, lw - 12, lh - 12, names, g_mod);
    const bool now = g_mod >= 0 && lower(g_mods[(size_t)g_mod].name) == lower(folderName(assetFolders().mod));
    if (g_mod >= 0) {
        const Mod& m = g_mods[(size_t)g_mod];
        ui.clip(rx, ly, ww - 50 - lw, lh);
        const float rw = ww - 50 - lw - 28;
        float ty = ly + 10; ty += ui.paragraph(rx + 14, ty, rw, m.name, 19, head) + 8;
        if (!m.about.empty()) ty += ui.paragraph(rx + 14, ty, rw, m.about, 16) + 10;
        ty += ui.paragraph(rx + 14, ty, rw, m.ownDll ? "Has its own game rules (CvGameCoreDLL.dll)." : "Uses the game rules of Beyond the Sword.", 15, IM_COL32(214, 200, 180, 255)) + 10;
        if (!now) ui.paragraph(rx + 14, ty, rw, "Tested most with Ashes of Erebus, Rhye's and Fall and Beyond the Sword itself. Other mods may have faults.", 15, IM_COL32(255, 205, 150, 255));
        ui.unclip();
    }
    if (ui.button(wx + 24, wy + hh - 48, 130, "Back")) leave();
    if (ui.button(wx + ww - 224, wy + hh - 48, 200, now ? "Restart This Mod" : "Restart With This Mod", g_mod >= 0)) g_action = "mod " + g_mods[(size_t)g_mod].folder;
}

/* ---- the pages ---------------------------------------------------------------------------- */

void open(const std::string& a)
{
    if (a == "exit") { g_action = "exit"; return; }
    if (a.compare(0, 7, "screen ") == 0) { g_action = a; return; }
    g_from = g_page;
    if (a == "load") listSaves();
    if (a == "mods") listMods();
    if (a == "playnow") g_step = 0;
    if (a == "settings") settingsReload();                 /* a game may have changed them */
    g_page = a;
    /* A person at every hot seat, but only one in the other games. */
    if (a == "hotseat") { if (game.slots.size() > 1) game.slots[1].who = 0; }
    else if (a == "custom") for (size_t i = 1; i < game.slots.size(); ++i) if (game.slots[i].who == 0) game.slots[i].who = 1;
}
void drawPage(bool ready, const std::string& status)
{
    pugi::xml_node p;
    for (pugi::xml_node n : g_root.children("Page")) if (g_page == n.attribute("id").value()) p = n;
    if (!p) { g_page = "main"; return; }
    struct Entry { std::string label, page, action, note; bool on; };
    std::vector<Entry> e;
    for (pugi::xml_node n : p.children()) {
        if (std::string(n.name()) == "ModItems") {
            for (const SetupRow& r : setup().rows("MENUITEM")) e.push_back({r.desc, "", "screen " + r.type, "", ready});
            continue;
        }
        e.push_back({n.attribute("label").value(), n.attribute("page").value(), n.attribute("action").value(), n.attribute("note").value(),
                     !n.attribute("off").as_bool() && (ready || !n.attribute("host").as_bool())});
    }
    const float step = std::min(42.0f, (ui.h * p.attribute("high").as_float(0.39f) - 30) / e.size()), px = std::min(22.0f, step * 0.55f), ph = step * e.size() + 36, pw = 330;
    const float mx = ui.w * p.attribute("x").as_float(0.5f), top = std::min(ui.h - ph - 26, ui.h * p.attribute("y").as_float(0.6f) - ph / 2);
    ui.panel("Panel_MainStart", mx - pw / 2, top, pw, ph);
    std::string note;
    for (size_t i = 0; i < e.size(); ++i) {
        std::string t = e[i].label; for (char& c : t) if ((unsigned char)c < 128) c = (char)toupper(c);
        const float y = top + 18 + step * (i + 0.5f);
        if (ui.over(mx - pw / 2, y - step / 2, pw, step)) note = e[i].note;
        if (!ui.words(mx, y, t, px, e[i].on)) continue;
        if (!e[i].page.empty()) { g_page = e[i].page; if (g_page == "main") g_sound = "AS2D_IF_SCREENBACK"; } else open(e[i].action);
    }
    if (note.empty() && !ready) note = status.empty() ? "Loading..." : status;
    ui.text(ui.w / 2, ui.h - 14, note, 15, IM_COL32(235, 220, 195, 255), Middle, ui.w - 40);
}

} // namespace

std::string& menuSaveFolder() { static std::string s; return s; }

bool menuLoad(const std::string& file)
{
    const pugi::xml_parse_result r = g_doc.load_file(file.c_str());
    if (!r) { fprintf(stderr, "[menu] %s: %s\n", file.c_str(), r.description()); return false; }
    g_root = g_doc.child("MainMenu");
    return (bool)g_root;
}

const std::vector<MenuBack>& menuBacks()
{
    static std::vector<MenuBack> all; static bool done = false;
    if (done) return all;
    done = true;
    pugi::xml_document menus, art;
    for (const std::string& r : defaultAssetRoots()) if (menus.load_file((r + "/Assets/XML/Art/CIV4MainMenus.xml").c_str())) break;
    std::vector<std::string> want;
    for (const auto& n : menus.select_nodes("//MainMenu")) {
        const pugi::xml_node m = n.node();
        all.push_back({m.child_value("Type"), m.child_value("Description"), m.child_value("Scene"), m.child_value("Soundtrack")});
    }
    std::vector<std::string> path(all.size());
    for (const std::string& r : defaultAssetRoots()) {
        if (!art.load_file((r + "/Assets/XML/Art/CIV4ArtDefines_Interface.xml").c_str())) continue;
        for (const auto& n : art.select_nodes("//InterfaceArtInfo")) for (size_t i = 0; i < all.size(); ++i)
            if (path[i].empty() && all[i].scene == n.node().child_value("Type")) path[i] = n.node().child_value("Path");
    }
    for (size_t i = 0; i < all.size(); ++i) all[i].scene = path[i];
    fprintf(stderr, "[menu] %zu backgrounds\n", all.size());
    return all;
}
const MenuBack* menuBack()
{
    const std::vector<MenuBack>& a = menuBacks();
    const std::string want = settingText("MENU", "");
    for (const MenuBack& b : a) if (b.type == want) return &b;
    return a.empty() ? nullptr : &a[0];
}

std::string menuRender(float W, float H, float wheel, bool hostReady, const std::string& hostStatus, std::string& sound)
{
    g_action.clear(); g_sound.clear();
    const Setup& s = setup();
    if (s.ready && game.serial != s.serial) {
        static int sections = -1;                                   /* new data, not just a map script's */
        if (sections != (int)s.rows("CIV").size() || game.serial < 0) { sections = (int)s.rows("CIV").size(); gameDefaults(); }
        game.serial = s.serial;
    }
    hostReady = hostReady && s.ready;
    if (!hostReady && (g_page == "custom" || g_page == "hotseat" || g_page == "playnow" || g_page == "scenario")) g_page = "main";
    ui.begin(W, H, wheel);
    if (g_page == "custom" || g_page == "hotseat") { askScript(); drawCustom(g_page == "hotseat"); }
    else if (g_page == "playnow") { askScript(); drawPlayNow(); }
    else if (g_page == "scenario") drawScenario();
    else if (g_page == "load") drawLoad();
    else if (g_page == "settings") drawSettings();
    else if (g_page == "mods") drawMods(hostReady, hostStatus);
    else drawPage(hostReady, hostStatus);
    ui.end();
    sound = g_sound;
    return g_action;
}

bool menuStatus(float W, float H, bool error, const std::string& message, std::string& sound, const std::string& button)
{
    g_sound.clear();
    ui.list.id.clear();
    ui.begin(W, H, 0);
    const float ww = std::min(620.0f, ui.w - 20), hh = error ? 190.0f : 130.0f, x = (ui.w - ww) / 2, y = ui.h * 0.62f - hh / 2;
    ui.window(x, y, ww, hh, error ? "Error" : "Loading");
    ui.clip(x + 10, y + 30, ww - 20, hh - 40);
    ui.paragraph(x + 26, y + 52, ww - 52, message, 18, error ? IM_COL32(255, 190, 160, 255) : kWhite);
    ui.unclip();
    const bool back = error && ui.button(x + ww / 2 - 140, y + hh - 50, 280, button);
    ui.end();
    sound = g_sound;
    return back;
}

/* A game is on: leaving it leads to the first page, not to where the game was set up. */
void menuHome() { g_page = g_from = "main"; ui.list.id.clear(); }

bool menuEscape()
{
    if (!ui.list.id.empty()) { ui.list.id.clear(); return true; }
    if (g_page == "main") return false;
    if (g_page == "single" || g_page == "multi") g_page = "main"; else g_page = g_from;
    return true;
}

} // namespace cv4engine
