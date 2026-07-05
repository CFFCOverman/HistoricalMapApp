#include "AIService.h"
#include "YearFormat.h"

#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace HistoricalMap {

	static void Tokens(const std::string& text, std::vector<std::string>& out)
	{
		std::string cur;
		auto flush = [&]()
		{
			if (cur.size() >= 3) out.push_back(cur);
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

	static std::string Lower(const std::string& s)
	{
		std::string out = s;
		for (auto& c : out) c = (char)std::tolower((unsigned char)c);
		return out;
	}

	// True when the query contains non-ASCII bytes (e.g. 秦始皇) — then raw
	// substring matching is used alongside token matching.
	static bool HasNonAscii(const std::string& s)
	{
		for (unsigned char c : s) if (c >= 0x80) return true;
		return false;
	}

	AIAnswer AIService::Ask(const std::string& query) const
	{
		AIAnswer a;
		if (!m_Events || !m_Regions || !m_People || !m_Cities || !m_Similarity)
		{
			a.Text = "AI service not initialized.";
			return a;
		}
		if (query.empty())
		{
			a.Ok   = true;
			a.Text = "Ask anything about the historical database.";
			return a;
		}

		std::vector<std::string> q;
		Tokens(query, q);
		const bool cjk = HasNonAscii(query);

		auto hits = [&](const std::string& text) -> int
		{
			int n = 0;
			const std::string low = Lower(text);
			for (const auto& t : q)
				if (low.find(t) != std::string::npos) ++n;
			if (cjk && text.find(query) != std::string::npos) n += 3;
			return n;
		};

		// --- Score events ---
		struct Scored { int Index; int Score; };
		std::vector<Scored> ev;
		const auto& all = m_Events->All();
		for (int i = 0; i < (int)all.size(); ++i)
		{
			const int s = hits(all[i].Name) * 2 + hits(all[i].Description) +
			              hits(all[i].CivName);
			if (s > 0) ev.push_back({ i, s });
		}
		std::sort(ev.begin(), ev.end(), [&](const Scored& x, const Scored& y)
		{
			return x.Score != y.Score ? x.Score > y.Score
			                          : all[x.Index].Year < all[y.Index].Year;
		});

		// --- Match civs / persons / cities ---
		const Civilization* civ = nullptr;
		int civScore = 0;
		for (const auto& c : m_Regions->All())
		{
			const int s = hits(c.Name) * 2 + hits(c.Summary);
			if (s > civScore) { civScore = s; civ = &c; }
		}
		std::vector<const HistoricalPerson*> persons;
		for (const auto& p : m_People->All())
			if (hits(p.Name) > 0 || hits(p.AlternateName) > 0 ||
			    (cjk && p.AlternateName.find(query) != std::string::npos))
				persons.push_back(&p);
		std::vector<const City*> cities;
		for (const auto& c : m_Cities->All())
			if (hits(c.Name) > 0) cities.push_back(&c);

		// --- Compose ---
		std::string t;
		t += "AI (offline synthesis over the local database)\n\n";

		if (civ && civScore > 0)
		{
			t += civ->Name + " (" +
			     FormatYearRange(civ->FirstYear(), civ->LastYear()) + ")\n";
			t += civ->Summary + "\n\n";
		}
		if (!persons.empty())
		{
			t += "People: ";
			for (size_t i = 0; i < persons.size() && i < 5; ++i)
			{
				if (i) t += ", ";
				t += persons[i]->Name;
				if (!persons[i]->AlternateName.empty())
					t += " (" + persons[i]->AlternateName + ")";
				t += " " + FormatYear(persons[i]->BirthYear) + " - " +
				     FormatYear(persons[i]->DeathYear);
			}
			t += "\n\n";
		}
		if (!cities.empty())
		{
			t += "Places: ";
			for (size_t i = 0; i < cities.size() && i < 5; ++i)
				t += (i ? ", " : "") + cities[i]->Name;
			t += "\n\n";
		}

		for (size_t i = 0; i < ev.size() && i < 8; ++i)
			a.EventRefs.push_back(ev[i].Index);

		// Similar-event suggestions seeded by the best match.
		if (!ev.empty() && !m_Similarity->Empty())
		{
			const auto sims = m_Similarity->TopSimilar(ev.front().Index, 3);
			if (!sims.empty())
			{
				t += "Also similar to '" + all[ev.front().Index].Name + "': ";
				for (size_t i = 0; i < sims.size(); ++i)
				{
					if (i) t += ", ";
					t += all[sims[i].EventIndex].Name;
					a.EventRefs.push_back(sims[i].EventIndex);
				}
				t += "\n";
			}
		}

		if (ev.empty() && !civ && persons.empty() && cities.empty())
			t += "No matches in the local database. Try the Reader for Wikipedia.";

		// De-duplicate refs, preserving order.
		{
			std::unordered_set<int> seen;
			std::vector<int> uniq;
			for (int r : a.EventRefs)
				if (seen.insert(r).second) uniq.push_back(r);
			a.EventRefs = std::move(uniq);
		}

		a.Ok   = true;
		a.Text = std::move(t);
		return a;
	}

} // namespace HistoricalMap
