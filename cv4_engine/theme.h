// theme.h — reads the mod's interface theme (Resource/Civ4.thm and the files it
// includes) and draws controls the way it describes them.
//
// A theme is a set of styles; a style is a bag of named properties: colours,
// margins, and skins, which are stacks of nine-part pictures. Styles inherit
// from others by `map PREFIX = STYLE`. Notes on the format:
// research_notes/Civ4 visual parity roadmap/ui.md, section 1.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ImDrawList;

namespace cv4engine {

struct ThemeLayer {
    enum Fill { Empty, Scale, Tile, Fixed, Color };
    std::string image;                           /* as interfaceTexture() takes it */
    float margin[4] = {0, 0, 0, 0}, indent[4] = {0, 0, 0, 0};     /* left top right bottom */
    Fill center = Empty, sides = Empty;
    uint32_t tint = 0xffffffffu, color = 0;      /* IM_COL32 */
    int off = 0;                                 /* sides left out: 1 left 2 top 4 right 8 bottom */
    /* The middle, across and down: stretched, repeated, or in its own size at
     * one place. */
    enum Way { Stretch, Repeat, Start, Middle, End };
    Way across = Stretch, down = Stretch;
};
typedef std::vector<ThemeLayer> ThemeSkin;

class Theme {
public:
    /* The first asset root with a Resource/Civ4.thm, or one .thm file of another
     * name there: the mod's, else the game's. */
    bool load();
    bool loaded() const { return mLoaded; }

    /* Style names without "GFC_Control_" / "SF_CtrlTheme_Civ4_Control_" and "_Style"
     * are fine too: "StandardButton", "Panel_Main". Null: no such style or property. */
    const ThemeSkin* skin(const std::string& style, const std::string& prop) const;
    uint32_t color(const std::string& style, const std::string& prop, uint32_t otherwise) const;
    float number(const std::string& style, const std::string& prop, float otherwise) const;
    bool hasStyle(const std::string& style) const;
private:
    bool mLoaded = false;
};

Theme& theme();

/* Draws a skin over x,y,w,h (layout pixels; k: window pixels per layout pixel).
 * only: just this layer of it, -1 = all. tint: a colour (IM_COL32) in place of
 * the layers' own, 0 = their own; a progress bar's fill gets its colour so. */
void drawSkin(ImDrawList* dl, float k, const ThemeSkin* skin, float x, float y, float w, float h, float solid = 1,
              int only = -1, uint32_t tint = 0);
/* A picture's size, once interfaceTexture() has loaded it. */
bool interfaceTextureSize(const std::string& ref, float& w, float& h);

} // namespace cv4engine
