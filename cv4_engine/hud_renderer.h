// hud_renderer.h — draws the mod's full-window screens (advisors, tech tree...).
//
// modhost runs the screen's own Python and writes its widgets to cv4_screen.tsv,
// which is drawn here over the world, scaled to fit. The main interface is in
// live_hud.h.
#pragma once

namespace cv4engine {

// Draw the open screen, if any. Inside an ImGui frame, in the IN_GAME state.
void renderHud(float W, float H);

// While a screen is open every click belongs to it: returns true and fills `out`
// with "screen\t<name>\t<wtype>\t<data1>\t<data2>", "hud_close" or "hud_noop".
bool hudClick(float W, float H, float mx, float my, char* out, int outsz);

// A sub-screen overlay (advisor, etc.) is currently shown.
bool hudScreenActive();
// Dismiss the sub-screen overlay (Escape).
void hudCloseScreen();

} // namespace cv4engine
