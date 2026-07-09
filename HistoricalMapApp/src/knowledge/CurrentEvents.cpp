#include "CurrentEvents.h"

#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <sstream>

namespace HistoricalMap {

	static const char* kMonths[] = {
		"January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December"
	};

	// Percent-encode a UTF-8 segment (unreserved chars pass through).
	static std::string UrlEncode(const std::string& s)
	{
		static const char* hex = "0123456789ABCDEF";
		std::string out;
		for (unsigned char c : s)
		{
			const bool unreserved =
				(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				(c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~';
			if (unreserved) out += (char)c;
			else { out += '%'; out += hex[c >> 4]; out += hex[c & 0xF]; }
		}
		return out;
	}

	int CurrentUtcYear()
	{
		std::time_t now = std::time(nullptr);
		std::tm t{};
#ifdef HZ_PLATFORM_WINDOWS
		gmtime_s(&t, &now);
#else
		t = *std::gmtime(&now);
#endif
		return t.tm_year + 1900;
	}

	std::string BuildCurrentEventsPath(int days)
	{
		if (days < 1) days = 1;
		if (days > 10) days = 10;

		std::time_t now = std::time(nullptr);
		std::string titles;
		for (int i = 0; i < days; ++i)
		{
			std::time_t day = now - (std::time_t)i * 86400;
			std::tm t{};
#ifdef HZ_PLATFORM_WINDOWS
			gmtime_s(&t, &day);
#else
			t = *std::gmtime(&day);
#endif
			std::ostringstream title;
			title << "Portal:Current events/" << (t.tm_year + 1900) << ' '
			      << kMonths[t.tm_mon] << ' ' << t.tm_mday;   // e.g. 2026 July 7
			if (!titles.empty()) titles += "%7C";   // '|' separator
			titles += UrlEncode(title.str());
		}

		return "/w/api.php?action=query&prop=extracts&explaintext=1&exlimit=max"
		       "&redirects=1&format=json&formatversion=2&titles=" + titles;
	}

	std::string CurrentEventsSystemPrompt(bool zh)
	{
		std::string s =
			"You are given the plain text of recent Wikipedia 'Current events' "
			"portal pages. Extract the most globally significant events as a JSON "
			"array and NOTHING else — no prose, no markdown, no code fences. Each "
			"element is an object with EXACTLY these keys: "
			"\"name\" (string, short headline), "
			"\"year\" (integer, the year it occurred), "
			"\"kind\" (string, a short category: conflict, politics, disaster, "
			"science, economy, society, sport), "
			"\"place\" (string, the city or country), "
			"\"lat\" (number), \"lon\" (number), "
			"\"summary\" (string: one sentence on WHAT happened, then a brief "
			"clause on its historical background or why it matters). "
			"Use ONLY events present in the provided text; never invent events, "
			"dates, or coordinates. Give the real coordinates of the named place. "
			"Prefer 10-20 of the most important, de-duplicated items.";
		s += zh ? " Write \"summary\" in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87); keep keys and \"name\" in English."
		        : " Write everything in English.";
		return s;
	}

	std::string CurrentEventsUserPrompt(const std::string& portalText, int year)
	{
		std::ostringstream o;
		o << "The current year is " << year << ". Structure the following recent "
		     "current-events text into the JSON array described. Text:\n\n"
		  << portalText << "\n\nOutput the JSON array only.";
		return o.str();
	}

	static void AppendUtf8(std::string& out, uint32_t cp)
	{
		if (cp < 0x80) out += (char)cp;
		else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
		else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
	}

	// Unescape one "extract":"..." starting the search at `from`; returns the
	// index just past the value, or npos.
	static size_t OneExtract(const std::string& json, size_t from, std::string& out)
	{
		const std::string needle = "\"extract\":\"";
		size_t start = json.find(needle, from);
		if (start == std::string::npos) return std::string::npos;
		out.clear();
		size_t i = start + needle.size();
		while (i < json.size())
		{
			char c = json[i];
			if (c == '"') return i + 1;
			if (c == '\\' && i + 1 < json.size())
			{
				char e = json[i + 1];
				switch (e)
				{
					case 'n': out += '\n'; i += 2; break;
					case 't': out += '\t'; i += 2; break;
					case 'r': i += 2; break;
					case '"': out += '"'; i += 2; break;
					case '\\': out += '\\'; i += 2; break;
					case '/': out += '/'; i += 2; break;
					case 'u':
						if (i + 5 < json.size())
						{
							uint32_t cp = (uint32_t)std::strtoul(json.substr(i + 2, 4).c_str(), nullptr, 16);
							if (cp >= 0xD800 && cp <= 0xDBFF && i + 11 < json.size() &&
							    json[i + 6] == '\\' && json[i + 7] == 'u')
							{
								uint32_t lo = (uint32_t)std::strtoul(json.substr(i + 8, 4).c_str(), nullptr, 16);
								cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
								i += 12;
							}
							else i += 6;
							AppendUtf8(out, cp);
						}
						else i += 2;
						break;
					default: out += e; i += 2; break;
				}
				continue;
			}
			out += c;
			++i;
		}
		return std::string::npos;
	}

	std::string ConcatExtracts(const std::string& apiJson)
	{
		std::string all;
		size_t pos = 0;
		std::string one;
		size_t next;
		while ((next = OneExtract(apiJson, pos, one)) != std::string::npos)
		{
			if (!one.empty()) { all += one; all += "\n\n"; }
			pos = next;
		}
		return all;
	}

} // namespace HistoricalMap
