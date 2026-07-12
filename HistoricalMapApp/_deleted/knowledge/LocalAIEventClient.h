#pragma once

// LocalAIEventClient — an offline "AI" that synthesizes briefings from the
// app's own databases instead of a canned lookup table.
//
// Where the old stub only knew a fixed set of civilizations with fixed
// bullets, this client composes its answer live from:
//   - the civilization's summary (RegionDatabase),
//   - every recorded event tied to that civ or near the query point
//     (EventDatabase — 90+ events and growing),
//   - births and deaths of every associated person (PersonDatabase),
// so briefings automatically improve as the data grows.
//
// The databases are owned by the layer and outlive this client; they are
// loaded once at OnAttach and never mutated afterwards, so read access is
// safe. The callback is invoked synchronously (we are already on the main
// thread and there is no I/O), which satisfies the threading contract.
//
// Swapping in a real LLM later: implement another AIEventClient that POSTs
// `query` + the same database context to your endpoint, and change one line
// in HistoricalMapLayer::OnAttach.

#include "AIEventClient.h"
#include "RegionDatabase.h"
#include "EventDatabase.h"
#include "PersonDatabase.h"

namespace HistoricalMap {

	class LocalAIEventClient : public AIEventClient
	{
	public:
		LocalAIEventClient(const RegionDatabase* regions,
		                   const EventDatabase* events,
		                   const PersonDatabase* people)
			: m_Regions(regions), m_Events(events), m_People(people) {}

		void FetchAsync(const AIEventQuery& query, Callback callback) override;

	private:
		const RegionDatabase* m_Regions;
		const EventDatabase*  m_Events;
		const PersonDatabase* m_People;
	};

} // namespace HistoricalMap
