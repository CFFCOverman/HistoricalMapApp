#pragma once

// DataLocalization — Chinese (or any language) for the DATA content:
// event names/descriptions, civilization names/summaries, city
// names/descriptions. Complements Localization.h, which covers UI chrome.
//
// The table lives in assets/data/lang_zh.json — a flat JSON object of
// { "English string": "中文字符串" } keyed on the EXACT strings in the
// geojson files. Regenerate/extend it alongside the data; the code never
// changes. LD() falls back to the input when no translation exists, so
// partially translated data degrades gracefully.
//
// Adding another language later: load a different table per language in
// DataLocalization::Load and switch on GetLanguage() — same pattern.

#include <string>

namespace HistoricalMap {

	namespace DataLocalization
	{
		// Load (or reload) the translation table. Call once at startup.
		bool Load(const std::string& path);
	}

	// Localize a data string for the current UI language. Returns the input
	// unchanged in English mode or when no translation is known. The
	// returned reference is stable (table storage or the caller's string).
	const std::string& LD(const std::string& english);

} // namespace HistoricalMap
