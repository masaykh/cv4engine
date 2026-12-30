// theme.cpp — see theme.h.
#include "theme.h"
#include "asset_roots.h"
#include <bgfx/bgfx.h>
#include <bx/bx.h>
#include <imgui/imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>

namespace cv4engine {

bgfx::TextureHandle interfaceTexture(const std::string& ref);    /* hud_renderer.cpp */

namespace {

struct Token { char kind; std::string s; };      /* 'n' name, 'd' number, 's' string, else the sign itself */
typedef std::vector<Token> Tokens;
typedef std::map<std::string, Tokens> LayerProps;

struct Value {
    Tokens tokens;                               /* an expression, or */
    std::vector<LayerProps> layers;              /* a skin */
    bool isSkin = false;
};
struct Style {
    std::unordered_map<std::string, Value> props;
    std::vector<std::pair<std::string, std::string>> maps;        /* prefix, style */
};

std::unordered_map<std::string, Style> g_styles;
std::unordered_map<std::string, Value> g_global;                  /* shared skins, loose properties */
std::string g_root;                                               /* folder that holds Resource/ */
std::map<std::string, ThemeSkin> g_skins;                         /* finished ones */
std::map<std::string, std::string> g_names;

const char* const kBase = "GFC_Control_DefaultControl_Style";

bool readFile(const std::string& path, std::string& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[65536]; size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

/* One pass over strings and both kinds of comment: the files have "//" lines
 * with an opening comment sign in them. */
Tokens lex(const std::string& s)
{
    Tokens t;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        if (isspace(c)) { ++i; continue; }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') ++i; continue; }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            const size_t e = s.find("*/", i + 2);
            i = e == std::string::npos ? s.size() : e + 2;
            continue;
        }
        if (c == '"') {
            const size_t e = s.find('"', i + 1);
            if (e == std::string::npos) break;
            t.push_back({'s', s.substr(i + 1, e - i - 1)}); i = e + 1;
            continue;
        }
        if (isdigit(c) || (c == '-' && i + 1 < s.size() && isdigit((unsigned char)s[i + 1]))) {
            size_t e = i + 1;
            while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '.')) ++e;
            t.push_back({'d', s.substr(i, e - i)}); i = e;
            continue;
        }
        if (isalpha(c) || c == '_' || c == '.') {
            size_t e = i + 1;
            while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == '_')) ++e;
            t.push_back({'n', s.substr(i, e - i)}); i = e;
            continue;
        }
        if (strchr("{}()[]=;:,", c)) t.push_back({(char)c, std::string(1, (char)c)});
        ++i;                                     /* anything else is a slip the original forgives */
    }
    return t;
}

struct Parser {
    const Tokens& t;
    std::string dir;
    size_t i = 0;
    Parser(const Tokens& tokens, const std::string& d) : t(tokens), dir(d) {}

    bool at(char k, size_t o = 0) const { return i + o < t.size() && t[i + o].kind == k; }
    static std::string full(const std::string& name, const std::string& prefix)
    {
        if (name.empty() || name[0] != '.') return name;
        return prefix.empty() ? name.substr(1) : prefix + "_" + name.substr(1);
    }
    /* To the ';'. Names that start with a dot get the prefix they stand under. */
    Tokens expression(const std::string& prefix)
    {
        Tokens e;
        while (i < t.size() && t[i].kind != ';' && t[i].kind != '}' && t[i].kind != ':') {
            Token k = t[i++];
            if (k.kind == 'n') k.s = full(k.s, prefix);
            e.push_back(k);
        }
        while (i < t.size() && t[i].kind != ';' && t[i].kind != '}') ++i;      /* ": GFC_Control_Color" */
        if (at(';')) ++i;
        return e;
    }
    Value skinBody(const std::string& prefix)    /* after the '{' */
    {
        Value v; v.isSkin = true;
        while (i < t.size() && !at('}')) {
            if (at('n') && t[i].s == "layer" && at('{', 1)) {
                i += 2;
                LayerProps l;
                while (i < t.size() && !at('}')) {
                    if (at('n') && at('=', 1)) { const std::string key = t[i].s; i += 2; l[key] = expression(prefix); }
                    else ++i;
                }
                ++i;
                v.layers.push_back(l);
            } else ++i;
        }
        ++i;
        return v;
    }
    void block(const std::string& prefix, Style* style, const std::string& owner = "")
    {
        while (i < t.size()) {
            if (at('}')) { ++i; return; }
            if (!at('n')) { ++i; continue; }
            const std::string w = t[i].s;
            if (w == "include" && at('s', 1)) { include(t[i + 1].s); i += 2; continue; }
            if (w == "resource_path") { i += 2; continue; }
            if (w == "with" && at('n', 1)) {
                const std::string p = full(t[i + 1].s, prefix);
                i += 2; if (at('{')) ++i;
                block(p, style, owner);
                continue;
            }
            if ((w == "style" || w == "skin") && at('n', 1)) {
                const std::string name = full(t[i + 1].s, prefix);
                i += 2; if (at('{')) ++i;
                if (w == "skin") { const Value v = skinBody(prefix); if (style) style->props[name] = v; g_global[name] = v; }
                else             block(prefix, &g_styles[name], name);
                continue;
            }
            if (w == "map" && at('n', 1)) {
                const std::string p = full(t[i + 1].s, prefix);
                i += 2; if (at('=')) ++i;
                const Tokens e = expression(prefix);
                if (style && !e.empty()) style->maps.push_back({p, e[0].s});
                continue;
            }
            if (at('n', 1)) ++i;                 /* a type before the name */
            const std::string name = full(t[i].s, prefix);
            if (at('{', 1)) {
                i += 2;
                if (!style) block(prefix, &g_styles[name], name);
                else if (at('}') || (at('n') && t[i].s == "layer")) style->props[name] = skinBody(prefix);
                else { const std::string in = owner + "/" + name; block(prefix, &g_styles[in], in); }
            } else if (at('=', 1)) {
                i += 2;
                Value v; v.tokens = expression(prefix);
                (style ? style->props : g_global)[name] = v;
            } else ++i;
        }
    }
    void include(const std::string& name);
};

int g_files = 0;
bool parseFile(const std::string& path)
{
    std::string text;
    if (g_files > 200 || !readFile(path, text)) return false;
    ++g_files;
    const Tokens t = lex(text);
    Parser p(t, path.substr(0, path.find_last_of('/') + 1));
    while (p.i < t.size()) p.block("", nullptr);
    return true;
}
/* "Mods/X/Resource/..." counts from the game's folder, other names from the file's. */
void Parser::include(const std::string& name)
{
    if (parseFile(dir + name)) return;
    const size_t r = name.find("Resource/");
    if (r != std::string::npos && parseFile(g_root + "/" + name.substr(r))) return;
    fprintf(stderr, "[theme] can't include %s\n", name.c_str());
}

const Value* lookup(const std::string& style, const std::string& prop, int depth = 0)
{
    if (depth > 24) return nullptr;
    const auto s = g_styles.find(style);
    if (s == g_styles.end()) return nullptr;
    const auto p = s->second.props.find(prop);
    if (p != s->second.props.end()) return &p->second;
    for (const auto& m : s->second.maps)
        if (prop.compare(0, m.first.size(), m.first) == 0)
            if (const Value* v = lookup(m.second, prop, depth + 1)) return v;
    return nullptr;
}

/* Follows names until something that is no name: a constructor, a number, a skin. */
const Value* resolve(const std::string& style, const Value* v)
{
    for (int n = 0; v && n < 32; ++n) {
        if (v->isSkin || v->tokens.empty()) return v;
        const Tokens& e = v->tokens;
        if (e[0].kind != 'n') return v;
        const Value* next = nullptr;
        if (e.size() == 4 && e[1].kind == '[') next = lookup(e[0].s, e[2].s);
        else if (e.size() == 1) {
            next = lookup(style, e[0].s);
            if (!next || next == v) next = lookup(kBase, e[0].s);
            if (!next || next == v) { const auto g = g_global.find(e[0].s); next = g == g_global.end() ? nullptr : &g->second; }
        } else return v;
        if (next == v) return nullptr;
        v = next;
    }
    return v;
}
const Value* resolve(const std::string& style, const Tokens& e, Value& hold)
{
    hold = Value(); hold.tokens = e;
    return resolve(style, &hold);
}

bool numbers(const Value* v, const char* ctor, std::vector<float>& out)
{
    if (!v || v->tokens.size() < 3 || v->tokens[0].s != ctor) return false;
    out.clear();
    for (const Token& k : v->tokens) if (k.kind == 'd') out.push_back((float)strtol(k.s.c_str(), nullptr, 0));
    return true;
}
bool toColor(const Value* v, uint32_t& c)
{
    std::vector<float> n;
    if (!numbers(v, "GColor", n)) return false;
    if (n.size() >= 3) { c = IM_COL32((int)n[0], (int)n[1], (int)n[2], n.size() > 3 ? (int)n[3] : 255); return true; }
    for (const Token& k : v->tokens) {
        if (k.s == "White") { c = IM_COL32_WHITE; return true; }
        if (k.s == "Black") { c = IM_COL32_BLACK; return true; }
    }
    return false;
}
bool has(const Value* v, const char* word)
{
    if (v) for (const Token& k : v->tokens) if (k.s == word) return true;
    return false;
}

const Value* fieldOf(const std::string& style, const LayerProps& l, const char* key, Value& hold)
{
    const auto i = l.find(key);
    return i == l.end() ? nullptr : resolve(style, i->second, hold);
}

std::vector<LayerProps> inherited(const std::string& style, const Value* v, int depth = 0)
{
    if (!v || !v->isSkin || depth > 12) return {};
    const std::vector<LayerProps>* base = nullptr;
    std::vector<LayerProps> hold;
    for (const LayerProps& l : v->layers) {
        const auto i = l.find("Inherit");
        if (i == l.end()) continue;
        Value h; const Value* b = resolve(style, i->second, h);
        if (b && b != v) { hold = inherited(style, b, depth + 1); base = &hold; }
        break;
    }
    if (!base) return v->layers;
    std::vector<LayerProps> out = hold;
    if (out.size() < v->layers.size()) out.resize(v->layers.size());
    for (size_t n = 0; n < v->layers.size(); ++n) {
        /* A mark of its own (the glow of a ticked box) comes on top, it takes no other's place. */
        if (v->layers[n].count("Center") && n < hold.size()) { out.push_back(v->layers[n]); continue; }
        for (const auto& f : v->layers[n]) if (f.first != "Inherit") out[n][f.first] = f.second;
    }
    return out;
}

ThemeSkin build(const std::string& style, const Value* v)
{
    ThemeSkin skin;
    for (const LayerProps& l : inherited(style, v)) {
        ThemeLayer o; Value h1, h2, h3;
        const Value* flags = fieldOf(style, l, "LayerFlags", h1);
        const Value* center = fieldOf(style, l, "CenterFlags", h2);
        if (has(flags, "GFC_BITMAPSKIN_NOTVISIBLE")) continue;
        auto flag = [&](const char* w) { return has(flags, (std::string("GFC_BITMAPSKIN_") + w).c_str()); };
        o.center = flag("CENTER_FILL") ? ThemeLayer::Color : flag("CENTER_TILE") ? ThemeLayer::Tile
                 : flag("CENTER_FIXED") ? ThemeLayer::Fixed
                 : flag("CENTER_BILINEAR") || flag("CENTER_SCALE") ? ThemeLayer::Scale : ThemeLayer::Empty;
        o.sides = flag("SIDES_BILINEAR") || flag("SIDES_SCALE") || flag("SIDES_FILL") ? ThemeLayer::Scale
                : flag("SIDES_TILE") ? ThemeLayer::Tile
                /* Sides nobody mentions follow the middle. */
                : flag("SIDES_EMPTY") || o.center == ThemeLayer::Color || o.center == ThemeLayer::Fixed ? ThemeLayer::Empty : o.center;
        if (center) {
            auto way = [&](char d, const char* end) {
                const std::string s = std::string("GFC_BITMAPSKIN_SECTION_") + d;
                return has(center, (s + "TILE").c_str()) ? ThemeLayer::Repeat
                     : has(center, (s + "FIXED_CENTER").c_str()) ? ThemeLayer::Middle
                     : has(center, (s + "FIXED_" + end).c_str()) ? ThemeLayer::End
                     : has(center, (s + "FIXED").c_str()) ? ThemeLayer::Start : ThemeLayer::Stretch;
            };
            o.center = ThemeLayer::Scale; o.across = way('H', "RIGHT"); o.down = way('V', "BOTTOM");
        }

        const char* const sides[4] = {"LeftFlags", "TopFlags", "RightFlags", "BottomFlags"};
        for (int s = 0; s < 4; ++s) { Value h; if (has(fieldOf(style, l, sides[s], h), "GFC_BITMAPSKIN_SECTION_EMPTY")) o.off |= 1 << s; }
        if (flag("SIDES_FILL")) { Value h; toColor(fieldOf(style, l, "FactorColor", h), o.color); o.sides = ThemeLayer::Color; }

        const bool add = has(fieldOf(style, l, "DestCombine", h3), "Add");
        std::vector<float> n;
        if (numbers(fieldOf(style, l, "Margin", h3), "GRectMargin", n)) {
            if (n.size() == 1) n.resize(4, n[0]);
            for (size_t m = 0; m < 4 && m < n.size(); ++m) o.margin[m] = n[m];
        }
        if (numbers(fieldOf(style, l, "Indent", h3), "GRectMargin", n)) {
            if (n.size() == 1) n.resize(4, n[0]);
            for (size_t m = 0; m < 4 && m < n.size(); ++m) o.indent[m] = n[m];
        }
        toColor(fieldOf(style, l, "CenterColor", h3), o.color);
        const Value* fc = fieldOf(style, l, "FactorCombine", h3);
        Value h4; uint32_t tint = IM_COL32_WHITE;
        if (fc && fc->tokens.size() >= 5 && toColor(fieldOf(style, l, "FactorColor", h4), tint)) {
            /* (colour, alpha): Modulate takes the factor's, Source the picture's. */
            uint32_t rgb = 0xffffffu, a = 255;
            if (fc->tokens[2].s == "Modulate") rgb = tint & 0xffffffu;
            if (fc->tokens[4].s == "Modulate") a = tint >> 24;
            o.tint = rgb | a << 24;
        }
        Value h5;
        const Value* im = fieldOf(style, l, "Image", h5);
        /* Only a middle, in its own size: a check mark. */
        if (!im) { im = fieldOf(style, l, "Center", h5); if (im) { o.center = ThemeLayer::Fixed; o.sides = ThemeLayer::Empty; } }
        if (im && im->tokens.size() > 2 && im->tokens[0].s == "GBitmap" && im->tokens[2].kind == 's') {
            o.image = "Resource/" + im->tokens[2].s;
            std::vector<float> d; numbers(im, "GBitmap", d);
            char cell[64] = "|1|1|0|0";
            if (has(im, "HVGrid") && d.size() >= 4)
                snprintf(cell, sizeof cell, "|%d|%d|%d|%d", (int)d[0], (int)d[1], (int)d[2], (int)d[3]);
            else if (d.size() >= 2)
                snprintf(cell, sizeof cell, has(im, "Vertical") ? "|1|%d|0|%d" : "|%d|1|%d|0", (int)d[0], (int)d[1]);
            o.image += cell;
            if (add) o.image += "|+";
        }
        if (o.image.empty() && o.center != ThemeLayer::Color && o.sides != ThemeLayer::Color) continue;
        skin.push_back(o);
    }
    return skin;
}

const std::string& styleName(const std::string& s)
{
    const auto i = g_names.find(s);
    if (i != g_names.end()) return i->second;
    std::string n = s;
    for (const char* pre : {"", "GFC_Control_", "SF_CtrlTheme_Civ4_Control_"})
        for (const char* post : {"", "_Style"})
            if (g_styles.count(pre + s + post)) n = pre + s + post;
    return g_names[s] = n;
}

} // namespace

Theme& theme() { static Theme t; return t; }

bool Theme::load()
{
    g_styles.clear(); g_global.clear(); g_skins.clear(); g_names.clear(); g_files = 0;
    mLoaded = false;
    for (const std::string& root : defaultAssetRoots()) {
        g_root = root;
        std::string file = root + "/Resource/Civ4.thm";
        std::error_code e;
        if (!std::filesystem::exists(file, e)) {         /* Caveman2Cosmos: C2C.thm */
            std::vector<std::string> own;
            for (const auto& f : std::filesystem::directory_iterator(root + "/Resource", e))
                if (f.path().extension() == ".thm") own.push_back(f.path().filename().string());
            if (own.size() == 1) file = root + "/Resource/" + own[0];
        }
        if (parseFile(file) && g_styles.size() > 20) { mLoaded = true; break; }
    }
    fprintf(stderr, "[theme] %s: %d files, %zu styles\n", mLoaded ? g_root.c_str() : "none", g_files, g_styles.size());
    return mLoaded;
}

bool Theme::hasStyle(const std::string& s) const { return g_styles.count(styleName(s)) != 0; }

const ThemeSkin* Theme::skin(const std::string& s, const std::string& prop) const
{
    const std::string key = s + "\n" + prop;
    const auto i = g_skins.find(key);
    if (i != g_skins.end()) return i->second.empty() ? nullptr : &i->second;
    const std::string& style = styleName(s);
    const Value* v = lookup(style, prop);
    if (s.empty()) { const auto g = g_global.find(prop); if (g != g_global.end()) v = &g->second; }     /* a shared skin */
    ThemeSkin& k = g_skins[key];
    if (v) k = build(style, resolve(style, v));
    return k.empty() ? nullptr : &k;
}

uint32_t Theme::color(const std::string& s, const std::string& prop, uint32_t otherwise) const
{
    const std::string& style = styleName(s);
    const Value* v = lookup(style, prop);
    if (!v) v = lookup(kBase, prop);
    uint32_t c = otherwise;
    toColor(resolve(style, v), c);
    return c;
}

float Theme::number(const std::string& s, const std::string& prop, float otherwise) const
{
    const std::string& style = styleName(s);
    const Value* v = resolve(style, lookup(style, prop));
    return v && v->tokens.size() == 1 && v->tokens[0].kind == 'd' ? (float)atof(v->tokens[0].s.c_str()) : otherwise;
}

void drawSkin(ImDrawList* dl, float k, const ThemeSkin* skin, float x, float y, float w, float h, float solid, int only, uint32_t tint)
{
    auto thin = [&](ImU32 c) { return (c & 0x00ffffffu) | ((ImU32)((c >> 24) * solid + 0.5f) << 24); };
    if (!skin || w <= 0 || h <= 0) return;
    int layer = -1;
    for (const ThemeLayer& l : *skin) {
        if (++layer != only && only >= 0) continue;
        const float x0 = x + l.indent[0], y0 = y + l.indent[1], x3 = x + w - l.indent[2], y3 = y + h - l.indent[3];
        if (x3 <= x0 || y3 <= y0) continue;
        if (l.center == ThemeLayer::Color)
            dl->AddRectFilled(ImVec2(x0 * k, y0 * k), ImVec2(x3 * k, y3 * k), thin(l.color));
        if (l.sides == ThemeLayer::Color) {
            const float a = x0 + l.margin[0], b = y0 + l.margin[1], c = x3 - l.margin[2], d = y3 - l.margin[3];
            const float r[4][4] = {{x0, y0, x3, b}, {x0, d, x3, y3}, {x0, b, a, d}, {c, b, x3, d}};
            for (const auto& q : r) if (q[2] > q[0] && q[3] > q[1])
                dl->AddRectFilled(ImVec2(q[0] * k, q[1] * k), ImVec2(q[2] * k, q[3] * k), thin(l.color));
        }
        if (l.image.empty()) continue;
        const bgfx::TextureHandle t = interfaceTexture(l.image);
        float tw, th;
        if (!bgfx::isValid(t) || !interfaceTextureSize(l.image, tw, th)) continue;
        ImGui::TextureBgfx tx{}; tx.handle = t; tx.flags = IMGUI_FLAGS_ALPHA_BLEND;
        const ImTextureID id = bx::bitCast<ImTextureID>(tx);
        /* Corners shrink when the box is smaller than both together. */
        const float mw = l.margin[0] + l.margin[2], mh = l.margin[1] + l.margin[3];
        const float sx = mw > x3 - x0 && mw > 0 ? (x3 - x0) / mw : 1, sy = mh > y3 - y0 && mh > 0 ? (y3 - y0) / mh : 1;
        const float X[4] = {x0, x0 + l.margin[0] * sx, x3 - l.margin[2] * sx, x3};
        const float Y[4] = {y0, y0 + l.margin[1] * sy, y3 - l.margin[3] * sy, y3};
        const float U[4] = {0, l.margin[0], tw - l.margin[2], tw}, V[4] = {0, l.margin[1], th - l.margin[3], th};
        auto quad = [&](float ax, float ay, float bx, float by, float u0, float v0, float u1, float v1) {
            if (bx - ax < 0.01f || by - ay < 0.01f || u1 <= u0 || v1 <= v0) return;
            /* Stretched pieces must not pick up their neighbours. */
            if (bx - ax > u1 - u0 && u1 - u0 > 1) { u0 += 0.5f; u1 -= 0.5f; }
            if (by - ay > v1 - v0 && v1 - v0 > 1) { v0 += 0.5f; v1 -= 0.5f; }
            dl->AddImage(id, ImVec2(ax * k, ay * k), ImVec2(bx * k, by * k), ImVec2(u0 / tw, v0 / th), ImVec2(u1 / tw, v1 / th), thin(tint ? tint : l.tint));
        };
        for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) {
            if (((l.off & 1) && c == 0 && r == 1) || ((l.off & 2) && r == 0 && c == 1) || ((l.off & 4) && c == 2 && r == 1) || ((l.off & 8) && r == 2 && c == 1)) continue;
            const bool mid = r == 1 && c == 1, corner = r != 1 && c != 1;
            const ThemeLayer::Fill f = mid ? l.center : l.sides;
            if (f == ThemeLayer::Empty || f == ThemeLayer::Color) continue;
            const float pw = U[c + 1] - U[c], ph = V[r + 1] - V[r];
            if (pw <= 0 || ph <= 0) continue;
            if (f == ThemeLayer::Fixed) {
                const float qx = floorf((X[c] + X[c + 1] - pw) / 2), qy = floorf((Y[r] + Y[r + 1] - ph) / 2);
                quad(qx, qy, qx + pw, qy + ph, U[c], V[r], U[c + 1], V[r + 1]);
                continue;
            }
            if (mid && (l.across > ThemeLayer::Repeat || l.down > ThemeLayer::Repeat)) {
                /* In its own size at least one way; what sticks out is cut off. */
                auto line = [](ThemeLayer::Way way, float from, float to, float size, float& at, float& step) {
                    at = from; step = size;
                    if (way == ThemeLayer::Stretch) step = to - from;
                    else if (way == ThemeLayer::Middle) at = floorf((from + to - size) / 2);
                    else if (way == ThemeLayer::End) at = to - size;
                };
                float x1, y1, sx1, sy1;
                line(l.across, X[1], X[2], pw, x1, sx1); line(l.down, Y[1], Y[2], ph, y1, sy1);
                if (sx1 < 0.5f || sy1 < 0.5f) continue;
                dl->PushClipRect(ImVec2(x0 * k, y0 * k), ImVec2(x3 * k, y3 * k), true);
                for (float ay = y1; ay < Y[2] - 0.01f; ay += sy1) {
                    for (float ax = x1; ax < X[2] - 0.01f; ax += sx1) {
                        quad(ax, ay, ax + sx1, ay + sy1, U[1], V[1], U[2], V[2]);
                        if (l.across != ThemeLayer::Repeat) break;
                    }
                    if (l.down != ThemeLayer::Repeat) break;
                }
                dl->PopClipRect();
                continue;
            }
            const bool tx1 = (f == ThemeLayer::Tile && !corner && c == 1) || (mid && l.across == ThemeLayer::Repeat);
            const bool ty1 = (f == ThemeLayer::Tile && !corner && r == 1) || (mid && l.down == ThemeLayer::Repeat);
            const float stepX = tx1 ? pw : X[c + 1] - X[c], stepY = ty1 ? ph : Y[r + 1] - Y[r];
            if (stepX < 0.5f || stepY < 0.5f) continue;
            for (float ay = Y[r]; ay < Y[r + 1] - 0.01f; ay += stepY)
                for (float ax = X[c]; ax < X[c + 1] - 0.01f; ax += stepX) {
                    const float fx = std::min(1.f, (X[c + 1] - ax) / stepX), fy = std::min(1.f, (Y[r + 1] - ay) / stepY);
                    quad(ax, ay, ax + stepX * fx, ay + stepY * fy, U[c], V[r], U[c] + pw * fx, V[r] + ph * fy);
                }
        }
    }
}

} // namespace cv4engine
