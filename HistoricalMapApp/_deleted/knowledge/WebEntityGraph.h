#pragma once

// WebEntityGraph (M107) — the Web channel's analysis pipeline: pure data,
// no model anywhere.
//
// The insight this module is built on: a Wikipedia article is ALREADY
// entity-annotated — by humans. Every wikilink in "China–United States trade
// war" points at an entity someone decided matters (Trump, Section 301,
// Beijing, USTR...). And the affair's own Wikidata item carries structured
// relations: P710 (participant), P17 (country), P828 (has cause), P1542
// (has effect), P155/P156 (follows / followed by).
//
// So for a topic that lives on Wikipedia, the whole of M106's output —
// involved countries, key people, related events/policies, even the causal
// chain — can be assembled from data alone:
//
//   1. topic → canonical title + QID + plaintext extract   (one API call)
//   2. article wikilinks → linked titles + their QIDs      (generator=links)
//   3. topic QID → P625/dates + P710/P17/P828/P1542/P155/P156 claims
//   4. all QIDs → batched wbgetentities: P31 type, P625 coordinate,
//      P571/P569/P580/P585 date, label, description       (50 per call)
//   5. involvement strength = weighted mention count of each entity's label
//      (lead section ×3, demonyms counted for countries, participants and
//      P17 countries get a floor) — an OBJECTIVE 0..1, not a judgement
//
// Everything it emits is Grounded (every fact came from Wikidata), so every
// node is persistable, comparable, readable — and feeds the same Analysis
// tab and globe visualization as the AI pipeline. The result's Provider is
// "wikipedia+wikidata" so the UI can say exactly where it came from.
//
// Division of labour after M107:
//   Local — what you've already saved.
//   Web   — THIS: automatic structuring of live Wikipedia/Wikidata data.
//   AI    — optional judgement on top: role prose, summaries, and causal
//           chains where the knowledge graph has no P828/P1542.
//
// Threading contract: same as EventAnalysis / EntityExtractor — one worker,
// callback on the MAIN thread, Stop() aborts + joins.

#include "EventAnalysis.h"   // AnalysisResult / AnalysisCountry / AnalysisChainNode
#include "Http.h"            // HttpAbortSlot

#include <atomic>
#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace HistoricalMap {

	class WebEntityGraph
	{
	public:
		WebEntityGraph() = default;
		~WebEntityGraph();

		// Wikipedia + Wikidata need no credentials — always available.
		static bool Available() { return true; }
		bool Running() const { return m_Running.load(); }

		using Callback = std::function<void(AnalysisResult)>;

		// Run the pure-data pipeline. `countryHints` is a (name → point)
		// snapshot from the CountryDatabase, taken on the MAIN thread.
		// `cb` fires on the MAIN thread.
		void AnalyzeAsync(std::string topic,
		                  std::vector<std::pair<std::string, LatLon>> countryHints,
		                  Callback cb);

		// Abort in-flight work and join. UI-safe.
		void Stop();

	private:
		void RunWorker(std::string topic,
		               std::vector<std::pair<std::string, LatLon>> hints,
		               Callback cb);

		std::thread       m_Thread;
		std::atomic<bool> m_Cancel{ false };
		std::atomic<bool> m_Running{ false };
		HttpAbortSlot     m_Http{ nullptr };
	};

} // namespace HistoricalMap
