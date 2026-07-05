#pragma once

// SimilarityIndex — "compare similarities and differences" engine.
//
// Builds a bag-of-words TF-IDF vector per historical event (from its name,
// description, and civilization) and answers "which events are most similar
// to this one?" via cosine similarity. Everything is computed once at load
// (the event set is static), so queries are a cheap dot-product sweep.
//
// This is the core of the educational loop: select an event, see the
// closest analogues across the whole globe and timeline, click to fly there.

#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <cctype>

#include "EventDatabase.h"

namespace HistoricalMap {

	class SimilarityIndex
	{
	public:
		struct Match
		{
			int   EventIndex;   // index into the event vector passed to Build()
			float Score;        // cosine similarity in [0, 1]
		};

		void Build(const std::vector<HistoricalEvent>& events)
		{
			m_Vectors.clear();
			m_Norms.clear();
			m_Vectors.reserve(events.size());

			// 1. Term-frequency vectors. Name terms get double weight — the
			//    title is the strongest signal of what an event *is*.
			std::unordered_map<std::string, int> docFreq;
			for (const auto& e : events)
			{
				std::unordered_map<std::string, float> tf;
				AddTerms(tf, e.Name, 2.0f);
				AddTerms(tf, e.Description, 1.0f);
				AddTerms(tf, e.CivName, 1.5f);
				for (const auto& [term, w] : tf)
					docFreq[term]++;
				m_Vectors.push_back(std::move(tf));
			}

			// 2. IDF re-weight + norm cache.
			const float n = (float)std::max<size_t>(events.size(), 1);
			for (auto& vec : m_Vectors)
			{
				float norm2 = 0.0f;
				for (auto& [term, w] : vec)
				{
					const float idf = std::log(1.0f + n / (float)docFreq[term]);
					w *= idf;
					norm2 += w * w;
				}
				m_Norms.push_back(std::sqrt(norm2));
			}
		}

		bool Empty() const { return m_Vectors.empty(); }
		size_t Size() const { return m_Vectors.size(); }

		// Top-N most similar events to `self` (excluding itself).
		std::vector<Match> TopSimilar(int self, int topN = 5) const
		{
			std::vector<Match> out;
			if (self < 0 || self >= (int)m_Vectors.size()) return out;

			for (int i = 0; i < (int)m_Vectors.size(); ++i)
			{
				if (i == self) continue;
				const float s = Cosine(self, i);
				if (s > 0.0f) out.push_back({ i, s });
			}
			std::sort(out.begin(), out.end(),
				[](const Match& a, const Match& b) { return a.Score > b.Score; });
			if ((int)out.size() > topN) out.resize(topN);
			return out;
		}

	private:
		float Cosine(int a, int b) const
		{
			const auto& va = m_Vectors[a];
			const auto& vb = m_Vectors[b];
			const auto& smaller = (va.size() <= vb.size()) ? va : vb;
			const auto& larger  = (va.size() <= vb.size()) ? vb : va;
			float dot = 0.0f;
			for (const auto& [term, w] : smaller)
			{
				auto it = larger.find(term);
				if (it != larger.end()) dot += w * it->second;
			}
			const float denom = m_Norms[a] * m_Norms[b];
			return denom > 1e-9f ? dot / denom : 0.0f;
		}

		static bool IsStopword(const std::string& t)
		{
			static const std::unordered_set<std::string> kStop = {
				"the", "and", "for", "with", "that", "this", "was", "were",
				"are", "his", "her", "its", "into", "from", "over", "under",
				"after", "before", "between", "which", "who", "whom", "had",
				"has", "have", "not", "but", "all", "one", "two", "first",
				"more", "most", "when", "where", "then", "than", "them",
				"they", "their", "there", "also", "been", "being", "became",
			};
			return kStop.count(t) != 0;
		}

		static void AddTerms(std::unordered_map<std::string, float>& tf,
		                     const std::string& text, float weight)
		{
			std::string cur;
			auto flush = [&]()
			{
				if (cur.size() >= 3 && !IsStopword(cur))
					tf[cur] += weight;
				cur.clear();
			};
			for (char ch : text)
			{
				const unsigned char c = (unsigned char)ch;
				if (std::isalnum(c)) cur += (char)std::tolower(c);
				else flush();
			}
			flush();
		}

		// One sparse TF-IDF vector per event, plus its L2 norm.
		std::vector<std::unordered_map<std::string, float>> m_Vectors;
		std::vector<float> m_Norms;
	};

} // namespace HistoricalMap
