#pragma once

// SearchHub (M100) — the third data channel.
//
// The app has always had two sources of truth:
//   1. LOCAL — the curated .geojson files on disk. Fast, offline, hand-checked.
//   2. AI    — the LLM, which writes plausible prose but invents coordinates.
//
// This adds a third: LIVE SEARCH. We hit Wikipedia (and optionally Google) at
// query time, pull back real articles, and run them through the same pipeline
// every other entity goes through — classify into city/event/person/region,
// extract a year, extract coordinates — so a search result can be placed on the
// globe and, if the user wants, written to disk like any other record.
//
// The three channels are a BITMASK, not an enum: Local is on by default and the
// user may tick AI and Web alongside it. Results from all selected channels land
// in one list, each tagged with the channel that produced it.
//
// Provenance is never lost. Every hit carries the channel and (for Web) the
// source URL, so a user reading the Information window can always tell whether
// they're looking at hand-curated data, a Wikipedia extract, or a model's guess.
//
// Threading contract (same as WorldEnrichment / LlmAskClient):
//   - QueryAsync() returns immediately and runs one worker thread.
//   - The callback fires on the MAIN thread via Application::SubmitToMainThread,
//     so it may touch ImGui and the databases directly.
//   - A new QueryAsync aborts the previous one; Stop() aborts and joins.

#include "AiConfig.h"
#include "Http.h"   // HttpAbortSlot

#include <atomic>
#include <climits>   // INT_MIN — "year unknown"
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace HistoricalMap {

	class LlmAskClient;   // fwd

	// Which pipeline produced a hit. Bitmask — combine with `|`.
	enum SearchChannel : int
	{
		Channel_Local = 1 << 0,   // the on-disk databases (always available)
		Channel_Web   = 1 << 1,   // Wikipedia, optionally Google CSE
		Channel_Ai    = 1 << 2,   // the LLM
	};

	// What kind of entity a hit turned out to be. Drives the icon, the colour,
	// the fields the Information window shows, and which ingest file it lands
	// in when persisted.
	enum class HitKind
	{
		Article,   // couldn't classify — show as prose, don't persist
		City,
		Event,
		Person,
		Region,    // empire / dynasty / historical polity (needs a polygon)
		Country,   // modern sovereign state (needs a polygon)
		Policy,    // treaty, act, edict, doctrine, constitution — an event with no battle
		Organization, // M143: company / church / league / guild / university —
		              // an actor with a lifespan at a place. Rides the Person
		              // category (point + founded/dissolved span); persistable.
	};

	const char* HitKindName(HitKind k);

	struct SearchHit
	{
		int         Channel = Channel_Web;   // one of SearchChannel
		HitKind     Kind    = HitKind::Article;
		std::string Title;
		std::string Snippet;     // plain-text intro / snippet
		std::string Url;         // canonical source (Wikipedia / Google link)
		std::string Provider;    // "wikipedia" | "google" | "ai"

		int   Year = INT_MIN;    // INT_MIN → unknown
		float Lat  = 0.0f;
		float Lon  = 0.0f;
		bool  HasCoords = false;

		bool  Saved    = false;   // already present in an ingest file
		// M104: this hit has been through the Wikidata grounding pass — its Kind
		// came from P31, its coordinates from P625, its year from P571/P569/P580.
		// Nothing about a grounded hit was guessed by a heuristic or a model.
		bool  Grounded = false;

		// Did an AI produce this row?
		bool FromAi() const { return (Channel & Channel_Ai) != 0; }

		// Only records we can classify AND place are worth writing to disk.
		//
		// Region/Country are excluded: a polity is a polygon, and neither
		// Wikipedia's single coordinate nor the model can supply one — we will
		// not fabricate a border.
		//
		// AI rows are excluded until grounded. A model's coordinates are fluent
		// fiction: it will happily place a treaty at a plausible-looking lat/lon
		// it has never seen. Wikipedia's own `prop=coordinates` is real data, so
		// web rows may persist as-is; a model's are not, so they may not.
		bool Persistable() const
		{
			if (Title.empty() || !HasCoords) return false;
			if (FromAi() && !Grounded) return false;
			switch (Kind)
			{
				case HitKind::City:
				case HitKind::Event:
				case HitKind::Person:
				case HitKind::Policy:
				case HitKind::Organization:   // M143: stored as a people-kind
					return true;
				default:
					return false;   // Article / Region / Country
			}
		}

		// Why can't this be saved? Shown in the UI so a missing Save button
		// never reads as a bug.
		const char* UnpersistableReason() const
		{
			if (Title.empty())              return "no title";
			if (FromAi() && !Grounded)      return "AI row - needs grounding";
			if (!HasCoords)                 return "no coordinates";
			if (Kind == HitKind::Article)   return "unclassified - reading link only";
			if (IsPolity())                 return "polities need borders, not a point";
			return "";
		}

		// True when the hit describes a polity we can show but not store.
		bool IsPolity() const { return Kind == HitKind::Region || Kind == HitKind::Country; }
	};

	struct SearchResults
	{
		bool        Ok = false;
		std::string Error;               // transport / config failure
		std::string WebError;            // per-channel, so one can fail alone
		std::string AiError;
		std::vector<SearchHit> Hits;
	};

	class SearchHub
	{
	public:
		explicit SearchHub(AiConfig cfg);
		~SearchHub();

		// Wikipedia needs no credentials, so Web is always available.
		static bool WebAvailable() { return true; }

		// Google Custom Search needs both a key and a search-engine id (cx).
		bool GoogleAvailable() const
		{
			return !m_Cfg.GoogleApiKey.empty() && !m_Cfg.GoogleCx.empty();
		}
		bool AiAvailable() const { return m_Cfg.Ok(); }

		bool Running() const { return m_Running.load(); }

		using Callback = std::function<void(SearchResults)>;

		// Fire a query across the selected channels. `channels` is a bitmask;
		// Channel_Local is ignored here (the layer resolves it synchronously from
		// its own databases). `useGoogle` widens the Web channel beyond Wikipedia.
		void QueryAsync(const std::string& query, int channels, bool useGoogle, Callback cb);

		// Abort any in-flight request and join the worker. UI-safe.
		void Stop();

	private:
		void RunWorker(std::string query, int channels, bool useGoogle, Callback cb);

		AiConfig                      m_Cfg;
		std::unique_ptr<LlmAskClient> m_Llm;
		std::thread                   m_Thread;
		std::atomic<bool>             m_Cancel{ false };
		std::atomic<bool>             m_Running{ false };
		HttpAbortSlot                 m_Http{ nullptr };
	};

	// ---- exposed for the ingest layer + unit-testable heuristics -------------

	// Classify a Wikipedia extract into one of our entity kinds. Conservative:
	// returns Article when the text doesn't clearly say what the subject is.
	HitKind ClassifyExtract(const std::string& title, const std::string& extract);

	// Pull a representative year out of free text ("in 1453", "(1809–1882)",
	// "founded in 753 BC"). Returns INT_MIN when nothing convincing is found.
	int GuessYear(const std::string& text);

} // namespace HistoricalMap
