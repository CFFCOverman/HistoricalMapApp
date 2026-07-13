#pragma once

// WikipediaClient — async fetch of an article summary by title.
//
// V4 ships a `StubWikipediaClient` that returns canned text after a small
// delay so the async / UI flow works out of the box without an HTTPS stack.
// When you're ready to go live, drop in `HttpsWikipediaClient`
// (see README "Roadmap → Live info on click") — same interface, no layer
// changes needed.
//
// Threading contract:
//   - FetchSummaryAsync returns immediately.
//   - The callback is invoked on the MAIN THREAD via
//     Hazel::Application::SubmitToMainThread(...). UI code can therefore
//     touch ImGui state from inside the callback safely.

#include <string>
#include <functional>

namespace HistoricalMap {

	struct WikipediaSummary
	{
		bool        Ok      = false;
		std::string Title;       // human-readable title
		std::string Extract;     // short text summary
		std::string PageUrl;     // canonical https://en.wikipedia.org/wiki/<title>
		std::string Error;       // populated when Ok == false
		// Geo coordinates from the REST summary "coordinates" block, when the
		// article carries them (many events/places do; abstract concepts don't).
		bool        HasCoords = false;
		float       Lat       = 0.0f;
		float       Lon       = 0.0f;
	};

	// Full-article plaintext for the in-app Reader window. `Query` is
	// resolved through Wikipedia's search, so any term works ("秦始皇",
	// "Fall of Constantinople", a keyword chip, ...).
	struct WikipediaArticle
	{
		bool        Ok = false;
		std::string Title;
		std::string Text;        // full plaintext extract (possibly long)
		std::string Error;
	};

	// Extract the article slug from "https://en.wikipedia.org/wiki/<slug>".
	// Returns empty if no /wiki/ segment is found.
	std::string ExtractWikipediaTitle(const std::string& url);

	class WikipediaClient
	{
	public:
		virtual ~WikipediaClient() = default;

		using Callback = std::function<void(WikipediaSummary)>;
		using ArticleCallback = std::function<void(WikipediaArticle)>;

		// Async fetch. Returns immediately; callback is invoked on the main
		// thread when the request completes (success or failure).
		virtual void FetchSummaryAsync(const std::string& title, Callback callback) = 0;

		// Full-article fetch for the in-app Reader. Default implementation
		// reports "not supported" so stub clients keep working unchanged;
		// HttpsWikipediaClient overrides it on Windows.
		virtual void FetchArticleAsync(const std::string& query, ArticleCallback callback)
		{
			WikipediaArticle r;
			r.Ok    = false;
			r.Error = "In-app article fetch is not supported by this client.";
			callback(std::move(r));
		}
	};

} // namespace HistoricalMap
