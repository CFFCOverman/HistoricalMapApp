#pragma once

// HttpsWikipediaClient — live summaries from the Wikipedia REST API:
//   GET https://en.wikipedia.org/api/rest_v1/page/summary/<title>
//
// Windows implementation uses WinHTTP (ships with the OS — no vendored TLS
// stack needed). On other platforms FetchSummaryAsync reports an error;
// keep the StubWikipediaClient there.
//
// Same threading contract as the stub: FetchSummaryAsync returns
// immediately; the callback fires on the main thread via
// Application::SubmitToMainThread, with the caller's token logic handling
// stale results.

#include "WikipediaClient.h"

namespace HistoricalMap {

	class HttpsWikipediaClient : public WikipediaClient
	{
	public:
		void FetchSummaryAsync(const std::string& title, Callback callback) override;

		// Full plaintext article for the in-app Reader. Resolves `query`
		// through Wikipedia search (action API, generator=search), so native
		// scripts and loose terms both work.
		void FetchArticleAsync(const std::string& query, ArticleCallback callback) override;
	};

} // namespace HistoricalMap
