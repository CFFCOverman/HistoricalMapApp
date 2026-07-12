#pragma once

// AiPersonGen (M73) — prompt building + parsing for AI-generated people,
// mirroring AiEventGen. Transport is the shared LlmAskClient; validation and
// placement against the region data happen in the layer.

#include <string>
#include <vector>

namespace HistoricalMap {

	struct GenPerson
	{
		std::string Name;
		std::string AltName;    // native-script / other name, may be empty
		std::string Role;       // short descriptor, e.g. "Roman general"
		std::string Summary;    // one factual sentence
		std::string Place;      // birthplace name (reference)
		int         BirthYear = 0;
		int         DeathYear = 0;
		float       Lat = 0.0f;
		float       Lon = 0.0f;
		bool        HasCoords = false;
	};

	std::string PersonGenSystemPrompt(bool zh);

	std::string PersonGenUserPrompt(const std::string& civ, int firstYear, int lastYear,
	                                float centerLat, float centerLon, int count,
	                                const std::vector<std::string>& existingNames);

	// Tolerant parse (code fences / prose allowed). Never throws.
	std::vector<GenPerson> ParseGenPersons(const std::string& reply);

} // namespace HistoricalMap
