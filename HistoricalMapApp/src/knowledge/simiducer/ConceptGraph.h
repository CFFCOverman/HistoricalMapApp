#pragma once

// ConceptGraph — ported from the Unity Simiducer Core (GraphModel).
//
// Turns a set of ELEMENTS (basket items: civilization / city / person / event)
// into a concept graph: nodes + typed weighted relations, with degree (the R
// axis) and an undirected adjacency for path finding. Engine-independent, STL-only,
// unit-tested standalone with g++.

#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>

namespace HistoricalMap {
namespace Simiducer {

	enum class RelationType { IsA, PartOf, Influences, Precedes, Contrasts, Uses, Associated };

	// One node. `Category` mirrors the app's ElementCategory (civilization/city/
	// person/event); Abstraction is the A axis, Time the T axis.
	struct Concept
	{
		std::string Id;
		std::string Name;
		std::string Category;
		float Abstraction = 0.5f;
		float Time        = 0.0f;
		float Importance  = 0.5f;
	};

	struct Relation
	{
		std::string  From;
		std::string  To;
		RelationType Type   = RelationType::Associated;
		float        Weight = 1.0f;
	};

	class ConceptGraph
	{
	public:
		void Build(std::vector<Concept> concepts, std::vector<Relation> relations)
		{
			m_Concepts = std::move(concepts);
			m_Relations = std::move(relations);
			m_Index.clear(); m_Degree.clear(); m_Adj.clear();

			for (size_t i = 0; i < m_Concepts.size(); ++i)
			{
				const auto& c = m_Concepts[i];
				if (c.Id.empty()) continue;
				m_Index[c.Id] = (int)i;
				m_Degree[c.Id] = 0;
				m_Adj[c.Id];               // ensure key
			}

			for (const auto& r : m_Relations)
			{
				const bool fromOk = m_Index.count(r.From) != 0;
				const bool toOk   = m_Index.count(r.To) != 0;
				if (fromOk) { m_Degree[r.From]++; if (toOk && r.To != r.From) m_Adj[r.From].push_back(r.To); }
				if (toOk && r.To != r.From) { m_Degree[r.To]++; if (fromOk) m_Adj[r.To].push_back(r.From); }
			}
		}

		int  Count() const { return (int)m_Index.size(); }
		bool Has(const std::string& id) const { return m_Index.count(id) != 0; }

		const Concept* Get(const std::string& id) const
		{
			auto it = m_Index.find(id);
			return it == m_Index.end() ? nullptr : &m_Concepts[it->second];
		}

		// R axis: number of incident relations.
		int Degree(const std::string& id) const
		{
			auto it = m_Degree.find(id);
			return it == m_Degree.end() ? 0 : it->second;
		}

		float NormalizedR(const std::string& id) const
		{
			int mx = 1;
			for (const auto& kv : m_Degree) mx = std::max(mx, kv.second);
			return (float)Degree(id) / (float)mx;
		}

		// Undirected neighbours (for path finding).
		const std::vector<std::string>& Neighbors(const std::string& id) const
		{
			static const std::vector<std::string> kEmpty;
			auto it = m_Adj.find(id);
			return it == m_Adj.end() ? kEmpty : it->second;
		}

		const std::vector<Concept>&  Concepts()  const { return m_Concepts; }
		const std::vector<Relation>& Relations() const { return m_Relations; }

	private:
		std::vector<Concept>  m_Concepts;
		std::vector<Relation> m_Relations;
		std::unordered_map<std::string, int> m_Index;
		std::unordered_map<std::string, int> m_Degree;
		std::unordered_map<std::string, std::vector<std::string>> m_Adj;
	};

} // namespace Simiducer
} // namespace HistoricalMap
