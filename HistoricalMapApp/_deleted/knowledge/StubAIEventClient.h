#pragma once

#include "AIEventClient.h"

namespace HistoricalMap {

	// Offline stub: returns canned narrative event bullets per civilization.
	// The bullets are chosen to bracket the requested year (slightly before
	// and slightly after) so the response reads like a quick AI briefing.
	class StubAIEventClient : public AIEventClient
	{
	public:
		void FetchAsync(const AIEventQuery& query, Callback callback) override;
	};

} // namespace HistoricalMap
