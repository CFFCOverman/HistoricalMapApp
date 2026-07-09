#include "AiCountryFacts.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace HistoricalMap {

	std::string CountryFactsSystemPrompt(bool zh)
	{
		std::string s =
			"You are a rigorous reference writer inside an interactive world-map "
			"app. Given a present-day country and a baseline of known facts, list "
			"additional accurate, noteworthy facts about it, grouped into these "
			"categories: Geography, Politics, Culture, Economy, History.\n"
			"STRICT OUTPUT FORMAT: one fact per line as\n"
			"CATEGORY | fact sentence\n"
			"where CATEGORY is exactly one of Geography, Politics, Culture, "
			"Economy, History. No numbering, no headers, no extra prose, no JSON. "
			"Give 8-12 lines total, spread across the categories. Keep each fact to "
			"one concise sentence. Do not repeat the baseline facts verbatim. Only "
			"state things you are confident are true; do not invent statistics.";
		s += zh ? " Write each fact in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87), "
		          "but keep the CATEGORY word in English."
		        : " Write in English.";
		return s;
	}

	std::string CountryFactsUserPrompt(const std::string& country, const std::string& known)
	{
		std::string u = "Country: " + country + "\n";
		if (!known.empty())
			u += "Baseline facts already shown (do not repeat these):\n" + known + "\n";
		u += "\nList additional facts now, one per line, in the CATEGORY | fact format.";
		return u;
	}

	static std::string Trim(const std::string& s)
	{
		size_t a = 0, b = s.size();
		while (a < b && std::isspace((unsigned char)s[a])) ++a;
		while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
		return s.substr(a, b - a);
	}

	static std::string CanonCategory(std::string c)
	{
		for (char& ch : c) ch = (char)std::tolower((unsigned char)ch);
		if (c.find("geo") != std::string::npos)     return "Geography";
		if (c.find("polit") != std::string::npos)   return "Politics";
		if (c.find("cultur") != std::string::npos)  return "Culture";
		if (c.find("econ") != std::string::npos)    return "Economy";
		if (c.find("histor") != std::string::npos)  return "History";
		return "Other";
	}

	std::vector<CountryFact> ParseCountryFacts(const std::string& reply)
	{
		std::vector<CountryFact> out;
		std::stringstream ss(reply);
		std::string line;
		while (std::getline(ss, line))
		{
			// Drop code fences and obvious non-fact lines.
			std::string t = Trim(line);
			if (t.empty() || t.rfind("```", 0) == 0) continue;
			const size_t bar = t.find('|');
			if (bar == std::string::npos) continue;
			std::string cat  = Trim(t.substr(0, bar));
			std::string text = Trim(t.substr(bar + 1));
			// Strip a leading bullet/dash if the model added one.
			while (!text.empty() && (text[0] == '-' || text[0] == '*' || text[0] == '.'))
				text = Trim(text.substr(1));
			if (text.empty() || cat.empty()) continue;
			out.push_back({ CanonCategory(cat), text });
			if (out.size() >= 24) break;   // safety cap
		}
		return out;
	}

} // namespace HistoricalMap
