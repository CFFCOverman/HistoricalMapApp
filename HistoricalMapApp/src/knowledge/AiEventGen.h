#pragma once

// AiEventGen (M72) — prompt building + robust parsing for AI-generated
// structured events. The transport is the shared LlmAskClient; this file only
// (a) builds a strict "JSON only" prompt grounded on a civilization's real
// span + territory, and (b) parses the model's reply back into candidate
// events. Validation/placement against the region data happens in the layer
// (which owns the RegionDatabase bounding boxes).

#include <string>
#include <vector>

namespace HistoricalMap {

	// One event as proposed by the model (pre-validation).
	struct GenEvent
	{
		std::string Name;
		std::string Summary;
		std::string Place;        // place name the model named (for reference)
		std::string Kind;         // M73: event / invention / work / monument / ...
		int         Year = 0;
		float       Lat  = 0.0f;
		float       Lon  = 0.0f;
		bool        HasCoords = false;
	};

	// System prompt: strict JSON-only historian. `zh` switches the summary
	// language to Simplified Chinese.
	std::string EventGenSystemPrompt(bool zh);

	// User prompt: asks for up to `count` key events for `civ` within its span,
	// grounded near (centerLat, centerLon), avoiding names already present.
	std::string EventGenUserPrompt(const std::string& civ, int firstYear, int lastYear,
	                               float centerLat, float centerLon, int count,
	                               const std::vector<std::string>& existingNames);

	// Parse the model reply (tolerant of ```json fences / surrounding prose)
	// into candidate events. Never throws; returns {} on garbage.
	std::vector<GenEvent> ParseGenEvents(const std::string& reply);

} // namespace HistoricalMap
