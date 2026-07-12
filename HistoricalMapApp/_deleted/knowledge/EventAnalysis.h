#pragma once

// EventAnalysis (M106) — the current-affairs analysis loop.
//
// The app's ultimate purpose: pick one affair (a war, a trade dispute, an
// election, a treaty — current or historical) and see it two ways at once:
//
//   HORIZONTAL — every country meaningfully involved TODAY, with the model's
//                judgement of how strongly (0..1) and in what role, plus the
//                key people and the related events/policies. Drawn on the
//                globe as arcs from the affair's epicentre to each country.
//
//   VERTICAL   — for each involved country, the historical cause-and-effect
//                chain that led it INTO the affair (e.g. Russia→Ukraine:
//                Kievan Rus' → Soviet Union → 1991 dissolution → 2014 Crimea
//                → today), each step a real Wikipedia-documented event.
//
// THE LOOP: every node either pass produces is a SearchHit that has been
// through the same Wikidata grounding funnel as a search result (M104). So a
// node can be saved to the ingest layer, compared, read, and — crucially —
// fed back in as the topic of ANOTHER analysis. Analysis produces data; data
// feeds the next analysis. With "Save to disk" ticked the knowledge graph on
// disk grows with every question you ask.
//
// Division of labour (same contract as EntityExtractor, M103):
//   LLM      → judgement only: WHO is involved, HOW strongly, WHAT chain of
//              causes. It never supplies a coordinate or a date.
//   Wikidata → every fact: P31 type, P625 coordinate, P571/P569/P580/P585 date.
//   Wikipedia→ the article text the model must base its judgement on (RAG:
//              no article, no analysis — the model may not free-associate).
//
// Threading contract (same as SearchHub / EntityExtractor):
//   - AnalyzeAsync / ChainAsync return immediately; ONE worker at a time
//     (a new call aborts and joins the previous one).
//   - Callbacks fire on the MAIN thread via Application::SubmitToMainThread.
//   - Stop() aborts in-flight HTTP and joins; UI- and shutdown-safe.

#include "AiConfig.h"
#include "SearchHub.h"       // SearchHit
#include "Http.h"            // HttpAbortSlot
#include "MapProjection.h"   // LatLon

#include <atomic>
#include <climits>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace HistoricalMap {

	class LlmAskClient;   // fwd

	// One step of a vertical chain: a grounded entity plus the model's one-line
	// judgement of why it leads toward the affair.
	struct AnalysisChainNode
	{
		SearchHit   Hit;    // grounded: real type / coordinate / year, or honestly none
		std::string Link;   // "annexation normalised the use of force", etc.
	};

	// One involved country (horizontal pass), later carrying its own vertical
	// chain once ChainAsync has run for it.
	struct AnalysisCountry
	{
		std::string Name;               // canonical English name
		std::string Role;               // the model's ≤10-word role note
		float       Strength = 0.0f;    // 0..1 involvement (model judgement)
		LatLon      Location{ 0.0f, 0.0f };
		bool        HasLocation = false;

		// Vertical chain, oldest first. Empty until traced.
		std::vector<AnalysisChainNode> Chain;
		bool        ChainDone = false;
		std::string ChainError;

		// M122: which side of the confrontation this country sits on, for the
		// camps view (0 = neutral / undecided, 1 = camp A, 2 = camp B). Seeded
		// automatically from strengths; the user can reassign per row.
		int         Camp = 0;
	};

	struct AnalysisResult
	{
		bool        Ok = false;
		std::string Error;

		std::string Topic;              // canonical article title of the affair
		std::string Summary;            // ≤60-word model summary of the article
		std::string Development;        // M141: the rich, sectioned “Development” narrative
		LatLon      Epicenter{ 0.0f, 0.0f };
		bool        HasEpicenter = false;
		int         Year = INT_MIN;     // the affair's own grounded year, if any

		// M107: which pipeline produced this result. "ai+wikidata" = the LLM
		// judged salience (EventAnalysis); "wikipedia+wikidata" = pure data
		// (WebEntityGraph: wikilinks + Wikidata claims, no model anywhere).
		std::string Provider;

		std::vector<AnalysisCountry> Countries;   // most central first
		std::vector<SearchHit>       People;      // key actors, grounded
		std::vector<SearchHit>       Related;     // related events / policies, grounded

		// M107: the affair's own cause-and-effect chain, straight from the
		// knowledge graph — P828 "has cause" / P155 "follows" ahead of the
		// affair (TopicChain, oldest first) and P1542 "has effect" / P156
		// "followed by" after it (TopicEffects). Empty when the graph has no
		// such claims (then the AI chain is the fallback).
		std::vector<AnalysisChainNode> TopicChain;
		std::vector<AnalysisChainNode> TopicEffects;
	};

	// A vertical chain traced for one country (or for the affair itself when
	// `Country` is empty — that is how "Deepen" recurses on any node).
	struct ChainResult
	{
		bool        Ok = false;
		std::string Error;
		std::string Topic;
		std::string Country;            // "" == the affair itself
		std::vector<AnalysisChainNode> Nodes;   // grounded, oldest first
	};

	// M127: one piece of two-sided evidence — the model's claim, backed by a
	// grounded Wikipedia entity (same funnel as every search result).
	struct EvidenceItem
	{
		int         Side = 1;        // 1 = side A ("left"), 2 = side B ("right")
		std::string Claim;           // <=20-word argument (model judgement)
		float       Weight = 0.5f;   // 0..1 — how strongly it supports its side
		SearchHit   Hit;             // grounded: real kind / coords / year
	};

	// M127: the affair split into two opposing sides along the USER'S INTENT
	// (who benefits? who supports? who caused it?), each side backed by
	// grounded evidence. This is the "judge the left and the right" pass.
	struct PerspectivesResult
	{
		bool        Ok = false;
		std::string Error;
		std::string Topic;      // canonical article title
		std::string Intent;     // how the user asked to split it
		std::string SideA;      // model's short label for the left side
		std::string SideB;      // ... and for the right side
		LatLon      Epicenter{ 0.0f, 0.0f };
		bool        HasEpicenter = false;
		std::vector<EvidenceItem> Evidence;
	};

	class EventAnalysis
	{
	public:
		explicit EventAnalysis(AiConfig cfg);
		~EventAnalysis();

		// Needs the LLM for judgement. Wikipedia/Wikidata need no credentials.
		bool Available() const;
		bool Running() const { return m_Running.load(); }

		using AnalyzeCallback = std::function<void(AnalysisResult)>;
		using ChainCallback   = std::function<void(ChainResult)>;

		// Horizontal pass. `countryHints` is a (name → representative point)
		// snapshot taken from the CountryDatabase ON THE MAIN THREAD — the
		// worker never touches the live databases. Countries the hints can't
		// resolve fall back to Wikidata P625.
		void AnalyzeAsync(std::string topic,
		                  std::vector<std::pair<std::string, LatLon>> countryHints,
		                  AnalyzeCallback cb);

		// Vertical pass for one country (or, with `country` empty, the
		// cause-and-effect chain of `topic` itself — the recursion step).
		// `context` is prose the model may lean on (the analysis summary);
		// it is judgement input, not a fact source.
		void ChainAsync(std::string topic, std::string country,
		                std::string context, ChainCallback cb);

		// M127: the left-vs-right pass. `intent` is the user's framing (may be
		// empty → supporters vs opponents). Same single-worker contract.
		using PerspectivesCallback = std::function<void(PerspectivesResult)>;
		void PerspectivesAsync(std::string topic, std::string intent,
		                       PerspectivesCallback cb);

		// Abort in-flight work and join. UI-safe.
		void Stop();

	private:
		void RunAnalyzeWorker(std::string topic,
		                      std::vector<std::pair<std::string, LatLon>> hints,
		                      AnalyzeCallback cb);
		void RunChainWorker(std::string topic, std::string country,
		                    std::string context, ChainCallback cb);
		void RunPerspectivesWorker(std::string topic, std::string intent,
		                           PerspectivesCallback cb);   // M127

		AiConfig                      m_Cfg;
		std::unique_ptr<LlmAskClient> m_Llm;
		std::thread                   m_Thread;
		std::atomic<bool>             m_Cancel{ false };
		std::atomic<bool>             m_Running{ false };
		HttpAbortSlot                 m_Http{ nullptr };
	};

} // namespace HistoricalMap
