#pragma once

// Localization — English / 中文 for the UI chrome.
//
// Usage: wrap any user-visible ImGui string literal in T(...):
//     ImGui::Button(T("Add to comparison"));
//     ImGui::Begin(T("Controls"));           // window identity preserved
//
// Rules:
//  - T() is a lookup keyed on the ENGLISH string. Unknown strings pass
//    through unchanged, so untranslated corners degrade gracefully.
//  - "##id" suffixes are split off before lookup and re-appended, so
//    "Read here##ev" translates via the "Read here" entry.
//  - Window titles map to "中文标题###SameId" so ImGui window identity
//    (position, size, ini) survives a language switch.
//  - Data content (event/person descriptions from the geojson files)
//    stays in its source language — translate the data, not the code.
//
// The returned pointer is valid until the same ring slot is reused (8
// slots), which comfortably outlives any single ImGui call.

#include <string>

namespace HistoricalMap {

	enum class Language { English = 0, Chinese = 1 };

	Language GetLanguage();
	void     SetLanguage(Language lang);

	const char* T(const char* english);

	// Wikipedia language subdomain for the current UI language ("en"/"zh").
	// The Reader, summary fetch, and browser links all follow it, so
	// switching the UI language switches the article source too.
	const char* WikiLang();

} // namespace HistoricalMap
