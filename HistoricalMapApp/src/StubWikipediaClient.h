#pragma once

#include "WikipediaClient.h"

namespace HistoricalMap {

	// Offline stub: returns canned summaries after a simulated 500ms delay.
	// Useful for:
	//   - exercising the async / UI flow with no network dependency
	//   - demos without internet
	//   - unit tests
	//
	// Swap with HttpsWikipediaClient (cpp-httplib + OpenSSL) for real fetches.
	class StubWikipediaClient : public WikipediaClient
	{
	public:
		void FetchSummaryAsync(const std::string& title, Callback callback) override;
	};

} // namespace HistoricalMap
