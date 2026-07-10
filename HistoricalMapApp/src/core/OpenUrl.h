#pragma once

// Cross-platform "open this URL in the user's default browser". Fire-and-
// forget. Used for the Google Maps / Street View / Wikipedia buttons since
// this Hazel app doesn't embed a webview.
//
// Windows uses `start "" "<url>"` via cmd, macOS uses `open`, Linux uses
// `xdg-open`. None of these block.

#include <string>
#include <cstdlib>
#include <cstdio>

#include "Localization.h"   // WikiLang() — links follow the UI language

namespace HistoricalMap {

	inline void OpenUrl(const std::string& url)
	{
		if (url.empty()) return;
#if defined(_WIN32)
		// The empty "" is the window title parameter that `start` expects.
		std::string cmd = "start \"\" \"" + url + "\"";
		std::system(cmd.c_str());
#elif defined(__APPLE__)
		std::string cmd = "open \"" + url + "\"";
		std::system(cmd.c_str());
#else
		std::string cmd = "xdg-open \"" + url + "\" >/dev/null 2>&1 &";
		std::system(cmd.c_str());
#endif
	}

	// M125: one-click local-AI provisioning. Opens a PowerShell window running
	// tools/setup_local_ai.ps1 — winget install (silent), falling back to the
	// bundled tools/AI models/OllamaSetup.exe, then starts the service and
	// pulls the default model. Fire-and-forget; the window stays open so the
	// user can watch progress (model pulls take a while).
	inline void RunLocalAiSetup()
	{
#if defined(_WIN32)
		std::system("start \"Local AI setup\" powershell -NoProfile "
		            "-ExecutionPolicy Bypass -File \"tools\\setup_local_ai.ps1\"");
#endif
	}

	// Google Maps URL centered on a point (default view).
	inline std::string GoogleMapsUrl(float lat, float lon)
	{
		char buf[128];
		std::snprintf(buf, sizeof(buf),
			"https://www.google.com/maps?q=%.5f,%.5f", lat, lon);
		return buf;
	}

	// Google Maps Street View — official Maps URLs API pano action.
	inline std::string StreetViewUrl(float lat, float lon)
	{
		char buf[192];
		std::snprintf(buf, sizeof(buf),
			"https://www.google.com/maps/@?api=1&map_action=pano&viewpoint=%.5f,%.5f",
			lat, lon);
		return buf;
	}

	// Wikipedia article by slug (with underscores), on the wiki matching the
	// current UI language. If input is a full URL, return it unchanged.
	inline std::string WikipediaSearchUrl(const std::string& term)
	{
		if (term.rfind("http", 0) == 0) return term;
		std::string t;
		t.reserve(term.size());
		for (char c : term) t.push_back(c == ' ' ? '_' : c);
		return "https://" + std::string(WikiLang()) + ".wikipedia.org/wiki/" + t;
	}

} // namespace HistoricalMap
