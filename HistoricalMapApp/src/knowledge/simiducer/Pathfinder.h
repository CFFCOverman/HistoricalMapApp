#pragma once

// Pathfinder — ported from the Unity Simiducer Core (Pathfinder.ShortestPath).
//
// Shortest chain of concepts connecting two elements (relations treated as
// undirected). Answers "how does this thing I know connect to that thing I
// don't?" — the known→unknown reasoning at the heart of the 异同分析器.
// Also builds a similarity graph from a TF-IDF index so the basket's elements
// get relations even when the knowledge graph has no explicit link.

#include "ConceptGraph.h"
#include "SimiducerText.h"

#include <string>
#include <vector>
#include <unordered_map>
#include <queue>

namespace HistoricalMap {
namespace Simiducer {

	// Shortest path from..to inclusive; empty if either id is missing or they
	// are not connected. BFS = fewest hops.
	inline std::vector<std::string> ShortestPath(const ConceptGraph& g,
	                                              const std::string& from,
	                                              const std::string& to)
	{
		std::vector<std::string> result;
		if (from.empty() || to.empty() || !g.Has(from) || !g.Has(to)) return result;
		if (from == to) { result.push_back(from); return result; }

		std::unordered_map<std::string, std::string> prev;
		prev[from] = "";
		std::queue<std::string> q;
		q.push(from);
		bool found = false;

		while (!q.empty())
		{
			std::string cur = q.front(); q.pop();
			if (cur == to) { found = true; break; }
			for (const auto& nb : g.Neighbors(cur))
			{
				if (prev.count(nb)) continue;
				prev[nb] = cur;
				q.push(nb);
			}
		}
		if (!found) return result;

		std::vector<std::string> rev;
		for (std::string at = to; !at.empty(); at = prev[at]) rev.push_back(at);
		result.assign(rev.rbegin(), rev.rend());
		return result;
	}

	// Build "Associated" relations between every pair of concepts whose TF-IDF
	// cosine >= threshold, weighted by similarity. `docs[i]` are the searchable
	// fields for concepts[i] (name should carry extra weight). This is how a
	// heterogeneous basket becomes a connectable graph without any LLM call.
	inline std::vector<Relation> SimilarityRelations(
		const std::vector<Concept>& concepts,
		const std::vector<std::vector<SimiducerText::Field>>& docs,
		float threshold = 0.08f)
	{
		std::vector<Relation> out;
		SimiducerText::TfidfIndex idx;
		idx.Build(docs);
		const int n = (int)concepts.size();
		for (int a = 0; a < n; ++a)
			for (int b = a + 1; b < n; ++b)
			{
				float s = idx.Similarity(a, b);
				if (s >= threshold)
					out.push_back(Relation{ concepts[a].Id, concepts[b].Id, RelationType::Associated, s });
			}
		return out;
	}

} // namespace Simiducer
} // namespace HistoricalMap
