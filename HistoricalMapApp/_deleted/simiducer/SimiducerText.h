#pragma once

// SimiducerText — CJK-aware tokenizer + generic TF-IDF cosine similarity.
//
// Ported from the Unity Simiducer engine (A 路径) as the shared replacement for
// the app's THREE English-only tokenizers (SimilarityIndex.h, AIService::RefreshDfCache,
// ComposeComparisonAnalysis), all of which used std::isalnum byte-scanning and so
// dropped every CJK character — pure-Chinese records produced all-zero vectors.
//
// Fix: decode UTF-8 to code points; Latin/digit runs become lowercased word tokens
// (English stopwords removed), Han runs become overlapping BI-GRAMS (the standard
// CJK indexing unit), single Han chars fall back to a unigram. Works for any element
// kind (civilization / city / person / event), not just events.
//
// Header-only, STL-only, zero engine dependency — unit-tested standalone with g++.

#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdint>

namespace HistoricalMap {
namespace SimiducerText {

	inline std::vector<uint32_t> DecodeUtf8(const std::string& s)
	{
		std::vector<uint32_t> out;
		size_t i = 0, n = s.size();
		while (i < n)
		{
			unsigned char c = (unsigned char)s[i];
			uint32_t cp; int len;
			if (c < 0x80)            { cp = c;        len = 1; }
			else if ((c >> 5) == 0x6){ cp = c & 0x1F; len = 2; }
			else if ((c >> 4) == 0xE){ cp = c & 0x0F; len = 3; }
			else if ((c >> 3) == 0x1E){cp = c & 0x07; len = 4; }
			else { ++i; continue; }               // stray continuation byte
			if (i + len > n) break;
			for (int k = 1; k < len; ++k) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
			out.push_back(cp);
			i += len;
		}
		return out;
	}

	inline std::string EncodeUtf8(uint32_t cp)
	{
		std::string o;
		if (cp < 0x80) o += (char)cp;
		else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
		else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
		return o;
	}

	// CJK Unified (+ Ext A + compatibility). Enough for Chinese/Japanese Han.
	inline bool IsHan(uint32_t cp)
	{
		return (cp >= 0x3400 && cp <= 0x9FFF) || (cp >= 0xF900 && cp <= 0xFAFF);
	}

	inline bool IsStopword(const std::string& t)
	{
		static const std::unordered_set<std::string> kStop = {
			"the","and","for","with","that","this","was","were","are","his","her",
			"its","into","from","over","under","after","before","between","which",
			"who","whom","had","has","have","not","but","all","one","two","first",
			"more","most","when","where","then","than","them","they","their","there",
			"also","been","being","became","of","in","on","to","by","as","at","is",
		};
		return kStop.count(t) != 0;
	}

	// Tokenize mixed Latin + CJK text. Latin/digit → lowercased words (len>=2, no
	// stopwords); Han runs → overlapping bigrams; isolated Han char → unigram.
	inline std::vector<std::string> Tokenize(const std::string& text)
	{
		auto cps = DecodeUtf8(text);
		std::vector<std::string> out;
		std::string latin;
		std::vector<uint32_t> han;

		auto flushLatin = [&]() {
			if (latin.size() >= 2 && !IsStopword(latin)) out.push_back(latin);
			latin.clear();
		};
		auto flushHan = [&]() {
			if (han.empty()) return;
			if (han.size() == 1) out.push_back(EncodeUtf8(han[0]));
			else for (size_t k = 0; k + 1 < han.size(); ++k)
				out.push_back(EncodeUtf8(han[k]) + EncodeUtf8(han[k + 1]));
			han.clear();
		};

		for (uint32_t cp : cps)
		{
			if (cp < 128 && std::isalnum((int)cp)) { flushHan(); latin += (char)std::tolower((int)cp); }
			else if (IsHan(cp))                    { flushLatin(); han.push_back(cp); }
			else                                   { flushLatin(); flushHan(); }
		}
		flushLatin(); flushHan();
		return out;
	}

	// A field of a document plus its weight (title should outweigh body).
	struct Field { std::string Text; float Weight = 1.0f; };

	// Generic TF-IDF cosine index over any documents (any element kind).
	class TfidfIndex
	{
	public:
		void Build(const std::vector<std::vector<Field>>& docs)
		{
			m_Vectors.clear(); m_Norms.clear();
			m_Vectors.reserve(docs.size());

			std::unordered_map<std::string, int> docFreq;
			for (const auto& fields : docs)
			{
				std::unordered_map<std::string, float> tf;
				for (const auto& f : fields)
					for (const auto& term : Tokenize(f.Text)) tf[term] += f.Weight;
				for (const auto& kv : tf) docFreq[kv.first]++;
				m_Vectors.push_back(std::move(tf));
			}

			const float n = (float)std::max<size_t>(docs.size(), 1);
			for (auto& vec : m_Vectors)
			{
				float norm2 = 0.0f;
				for (auto& kv : vec)
				{
					const float idf = std::log(1.0f + n / (float)docFreq[kv.first]);
					kv.second *= idf;
					norm2 += kv.second * kv.second;
				}
				m_Norms.push_back(std::sqrt(norm2));
			}
		}

		// Convenience: one plain string per document.
		void Build(const std::vector<std::string>& docs)
		{
			std::vector<std::vector<Field>> f;
			f.reserve(docs.size());
			for (const auto& d : docs) f.push_back({ Field{ d, 1.0f } });
			Build(f);
		}

		size_t Size() const { return m_Vectors.size(); }
		bool Empty() const { return m_Vectors.empty(); }

		float Similarity(int a, int b) const
		{
			if (a < 0 || b < 0 || a >= (int)m_Vectors.size() || b >= (int)m_Vectors.size()) return 0.0f;
			const auto& va = m_Vectors[a];
			const auto& vb = m_Vectors[b];
			const auto& smaller = (va.size() <= vb.size()) ? va : vb;
			const auto& larger  = (va.size() <= vb.size()) ? vb : va;
			float dot = 0.0f;
			for (const auto& kv : smaller)
			{
				auto it = larger.find(kv.first);
				if (it != larger.end()) dot += kv.second * it->second;
			}
			const float denom = m_Norms[a] * m_Norms[b];
			return denom > 1e-9f ? dot / denom : 0.0f;
		}

		struct Match { int Index; float Score; };
		std::vector<Match> TopSimilar(int self, int topN = 5) const
		{
			std::vector<Match> out;
			if (self < 0 || self >= (int)m_Vectors.size()) return out;
			for (int i = 0; i < (int)m_Vectors.size(); ++i)
			{
				if (i == self) continue;
				float s = Similarity(self, i);
				if (s > 0.0f) out.push_back({ i, s });
			}
			std::sort(out.begin(), out.end(), [](const Match& a, const Match& b) { return a.Score > b.Score; });
			if ((int)out.size() > topN) out.resize(topN);
			return out;
		}

	private:
		std::vector<std::unordered_map<std::string, float>> m_Vectors;
		std::vector<float> m_Norms;
	};

} // namespace SimiducerText
} // namespace HistoricalMap
