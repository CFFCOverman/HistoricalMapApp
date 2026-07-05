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
//     3. AIService::Ask (this class) — free-form questions from anywhere:
//        tokenizes the query, scores every event/person/civ/city against
//        it, and composes an answer with clickable event jumps, plus
//        similar-event suggestions seeded by the best match.
//   Strength: instant, private, works offline, improves with the data.
//   Limit: it retrieves and arranges; it does not reason or generate
//   prose beyond its templates.
//
// UPGRADING TO A REAL LLM LATER:
//   Implement the same Ask() signature in a RemoteAIService that POSTs
//   the query PLUS the retrieved context (matched events/persons — i.e.
//   use this class as the retrieval half of a RAG pipeline) to an LLM
//   endpoint over WinHTTP (see HttpsWikipediaClient for the transport
//   pattern), and swap the instance in HistoricalMapLayer::OnAttach.
//   The UI (Ask AI window, right-click menu) needs no changes.

#include <string>
#include <vector>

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
	};

} // namespace HistoricalMap
