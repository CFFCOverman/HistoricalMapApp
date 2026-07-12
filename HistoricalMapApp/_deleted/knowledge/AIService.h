#pragma once

// AIService — one AI facade for the whole app.
//
// HOW THE "AI" WORKS TODAY (no cloud, no LLM):
//   Everything is deterministic, offline synthesis over the app's own
//   databases. Three engines share the work:
//     1. SimilarityIndex — TF-IDF bag-of-words + cosine similarity
//        ("most similar events", comparison text-similarity scores).
//     2. LocalAIEventClient — joins region/event/person tables into a
//        chronological civilization briefing.
//     3. AIService::Ask (this class) — free-form questions from anywhere.
//
// M120 — the "somewhat smarter" rewrite. What changed against the old
// hit-counting version:
//   * INTENT: the question is classified first (who / when / where /
//     why-how / compare / list, English AND Chinese forms), and the answer
//     is composed for that intent instead of one generic dump.
//   * RETRIEVAL: entities are ranked with an IDF-weighted token score
//     (rare words count more than common ones) plus a strong exact-name
//     bonus, over events, people, civilizations and cities together.
//   * CHINESE: queries like "谁是秦始皇" match AlternateName (秦始皇) and
//     the localized display name (LD), and the whole answer switches to
//     Chinese when the app language is Chinese or the query contains CJK.
//   * COMPARE: "A vs B" / "对比 A 和 B" resolves both entities and answers
//     with a similarities-and-differences block (years overlap, distance,
//     shared events, text similarity).
//   * CONTEXT: why/how questions attach what happened before and after
//     the matched event in the same civilization — a cause/effect sketch.
//   * HONESTY: every answer ends with a provenance line; when the local
//     database has nothing, it says so and points at Search / Analyze.
//   Strength: instant, private, works offline, improves with the data.
//   Limit: it retrieves and arranges; it does not reason or generate
//   prose beyond its templates.
//
// UPGRADING TO A REAL LLM LATER:
//   The layer already does this (RunAsk): when an API key is configured,
//   this offline answer becomes the RAG context for the LLM call. The
//   richer this answer, the better the grounded LLM answer.

#include <string>
#include <vector>
#include <unordered_map>

#include "RegionDatabase.h"
#include "EventDatabase.h"
#include "PersonDatabase.h"
#include "CityDatabase.h"
#include "SimilarityIndex.h"

namespace HistoricalMap {

	struct AIAnswer
	{
		bool        Ok = false;
		std::string Text;            // linked-text friendly answer body
		std::vector<int> EventRefs;  // indices into EventDatabase::All(); UI
		                             // renders them as clickable jump rows

		// M128: the AI's ROUTING judgement — what this question calls for.
		// The Ask AI window turns these into one-click launch buttons, so the
		// analysis engines are reached through the AI's understanding of the
		// question instead of per-card feature buttons.
		std::string Topic;                       // best entity the question is about
		bool        SuggestAnalysis     = false; // why/how/relations question
		bool        SuggestPerspectives = false; // sides/benefit/support question
	};

	class AIService
	{
	public:
		void Init(const RegionDatabase* regions, const EventDatabase* events,
		          const PersonDatabase* people, const CityDatabase* cities,
		          const SimilarityIndex* similarity)
		{
			m_Regions = regions; m_Events = events; m_People = people;
			m_Cities = cities;   m_Similarity = similarity;
		}

		// Synchronous, offline. Safe to call from the UI thread every time
		// the user presses Ask.
		AIAnswer Ask(const std::string& query) const;

	private:
		const RegionDatabase*  m_Regions    = nullptr;
		const EventDatabase*   m_Events     = nullptr;
		const PersonDatabase*  m_People     = nullptr;
		const CityDatabase*    m_Cities     = nullptr;
		const SimilarityIndex* m_Similarity = nullptr;

		// M120: lazy document-frequency cache over the event corpus, so rare
		// query words outrank common ones. Rebuilt when the event count
		// changes (ingest/search can grow the database at runtime).
		void RefreshDfCache() const;
		mutable size_t m_DfStamp = (size_t)-1;
		mutable std::unordered_map<std::string, int> m_Df;
	};

} // namespace HistoricalMap
