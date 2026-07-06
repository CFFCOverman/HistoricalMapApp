#pragma once

// LoadingScreen (M69) — full-screen antique-cartography splash shown while the
// app provisions its world data. Recreated natively with ImGui draw lists from
// the "Loading Screen" design (parchment ground, animated compass rose, a
// Cinzel-style title, and a ticked progress bar with a diamond marker).
//
// Pure view: the caller owns timing, the progress value, and the fade. Call
// once per frame from OnImGuiRender while the screen is active; it opens its
// own top-most, input-blocking full-screen window.

#include <string>

namespace HistoricalMap {

	// timeSec  : seconds since the screen appeared (drives the animations).
	// progress : 0..1 completion (drives the bar + phrase + percent).
	// alpha    : 1 = opaque, 0 = fully faded out (drives dismissal).
	void DrawLoadingScreen(float timeSec, float progress, float alpha,
	                       const std::string& appName, const std::string& tagline);

} // namespace HistoricalMap
