#pragma once

// SessionState — persist the viewer's "where am I" between runs.
//
// Tiny snapshot: current year, playback flags, camera, and the name of the
// last-selected civilization (if any). Stored as YAML at a fixed path so
// you can hand-edit it. No yaml-cpp dependency leak — the load/save
// functions are in the .cpp.

#include <string>
#include <vector>

namespace HistoricalMap {

	struct SessionState
	{
		int   Year         = 1500;
		bool  Playing      = false;
		bool  Loop         = true;
		float PlaySpeed    = 25.0f;
		bool  ShowOverlays = true;

		// Camera (orthographic).
		float CameraX      = 0.0f;
		float CameraY      = 0.0f;
		float CameraZoom   = 100.0f;

		// Empty == nothing selected.
		std::string SelectedCivName;

		// M24 profile state.
		std::string              ProfileName;
		std::vector<std::string> Favorites;

		// M41: UI language (0 = English, 1 = Chinese).
		int LanguageIdx = 0;

		// M54: dock info windows to fixed on-screen slots.
		bool AnchorWindows = true;

		// M67: auto-fetch world-polity descriptions from Wikipedia in the
		// background. Off = use only what's already cached on disk (no network,
		// no HTTP 429). Persisted so the user's choice sticks.
		bool AutoEnrich = true;

		// M70: window display mode. 0 = borderless fullscreen, 1 = maximized
		// (with title bar), 2 = small window.
		int DisplayMode = 0;

		// M105: the search bar's "Save to disk" tick. Persisted so a user who
		// wants every searched result written to the ingest layer keeps that
		// behaviour across runs without re-ticking it.
		bool SearchAutoSave = false;

		// M111: auto-run the relationship analysis on every search. On by
		// default — pressing Enter builds the graph around the query.
		bool AutoAnalyze = true;
	};

	// Returns true on success. Missing file is treated as "no saved session"
	// (function returns false but doesn't log loudly).
	bool LoadSession(const std::string& path, SessionState& out);

	// Best-effort write. Errors are logged via HZ_WARN.
	bool SaveSession(const std::string& path, const SessionState& in);

} // namespace HistoricalMap
