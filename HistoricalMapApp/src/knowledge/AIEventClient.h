#pragma once

// AIEventClient — async "tell me more about what happened here, then" call.
//
// Parallel to WikipediaClient. The stub is a static lookup table keyed by
// civ name; the production swap (sketched in the README) sends a structured
// prompt to an LLM endpoint and parses the response.
//
// Threading contract is identical to WikipediaClient: FetchAsync returns
// immediately; the callback runs on the main thread.

#include <string>
#include <vector>
#include <functional>

namespace HistoricalMap {

	struct AIEventBullet
	{
		int         Year = 0;       // 0 if the AI was vague
		std::string Text;
	};

	struct AIEventResponse
	{
		bool                       Ok = false;
		std::string                Summary;     // 1–2 sentence framing
		std::vector<AIEventBullet> Events;
		std::string                Error;
	};

	struct AIEventQuery
	{
		std::string CivName;        // e.g. "Roman Empire"
		int         Year = 0;       // current slider position
		float       Latitude  = 0;  // click point (informational)
		float       Longitude = 0;
	};

	class AIEventClient
	{
	public:
		virtual ~AIEventClient() = default;

		using Callback = std::function<void(AIEventResponse)>;
		virtual void FetchAsync(const AIEventQuery& query, Callback callback) = 0;
	};

} // namespace HistoricalMap
