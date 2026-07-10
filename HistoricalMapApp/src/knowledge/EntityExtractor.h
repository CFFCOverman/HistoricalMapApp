#pragma once

// EntityExtractor (M103) — turn a Wikipedia article into placeable entities.
//
// Reading "China–United States trade war" you can see the structure with your
// eyes: Trump is a person, China and the United States are countries, Section
// 301 is a policy, the tariff rounds are events. The app should see it too.
//
// The naive route is to hand the article to an LLM and ask for JSON with
// coordinates. Don't. Models are fluent about places and unreliable about
// numbers — you get Beijing at 39.9N, 116.4E one run and 40.2N, 116.1E the
// next, and a plausible-looking coordinate for a treaty that was signed in a
// room the model has never heard of. Every point on this globe has to be real.
//
// So the work is split along the seam of what each system is actually good at:
//
//   LLM      → "which entities in this article matter, and what is each one?"
//              A judgement call about salience. No facts requested.
//   Wikidata → "what is Q22686? where is it? when?"
//              P31 (instance of) gives the type from an ontology instead of a
//              string heuristic; P625 gives the real coordinate; P571/P569/P580
//              give the real date.
//
// The model never supplies a number, so it cannot fabricate one. If Wikidata
// has no coordinate for an entity, the entity comes back without one and stays
// un-persistable — which is correct, not a failure.
//
// Pipeline (one worker thread):
//   1. LLM: article text → [{title, role}]                     (salience)
//   2. Wikipedia: titles → QIDs via pageprops.wikibase_item     (identity)
//   3. Wikidata: QID → P31 / P625 / P571|P569|P580 + description(facts)
//   4. emit SearchHit, provider "ai+wikidata"
//
// Results flow into the same SearchHit list the search channels produce, so
// they inherit Read / Compare / Save-to-disk and land in the ingest layer with
// verified:false — visible, editable, revocable.

#include "AiConfig.h"
#include "SearchHub.h"   // SearchHit, HitKind
#include "Http.h"        // HttpAbortSlot

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace HistoricalMap {

	class LlmAskClient;   // fwd

	struct ExtractResult
	{
		bool        Ok = false;
		std::string Error;
		std::string Article;              // the source article title
		std::vector<SearchHit> Hits;
	};

	class EntityExtractor
	{
	public:
		explicit EntityExtractor(AiConfig cfg);
		~EntityExtractor();

		// Needs the LLM for step 1. Wikidata itself needs no credentials.
		bool Available() const;
		bool Running() const { return m_Running.load(); }

		using Callback = std::function<void(ExtractResult)>;

		// Runs the pipeline off-thread; `cb` fires on the MAIN thread.
		void ExtractAsync(std::string articleTitle, std::string articleText, Callback cb);

		// M104: the SAME grounding pass, applied to hits that already exist —
		// i.e. anything the Web or AI search channels returned. No LLM involved,
		// so this works with no API key at all. `cb` fires on the MAIN thread.
		using GroundCallback = std::function<void(std::vector<SearchHit>)>;
		void GroundAsync(std::vector<SearchHit> hits, GroundCallback cb);

		// Abort in-flight work and join. UI-safe.
		void Stop();

	private:
		void RunWorker(std::string title, std::string text, Callback cb);
		void RunGroundWorker(std::vector<SearchHit> hits, GroundCallback cb);

		AiConfig                      m_Cfg;
		std::unique_ptr<LlmAskClient> m_Llm;
		std::thread                   m_Thread;
		std::atomic<bool>             m_Cancel{ false };
		std::atomic<bool>             m_Running{ false };
		HttpAbortSlot                 m_Http{ nullptr };
	};

	// Ground a batch of hits in place: resolve each title to a Wikidata item and
	// overwrite Kind / coordinates / year with what the ontology actually says.
	// A model's invented coordinates are DISCARDED, not merely overridden — if
	// Wikidata has no P625 for the entity, the hit comes back with no location.
	// Blocking; call from a worker thread. Returns how many were grounded.
	int GroundHits(std::vector<SearchHit>& hits, HttpAbortSlot* abort);

	// Map a Wikidata "instance of" (P31) QID onto our entity kinds. Unknown
	// classes fall back to Article, which is honest: we don't know what it is,
	// so we won't place it. Exposed for testing.
	HitKind KindFromInstanceOf(const std::string& qid);

	// Parse a Wikidata time literal ("+1919-06-28T00:00:00Z", "-0550-01-01...")
	// into an astronomical year. Returns INT_MIN when unparseable. Exposed for
	// testing — the leading sign and the zero-padding are both easy to get wrong.
	int ParseWikidataYear(const std::string& timeLiteral);

} // namespace HistoricalMap
