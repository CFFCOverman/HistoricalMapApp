#include "AIService.h"
#include "YearFormat.h"
#include "Localization.h"        // GetLanguage() — answer language
#include "DataLocalization.h"    // LD() — Chinese display names for matching

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <unordered_set>

// M120 — the smarter offline Ask AI. See AIService.h for the design notes.

namespace HistoricalMap {

	// ------------------------------------------------------------------
	//  small text utilities
	// ------------------------------------------------------------------

	static std::string Lower(const std::string& s)
	{
		std::string out = s;
		for (auto& c : out) c = (char)std::tolower((unsigned char)c);
		return out;
	}

	static void Tokens(const std::string& text, std::vector<std::string>& out)
	{
		static const std::unordered_set<std::string> kStop = {
			"the", "and", "for", "with", "that", "this", "was", "were", "are",
			"his", "her", "its", "into", "from", "over", "under", "after",
			"before", "between", "which", "who", "whom", "had", "has", "have",
			"not", "but", "all", "one", "two", "did", "does", "about", "what",
			"when", "where", "why", "how", "tell", "happen", "happened",
		};
		std::string cur;
		auto flush = [&]()
		{
			if (cur.size() >= 2 && !kStop.count(cur)) out.push_back(cur);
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

	// True when the string contains non-ASCII bytes (e.g. 秦始皇) — then raw
	// substring matching is used alongside token matching.
	static bool HasNonAscii(const std::string& s)
	{
		for (unsigned char c : s) if (c >= 0x80) return true;
		return false;
	}

	static bool ContainsCI(const std::string& hayLower, const std::string& needleLower)
	{
		return !needleLower.empty() &&
		       hayLower.find(needleLower) != std::string::npos;
	}

	// First one or two sentences of a description — the answer wants a
	// digest, not the whole record (the card windows show the full text).
	static std::string FirstSentences(const std::string& text, int maxChars = 320)
	{
		if ((int)text.size() <= maxChars) return text;
		int cut = -1, sentences = 0;
		for (int i = 0; i < (int)text.size() && i < maxChars; ++i)
		{
			const unsigned char c = (unsigned char)text[i];
			if (c == '.' || c == '!' || c == '?')
			{
				cut = i + 1;
				if (++sentences >= 2) break;
			}
			// UTF-8 "。" = E3 80 82
			if (c == 0xE3 && i + 2 < (int)text.size() &&
			    (unsigned char)text[i + 1] == 0x80 && (unsigned char)text[i + 2] == 0x82)
			{
				cut = i + 3;
				if (++sentences >= 2) break;
			}
		}
		if (cut <= 0) cut = maxChars;
		return text.substr(0, cut) + (cut < (int)text.size() ? " ..." : "");
	}

	// ------------------------------------------------------------------
	//  question analysis
	// ------------------------------------------------------------------

	enum class Intent { What, Who, When, Where, WhyHow, Compare, List };

	static bool AnyOf(const std::string& low, const std::string& raw,
	                  std::initializer_list<const char*> en,
	                  std::initializer_list<const char*> zh)
	{
		for (const char* k : en)
			if (low.find(k) != std::string::npos) return true;
		for (const char* k : zh)
			if (raw.find(k) != std::string::npos) return true;
		return false;
	}

	static Intent ClassifyIntent(const std::string& raw)
	{
		const std::string low = Lower(raw);
		if (AnyOf(low, raw, { "compare", " vs ", " vs.", "versus", "difference between", "similarit" },
		                    { "对比", "比较", "区别", "异同", "相同", "不同" }))
			return Intent::Compare;
		if (AnyOf(low, raw, { "who ", "who?", "whose", "who's" },
		                    { "谁", "什么人", "何人" }))
			return Intent::Who;
		if (AnyOf(low, raw, { "when ", "when?", "what year", "which year", "how long ago" },
		                    { "什么时候", "何时", "哪一年", "哪年", "几年", "多久" }))
			return Intent::When;
		if (AnyOf(low, raw, { "where ", "where?", "which place", "located" },
		                    { "哪里", "在哪", "何地", "什么地方" }))
			return Intent::Where;
		if (AnyOf(low, raw, { "why", "how did", "how was", "cause", "reason", "because", "lead to", "result" },
		                    { "为什么", "为何", "怎么", "怎样", "如何", "原因", "起因", "后果", "导致", "影响" }))
			return Intent::WhyHow;
		if (AnyOf(low, raw, { "list ", "list?", "which events", "what events", "show me" },
		                    { "哪些", "列出", "有什么事件", "有哪些" }))
			return Intent::List;
		return Intent::What;
	}

	// "1949", "221 bc", "公元前221年" → astronomical year (negative == BCE).
	// Returns true when a year was found.
	static bool ExtractYear(const std::string& raw, int& outYear)
	{
		const std::string low = Lower(raw);
		const bool bce = low.find(" bc") != std::string::npos ||
		                 low.find("bce") != std::string::npos ||
		                 raw.find("公元前") != std::string::npos ||
		                 raw.find("前") == 0;
		std::string digits;
		bool found = false;
		int  best  = 0;
		for (size_t i = 0; i <= low.size(); ++i)
		{
			if (i < low.size() && std::isdigit((unsigned char)low[i]))
			{
				digits += low[i];
				continue;
			}
			if (!digits.empty() && digits.size() <= 4)
			{
				const int y = std::atoi(digits.c_str());
				if (y > 0 && y <= 3000) { best = y; found = true; }
			}
			digits.clear();
		}
		if (!found) return false;
		outYear = bce ? -best : best;
		return true;
	}

	// ------------------------------------------------------------------
	//  AIService
	// ------------------------------------------------------------------

	void AIService::RefreshDfCache() const
	{
		const auto& all = m_Events->All();
		if (m_DfStamp == all.size()) return;
		m_DfStamp = all.size();
		m_Df.clear();
		for (const auto& e : all)
		{
			std::vector<std::string> toks;
			Tokens(e.Name + " " + e.Description + " " + e.CivName, toks);
			std::unordered_set<std::string> uniq(toks.begin(), toks.end());
			for (const auto& t : uniq) m_Df[t]++;
		}
	}

	AIAnswer AIService::Ask(const std::string& query) const
	{
		AIAnswer a;
		if (!m_Events || !m_Regions || !m_People || !m_Cities || !m_Similarity)
		{
			a.Text = "AI service not initialized.";
			return a;
		}

		const bool zhUi = (GetLanguage() == Language::Chinese);
		const bool cjk  = HasNonAscii(query);
		const bool zh   = zhUi || cjk;
		// One tiny bilingual template helper.
		auto B = [&](const char* en, const char* zhs) { return zh ? zhs : en; };

		if (query.empty())
		{
			a.Ok   = true;
			a.Text = B("Ask anything about the historical database.",
			           "可以问我本地历史数据库中的任何内容。");
			return a;
		}

		RefreshDfCache();

		// ---------- 1. understand the question ----------
		const Intent intent = ClassifyIntent(query);
		int  askedYear    = 0;
		const bool hasYear = ExtractYear(query, askedYear);

		std::vector<std::string> q;
		Tokens(query, q);
		const std::string lowQ = Lower(query);
		const float nDocs = (float)std::max<size_t>(m_Events->All().size(), 1);

		// IDF weight of one query token: rare words dominate.
		auto idf = [&](const std::string& t) -> float
		{
			auto it = m_Df.find(t);
			const int df = it == m_Df.end() ? 0 : it->second;
			return std::log(1.0f + nDocs / (float)(df + 1));
		};

		// Name matching: the whole entity name inside the query is worth far
		// more than scattered token hits. Chinese queries also match the
		// alternate (native-script) name and the localized display name.
		auto nameScore = [&](const std::string& name, const std::string& alt) -> float
		{
			float s = 0.0f;
			const std::string ln = Lower(name);
			if (ln.size() >= 3 && lowQ.find(ln) != std::string::npos)
				s += 40.0f;                       // exact name inside the question
			for (const auto& t : q)
				if (ContainsCI(ln, t)) s += 3.0f * idf(t);
			if (cjk)
			{
				if (!alt.empty() && query.find(alt) != std::string::npos) s += 40.0f;
				const std::string disp = LD(name);
				if (disp != name && !disp.empty() &&
				    query.find(disp) != std::string::npos) s += 40.0f;
			}
			return s;
		};
		auto textScore = [&](const std::string& text) -> float
		{
			float s = 0.0f;
			const std::string low = Lower(text);
			for (const auto& t : q)
				if (low.find(t) != std::string::npos) s += idf(t);
			if (cjk && !query.empty() && text.find(query) != std::string::npos) s += 8.0f;
			return s;
		};

		// ---------- 2. rank every entity ----------
		struct Cand { int Kind; int Ref; float Score; };   // 0 evt, 1 per, 2 civ, 3 city
		std::vector<Cand> cands;

		const auto& evAll = m_Events->All();
		for (int i = 0; i < (int)evAll.size(); ++i)
		{
			float s = nameScore(evAll[i].Name, "") * 1.5f +
			          textScore(evAll[i].Description) +
			          textScore(evAll[i].CivName) * 0.5f;
			if (hasYear && evAll[i].Year == askedYear)              s += 6.0f;
			else if (hasYear && std::abs(evAll[i].Year - askedYear) <= 10) s += 2.0f;
			if (s > 0.5f) cands.push_back({ 0, i, s });
		}
		const auto& prAll = m_People->All();
		for (int i = 0; i < (int)prAll.size(); ++i)
		{
			float s = nameScore(prAll[i].Name, prAll[i].AlternateName) * 1.5f +
			          textScore(prAll[i].Description) * 0.6f;
			for (const auto& k : prAll[i].Keywords) s += textScore(k) * 0.3f;
			if (intent == Intent::Who) s *= 1.4f;   // "who" prefers people
			if (s > 0.5f) cands.push_back({ 1, i, s });
		}
		const auto& cvAll = m_Regions->All();
		for (int i = 0; i < (int)cvAll.size(); ++i)
		{
			float s = nameScore(cvAll[i].Name, "") * 1.5f +
			          textScore(cvAll[i].Summary) * 0.5f;
			if (s > 0.5f) cands.push_back({ 2, i, s });
		}
		const auto& ctAll = m_Cities->All();
		for (int i = 0; i < (int)ctAll.size(); ++i)
		{
			float s = nameScore(ctAll[i].Name, "") * 1.2f;
			if (intent == Intent::Where) s *= 1.3f;
			if (s > 0.5f) cands.push_back({ 3, i, s });
		}
		std::sort(cands.begin(), cands.end(),
			[](const Cand& x, const Cand& y) { return x.Score > y.Score; });

		// ---------- 2b. routing judgement (M128) ----------
		// Name the best entity and decide whether this question calls for the
		// relationship engines. The UI turns these into launch buttons.
		if (!cands.empty())
		{
			const Cand& b0 = cands[0];
			switch (b0.Kind)
			{
				case 0: a.Topic = evAll[b0.Ref].Name; break;
				case 1: a.Topic = prAll[b0.Ref].Name; break;
				case 2: a.Topic = cvAll[b0.Ref].Name; break;
				default: a.Topic = ctAll[b0.Ref].Name; break;
			}
		}
		else if (!q.empty())
		{
			// Nothing local matched — the raw query is still a valid topic for
			// the web/AI analysis pipeline (it grounds itself).
			a.Topic = query;
		}
		if (AnyOf(Lower(query), query,
		          { "why", "how did", "cause", "reason", "lead to", "relation", "impact", "analy" },
		          { "为什么", "为何", "原因", "起因", "导致", "影响", "关系", "分析", "来龙去脉" }))
			a.SuggestAnalysis = true;
		if (AnyOf(Lower(query), query,
		          { "benefit", "who gains", "who loses", "support", "oppose", "side", "pros", "cons", "stance" },
		          { "获益", "受益", "受损", "支持", "反对", "立场", "两面", "左右", "利弊", "正反" }))
			a.SuggestPerspectives = true;

		// ---------- 3. card writers ----------
		std::string t;

		auto eventCard = [&](int i, bool withContext)
		{
			const HistoricalEvent& e = evAll[i];
			t += LD(e.Name) + "  (" + FormatYear(e.Year) + ")";
			if (!e.Kind.empty() && e.Kind != "event") t += "  [" + e.Kind + "]";
			t += "\n";
			if (!e.CivName.empty())
				t += std::string(B("Civilization: ", "所属文明：")) + LD(e.CivName) + "\n";
			if (!e.Description.empty())
				t += FirstSentences(LD(e.Description)) + "\n";
			a.EventRefs.push_back(i);

			if (withContext && !e.CivName.empty())
			{
				// Cause/effect sketch: nearest same-civilization events before
				// and after — what led in, what flowed out.
				int before = -1, after = -1;
				for (int k = 0; k < (int)evAll.size(); ++k)
				{
					if (k == i || evAll[k].CivName != e.CivName) continue;
					if (evAll[k].Year <= e.Year &&
					    (before < 0 || evAll[k].Year > evAll[before].Year)) before = k;
					if (evAll[k].Year >= e.Year &&
					    (after < 0 || evAll[k].Year < evAll[after].Year))   after  = k;
				}
				if (before >= 0)
				{
					t += std::string(B("Before it: ", "在此之前：")) + LD(evAll[before].Name) +
					     " (" + FormatYear(evAll[before].Year) + ")\n";
					a.EventRefs.push_back(before);
				}
				if (after >= 0)
				{
					t += std::string(B("After it: ", "在此之后：")) + LD(evAll[after].Name) +
					     " (" + FormatYear(evAll[after].Year) + ")\n";
					a.EventRefs.push_back(after);
				}
			}
		};

		auto personCard = [&](int i)
		{
			const HistoricalPerson& p = prAll[i];
			t += p.Name;
			if (!p.AlternateName.empty()) t += "  " + p.AlternateName;
			t += "  (" + FormatYear(p.BirthYear) + " - " + FormatYear(p.DeathYear) + ")\n";
			if (!p.CivName.empty())
				t += std::string(B("Affiliation: ", "所属：")) + LD(p.CivName) + "\n";
			if (!p.Description.empty())
				t += FirstSentences(p.Description) + "\n";
			// The person's related events become the clickable rows.
			int added = 0;
			for (int k = 0; k < (int)evAll.size() && added < 5; ++k)
			{
				const auto& e = evAll[k];
				const bool named = e.Name.find(p.Name) != std::string::npos ||
				                   e.Description.find(p.Name) != std::string::npos;
				const bool lived = !p.CivName.empty() && e.CivName == p.CivName &&
				                   e.Year >= p.BirthYear && e.Year <= p.DeathYear;
				if (named || lived) { a.EventRefs.push_back(k); ++added; }
			}
		};

		auto civCard = [&](int i)
		{
			const Civilization& c = cvAll[i];
			t += LD(c.Name) + "  (" +
			     FormatYearRange(c.FirstYear(), c.LastYear()) + ")\n";
			if (!c.Summary.empty()) t += FirstSentences(c.Summary) + "\n";
			int added = 0;
			for (int k = 0; k < (int)evAll.size() && added < 6; ++k)
				if (evAll[k].CivName == c.Name) { a.EventRefs.push_back(k); ++added; }
		};

		auto cityCard = [&](int i)
		{
			const City& c = ctAll[i];
			t += LD(c.Name);
			if (!c.Country.empty()) t += "  (" + LD(c.Country) + ")";
			t += "\n";
			if (c.FoundedYear != 0)
				t += std::string(B("Founded: ", "始建于：")) + FormatYear(c.FoundedYear) + "\n";
			if (!c.Description.empty()) t += FirstSentences(LD(c.Description)) + "\n";
		};

		auto card = [&](const Cand& c, bool ctx)
		{
			switch (c.Kind)
			{
				case 0: eventCard(c.Ref, ctx); break;
				case 1: personCard(c.Ref);     break;
				case 2: civCard(c.Ref);        break;
				default: cityCard(c.Ref);      break;
			}
		};

		// ---------- 4. compose by intent ----------

		// COMPARE: find the two best DISTINCT entities named in the question.
		if (intent == Intent::Compare && cands.size() >= 2)
		{
			const Cand& A = cands[0];
			const Cand* Bp = nullptr;
			for (size_t i = 1; i < cands.size(); ++i)
				if (cands[i].Kind != A.Kind || cands[i].Ref != A.Ref)
				{
					// distinct name too (an event and its civ both match)
					Bp = &cands[i];
					break;
				}
			if (Bp)
			{
				auto nameOf = [&](const Cand& c) -> std::string
				{
					switch (c.Kind)
					{
						case 0: return evAll[c.Ref].Name;
						case 1: return prAll[c.Ref].Name;
						case 2: return cvAll[c.Ref].Name;
						default: return ctAll[c.Ref].Name;
					}
				};
				auto yearsOf = [&](const Cand& c, int& y0, int& y1) -> bool
				{
					switch (c.Kind)
					{
						case 0: y0 = y1 = evAll[c.Ref].Year; return true;
						case 1: y0 = prAll[c.Ref].BirthYear; y1 = prAll[c.Ref].DeathYear;
						        return y0 != 0 || y1 != 0;
						case 2: y0 = cvAll[c.Ref].FirstYear(); y1 = cvAll[c.Ref].LastYear(); return true;
						default: y0 = ctAll[c.Ref].FoundedYear; y1 = 0; return y0 != 0;
					}
				};

				t += std::string(B("Comparison: ", "对比：")) + LD(nameOf(A)) +
				     "  vs  " + LD(nameOf(*Bp)) + "\n\n";
				card(A, false);
				t += "\n";
				card(*Bp, false);
				t += "\n";

				int a0 = 0, a1 = 0, b0 = 0, b1 = 0;
				const bool ay = yearsOf(A, a0, a1), by = yearsOf(*Bp, b0, b1);
				t += std::string(B("Similarities & differences:", "相似与不同：")) + "\n";
				if (ay && by)
				{
					const int overlap = std::min(a1, b1) - std::max(a0, b0);
					if (overlap >= 0)
						t += std::string(B("- Contemporaries: timelines overlap ",
						                   "- 同时代：时间线重叠约 ")) +
						     std::to_string(overlap) + B(" year(s).\n", " 年。\n");
					else
						t += std::string(B("- Separated in time by ", "- 时间相隔约 ")) +
						     std::to_string(-overlap) + B(" year(s).\n", " 年。\n");
				}
				if (A.Kind == 0 && Bp->Kind == 0 && !m_Similarity->Empty())
				{
					const auto sims = m_Similarity->TopSimilar(A.Ref, (int)m_Similarity->Size());
					for (const auto& m : sims)
						if (m.EventIndex == Bp->Ref)
						{
							t += std::string(B("- Text similarity: ", "- 文本相似度：")) +
							     std::to_string((int)(m.Score * 100.0f)) + "%.\n";
							break;
						}
				}
				// A person × event pair: alive-at / named-in checks.
				auto perEvt = [&](const Cand& P, const Cand& E)
				{
					if (P.Kind != 1 || E.Kind != 0) return;
					const auto& p = prAll[P.Ref];
					const auto& e = evAll[E.Ref];
					if (p.BirthYear != 0 && e.Year >= p.BirthYear && e.Year <= p.DeathYear)
						t += "- " + p.Name + B(" was alive during ", " 在世时经历了 ") +
						     LD(e.Name) + B(" (aged about ", "（时年约 ") +
						     std::to_string(e.Year - p.BirthYear) + B(").\n", " 岁）。\n");
					if ((e.Name + " " + e.Description).find(p.Name) != std::string::npos)
						t += std::string(B("- The event names ", "- 该事件直接提及 ")) +
						     p.Name + B(" directly.\n", "。\n");
				};
				perEvt(A, *Bp);
				perEvt(*Bp, A);
				t += B("\nTip: use the Compare buttons on any card for the full "
				       "similarities-and-differences report.\n",
				       "\n提示：在任意卡片上点“对比”按钮可获得完整的异同分析报告。\n");
			}
		}

		// Non-compare (or compare that failed to find two entities).
		if (t.empty() && !cands.empty())
		{
			const Cand& best = cands[0];

			// Intent-specific headline, then the card body.
			if (intent == Intent::When)
			{
				if (best.Kind == 0)
					t += LD(evAll[best.Ref].Name) + B(" happened in ", " 发生于 ") +
					     FormatYear(evAll[best.Ref].Year) + B(".\n\n", "。\n\n");
				else if (best.Kind == 1)
					t += prAll[best.Ref].Name + B(" lived ", " 生卒年：") +
					     FormatYear(prAll[best.Ref].BirthYear) + " - " +
					     FormatYear(prAll[best.Ref].DeathYear) + B(".\n\n", "。\n\n");
				else if (best.Kind == 2)
					t += LD(cvAll[best.Ref].Name) + B(" spans ", " 存续于 ") +
					     FormatYearRange(cvAll[best.Ref].FirstYear(),
					                     cvAll[best.Ref].LastYear()) + B(".\n\n", "。\n\n");
			}
			else if (intent == Intent::Where)
			{
				const LatLon* loc = nullptr;
				if (best.Kind == 0) loc = &evAll[best.Ref].Location;
				else if (best.Kind == 1) loc = &prAll[best.Ref].BirthPlace;
				else if (best.Kind == 3) loc = &ctAll[best.Ref].Location;
				if (loc && (loc->Latitude != 0.0f || loc->Longitude != 0.0f))
				{
					const City* nearC = m_Cities->Nearest(*loc, 12.0f);
					t += B("Location: ", "地点：");
					if (nearC) t += std::string(B("near ", "在 ")) + LD(nearC->Name) +
					                B("", " 附近") + ", ";
					char buf[64];
					std::snprintf(buf, sizeof(buf), "(%.1f, %.1f)\n\n",
						loc->Latitude, loc->Longitude);
					t += buf;
				}
			}

			// WhyHow gets the before/after context; everything else a plain card.
			card(best, intent == Intent::WhyHow || intent == Intent::What);

			// A couple of runners-up so near-misses stay visible.
			int shown = 0;
			for (size_t i = 1; i < cands.size() && shown < 2; ++i)
			{
				if (cands[i].Score < cands[0].Score * 0.35f) break;
				if (cands[i].Kind == best.Kind && cands[i].Ref == best.Ref) continue;
				if (shown == 0) t += std::string("\n") + B("Also relevant:", "其他相关：") + "\n";
				card(cands[i], false);
				++shown;
			}

			// LIST / year questions: events of the asked year (±10).
			if ((intent == Intent::List || hasYear) && !evAll.empty())
			{
				int added = 0;
				for (int k = 0; k < (int)evAll.size() && added < 8; ++k)
					if (hasYear && std::abs(evAll[k].Year - askedYear) <= 10)
					{
						a.EventRefs.push_back(k);
						++added;
					}
			}

			// Similar-event suggestions seeded by the best matched event.
			if (best.Kind == 0 && !m_Similarity->Empty())
			{
				const auto sims = m_Similarity->TopSimilar(best.Ref, 3);
				if (!sims.empty())
				{
					t += std::string("\n") + B("Similar events: ", "相似事件：");
					for (size_t i = 0; i < sims.size(); ++i)
					{
						if (i) t += ", ";
						t += LD(evAll[sims[i].EventIndex].Name);
						a.EventRefs.push_back(sims[i].EventIndex);
					}
					t += "\n";
				}
			}
		}

		// Nothing matched: say so honestly, and point at the tools that can
		// grow the database.
		if (t.empty())
		{
			if (hasYear)
			{
				// A bare year with no entity: report the era's events anyway.
				int added = 0;
				for (int k = 0; k < (int)evAll.size() && added < 8; ++k)
					if (std::abs(evAll[k].Year - askedYear) <= 15)
					{
						if (added == 0)
							t += std::string(B("Around ", "在 ")) + FormatYear(askedYear) +
							     B(":", " 前后：") + "\n";
						t += "- " + LD(evAll[k].Name) + "  (" +
						     FormatYear(evAll[k].Year) + ")\n";
						a.EventRefs.push_back(k);
						++added;
					}
			}
			if (t.empty())
				t += B("No matches in the local database. Try Search (it can save "
				       "new entities to disk) or Analyze for a full web analysis.",
				       "本地数据库中没有找到相关条目。可以试试搜索（可自动落盘新条目）"
				       "或分析功能（联网做完整分析）。");
		}

		// Provenance footer — never let synthesis pass as knowledge.
		t += std::string("\n") +
		     B("(offline synthesis over the local database: ",
		       "（离线合成，基于本地数据库：") +
		     std::to_string(evAll.size()) + B(" events, ", " 个事件、") +
		     std::to_string(prAll.size()) + B(" people, ", " 个人物、") +
		     std::to_string(cvAll.size()) + B(" civilizations)", " 个文明）");

		// De-duplicate refs, preserving order.
		{
			std::unordered_set<int> seen;
			std::vector<int> uniq;
			for (int r : a.EventRefs)
				if (seen.insert(r).second) uniq.push_back(r);
			a.EventRefs = std::move(uniq);
			if (a.EventRefs.size() > 10) a.EventRefs.resize(10);
		}

		a.Ok   = true;
		a.Text = std::move(t);
		return a;
	}

} // namespace HistoricalMap
