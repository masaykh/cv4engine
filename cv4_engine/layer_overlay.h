/* layer_overlay.h - what the chosen layer of the far view (the original's globe
 * layers: units, resources, culture, trade, religion) paints on the map.
 * SPDX-License-Identifier: Apache-2.0
 *
 * The game's DLL says it (CvPlayer::getGlobeLayerColors): a colour for each plot
 * and signs standing on plots. The host sends both among the interface's lines
 * about the map (cv4_ipc.h, "LAYER"); live_hud keeps them (MapView::layer). */
#pragma once

#include <functional>
#include <string>

namespace cv4engine {

/* The plots' colours, laid over the ground. Only the far view has them. Call
 * before the names and bars on the map are drawn: they stay on top.
 * viewProj: this frame's view * projection; the map's plots are one unit wide
 * and its middle is at 0, 0; ground(x, z) is the height there. */
void layerOverlayTint(const float viewProj[16], float W, float H, int mapW, int mapH, bool farView,
                      const std::function<float(float, float)>& ground);

/* The signs: a round picture with a tail to its plot, as the original's plot
 * indicators (Art/Interface/PlotPicker). In both views. */
void layerOverlaySigns(const float viewProj[16], float W, float H, int mapW, int mapH, bool farView,
                       const std::function<float(float, float)>& ground);

/* The request for the help of what the mouse rests on: `other` unless it is on
 * one of the signs drawn last. */
std::string layerOverlayHelp(float mx, float my, const std::string& other);

} /* namespace cv4engine */
