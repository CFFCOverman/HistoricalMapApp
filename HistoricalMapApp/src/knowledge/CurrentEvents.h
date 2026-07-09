#pragma once

// CurrentEvents (M74) — the "today on the globe" pipeline source.
//
// Data comes from Wikipedia's Current Events portal (live, neutral, CC-BY-SA):
// each day is a subpage "Portal:Current events/YYYY Month D". We fetch the last
// few days' plaintext, hand it to the LLM to STRUCTURE (not invent) into the
// same event schema AiEventGen uses (so ParseGenEvents parses the reply), then
// place them on the globe at the timeline's present-day end.

#include <string>

namespace HistoricalMap {

	// Action-API path on en.wikipedia.org that returns plaintext extracts of the
	// last `days` Current Events portal subpages (dates from the system clock,
	// UTC). Fetch with HttpsGet(L"en.wikipedia.org", ...).
	std::string BuildCurrentEventsPath(int days);

	// The current UTC year (for tagging events + extending the timeline).
	int CurrentUtcYear();

	// Structuring prompts. The reply must be the AiEventGen JSON schema
	// (name/year/kind/place/lat/lon/summary); `summary` should add a brief
	// historical-context clause. `zh` switches the summary language.
	std::string CurrentEventsSystemPrompt(bool zh);
	std::string CurrentEventsUserPrompt(const std::string& portalText, int year);

	// Concatenate every "extract" field in the action-API JSON reply into one
	// plaintext blob (skips missing pages). Returns "" if none found.
	std::string ConcatExtracts(const std::string& apiJson);

} // namespace HistoricalMap
