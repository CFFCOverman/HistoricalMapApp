#pragma once

// AiCountryFacts (M86) — prompt building + parsing for AI-generated, categorized
// present-day facts about a country (geography / politics / culture / economy /
// history). Transport is the shared LlmAskClient (its AskAsync disk-caches by
// prompt, so repeats are instant + offline). The model is asked for a simple
// line format "CATEGORY | fact", which is far more robust to parse than JSON.

#include <string>
#include <vector>

namespace HistoricalMap {

	struct CountryFact
	{
		std::string Category;   // Geography / Politics / Culture / Economy / History / Other
		std::string Text;
	};

	// Strict, grounded system prompt. `zh` → reply in Simplified Chinese.
	std::string CountryFactsSystemPrompt(bool zh);

	// User prompt: asks for categorized facts about `country`, grounded on the
	// `known` baseline (the static facts we already hold, passed as text).
	std::string CountryFactsUserPrompt(const std::string& country, const std::string& known);

	// Parse "CATEGORY | fact" lines (tolerant of fences / blank lines / prose).
	// Unknown categories fall under "Other". Never throws.
	std::vector<CountryFact> ParseCountryFacts(const std::string& reply);

} // namespace HistoricalMap
