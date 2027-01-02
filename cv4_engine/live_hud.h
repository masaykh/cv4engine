// live_hud.h — draws the mod's main interface (CvMainInterface) as it is now.
//
// modhost runs the mod's own Python and sends the visible widgets as text
// (SNAPSHOT_HUD, layout in cv4_ipc.h). This draws them pixel for pixel, with the
// game's font, text icons and panel pictures, and says which one was clicked.
#pragma once
#include <bgfx/bgfx.h>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

struct ImFont;

namespace cv4engine {

/* From the IPC thread (or a scene file). */
void liveHudIngest(const char* text, size_t n);
/* Another game begins: forget the last one's interface. */
void liveHudReset();
/* The last text received, for scene files. */
std::string liveHudText();

/* The size the interface should be laid out for in a W x H window: the window
 * itself, or more if the window is too small for the interface. */
void liveHudLayoutSize(int W, int H, int& w, int& h);

/* Boxes that show a model: a unit, a building... The caller draws it into a
 * w x h picture with see-through background and hands that back.
 * what: "unit|UNIT_X|", "sel|owner:id|", "building|BUILDING_X|",
 * "improvement|IMPROVEMENT_X|index", "bonus|BONUS_X|index". */
struct ModelBox {
    std::string key, kind, type; int index = -1;
    int w = 0, h = 0;
    float tilt = -20, turn = 30, scale = 1;      /* degrees */
};
std::vector<ModelBox> liveHudModelBoxes(int W, int H);
void liveHudModelPicture(const std::string& key, bgfx::TextureHandle picture);
/* The film the open screen shows. `full`: over the whole window; a click, Esc,
 * Enter or the space bar then ends it. The caller plays it, hands its picture
 * over each frame and reports the end with liveHudFilmOver()'s action. */
struct FilmBox { int serial = 0; std::string file; bool full = false; };
bool liveHudFilm(FilmBox& film);
void liveHudFilmPicture(bgfx::TextureHandle picture, float aspect);
std::string liveHudFilmOver(int serial);
bool liveHudFilmEnded(int serial);
/* The program and sampler that models are drawn with. */
void liveHudModelProgram(bgfx::ProgramHandle prog, bgfx::UniformHandle sampler);

/* Inside an ImGui frame. mx,my: the mouse. */
void liveHudRender(int W, int H, float mx, float my);
/* Takes the newest picture from the host without drawing it. */
void liveHudAdopt();
/* The number of the player at the screen; -1 before the host has said. */
int liveHudMe();

/* True if the interface takes a click at this point. `action` is what to send
 * to modhost, "minimap\t<u>\t<v>" to move the camera, or empty. */
bool liveHudClick(float mx, float my, std::string& action);

/* A pop-up window is open. It takes every click and the wheel until answered. */
bool liveHudPopup();
bool liveHudPopupClick(float mx, float my, bool left, std::string& action);
/* The last answered click left the pop-up open: a check box, a slider. */
bool liveHudPopupKept();
/* Enter or Esc: closes one that only has an OK button. */
bool liveHudPopupKey(bool escape, std::string& action);
/* The player chose "Exit to desktop". */
bool liveHudQuit();
/* A pop-up asks for text: feed it what is typed. Edits: actions to send before
 * the pop-up's answer. */
bool liveHudTyping();
void liveHudType(const char* utf8);
void liveHudBackspace();
/* A key (SDL_Keycode) while text is typed: Backspace, Delete, Ctrl+A marks all of
 * the text, Ctrl+C / Ctrl+X / Ctrl+V. True: the key was the box's. */
bool liveHudEditKey(unsigned key, bool ctrl);
std::vector<std::string> liveHudPopupEdits();
/* True if the wheel belongs to the interface: a pop-up or a list under the mouse. */
bool liveHudWheel(float dy, float mx, float my, std::string& action);

/* One of the mod's full-window screens is open: an advisor, the tech tree. It
 * takes all input. Click: also for the right button; `action` may be empty. */
bool liveHudScreen();
/* For tests: every clickable thing on screen, one a line: "hud|screen|popup <tab> name
 * <tab> x0 <tab> y0 <tab> x1 <tab> y1 <tab> text". */
std::string liveHudHitsText();
bool liveHudScreenPress(float mx, float my, bool left);
bool liveHudScreenClick(float mx, float my, bool left, std::string& action);
/* The advanced start's screen: only its own widgets take the mouse (through the
 * same functions), liveHudScreen() is false. Aim: the plot it wants marked. */
bool liveHudBeside();
bool liveHudAim(int& x, int& y);
/* The route of the move the player aims ("ui aim x y"): x, y, turns for each plot
 * from the first step to the goal; empty when there is none. */
std::vector<int> liveHudPath();
/* Plots the rules mark for the selection. style -1: an area to outline (a ranged unit's reach, a city's
 * work area); else a ring on each plot. plots: x, y pairs. */
struct PlotMarks { int style = -1, layer = 0; uint32_t rgba = 0xffffffffu; std::vector<int> plots; };
std::vector<PlotMarks> liveHudPlotMarks();
/* The strategy layer's lines (issue #20), five numbers each: x1, y1, x2, y2, player. */
std::vector<int> liveHudStrategyLines();
bool liveHudStrategy();        /* the strategy layer shows: names on the map also in the far view */
/* Plots the WorldBuilder outlines: runs of plot numbers (y * width + x). */
struct MapMark { unsigned color; std::vector<std::pair<int, int>> runs; };     /* ABGR; first, how many */
std::vector<MapMark> liveHudMarks();
/* A text box on a screen has the keys. Key: Return or Escape was pressed there.
 * Told: true when what was typed is due to be sent; also when the scroll bar of
 * a list in the main interface was dragged ("ui\tscroll\t<list>\t<lines>"). */
bool liveHudBoxKey(bool enter, std::string& action);
bool liveHudBoxTold(std::string& action);
/* Where the mouse is, for scripts that ask; a few times a second while it moves.
 * buttons: 1 left, 2 right, 4 middle. wheel: turned since the last call. */
bool liveHudMouse(float mx, float my, int buttons, float wheel, float W, float H, double now, std::string& action);
/* Esc: hides it at once; `action` tells modhost. */
void liveHudScreenClose(std::string& action);
/* Arrow keys: scrolls the largest area. */
void liveHudScreenScroll(float dx, float dy);
/* True when the script wants to know what the mouse now rests on; call until false. */
bool liveHudScreenHover(std::string& action);

/* The city screen. */
struct CityPlot { int x, y; bool worked; int yield[3]; };     /* food, production, commerce */
bool liveHudCity(int& x, int& y);
std::vector<CityPlot> liveHudCityPlots();
/* Names on the map; owner -1: a landmark. */
struct MapSign { int x, y, owner; std::string text; };
std::vector<MapSign> liveHudSigns();
/* How the map is shown: the buttons beside the minimap. */
struct MapView {
    enum { Grid = 1, Yields = 2, Resources = 4, Units = 8, Bare = 16 };
    int mask = 0;
    std::map<int, std::string> bonus, unit;      /* index -> button */
    std::string yields;                          /* three characters per plot */
    std::vector<std::vector<std::string>> layer; /* the LAYER... lines, for layer_overlay.cpp */
};
std::shared_ptr<const MapView> liveHudView();
bool liveHudReady();                              /* a game's interface has arrived */
/* A button in a round frame on the map, `size` pixels wide. */
void liveHudDrawMapIcon(const std::string& picture, float cx, float cy, float size, unsigned frame);
/* Interface text with its icons, px pixels high: its width, and drawing it
 * around a window position. */
float liveHudTextWidth(const std::string& text, float px);
void  liveHudDrawText(const std::string& text, float cx, float cy, float px);
/* Clicks the screen's own next / previous city button. */
bool liveHudCityStep(int dir, std::string& action);
/* What a plot yields, centred on a window position; `size` is a plot's width. */
void liveHudDrawYield(const CityPlot& p, float sx, float sy, float size);
/* True once for each time the game asks to show a place. */
bool liveHudLook(int& x, int& y);
/* The game asks for the far view (the original's globe view) or to leave it: the
 * FARVIEW line. Once for each request it changes the camera's distance: up to
 * `farAt`, where the far view begins, or back to where it was before (`usual` if
 * the player went up with the wheel). True when it changed the distance. */
bool liveHudFarView(float& distance, float farAt, float usual);
/* Degrees a script has turned the view about the upright axis (CyCamera.SetBaseTurn,
 * the TURN line); 0 = from the south, as the camera stands. Not used by the camera yet. */
float liveHudBaseTurn();
/* The game says the world is round (somebody sailed round it, or the team centres its map). */
bool liveHudWorldRound();

/* Help texts. Hover: true if the interface is under the mouse; `key` is the
 * request for its help, or empty. Help: call every frame with the key (or one
 * for the map); true when `action` is due to be sent. */
bool liveHudHover(float mx, float my, std::string& key);
bool liveHudHelp(const std::string& key, double now, std::string& action);

/* The selection, which modhost owns. */
bool liveHudIsSelected(int owner, int unitId);
bool liveHudHasSelection();
/* First selected unit; false if none. */
bool liveHudHead(int& owner, int& unitId);
/* InterfaceModeTypes; 0 = plain selection, others wait for a target plot. */
int  liveHudMode();
/* The mod's script handles all of its interface's input: also what the mouse
 * is over, and the right button. */
bool liveHudScripted();

/* Sylfaen, any size; ImGui's default font if the mod's file is missing. */
ImFont* interfaceFont();

} // namespace cv4engine
