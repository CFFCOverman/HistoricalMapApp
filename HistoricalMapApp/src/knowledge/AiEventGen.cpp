#include "AiEventGen.h"

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <sstream>

namespace HistoricalMap {

	// ------------------------------------------------------------------
	//  Prompts
	// ------------------------------------------------------------------
	std::string EventGenSystemPrompt(bool zh)
	{
		std::string s =
			"You are a rigorous historian populating an interactive world-map app. "
			"Output ONLY a JSON array and nothing else — no prose, no markdown, no "
			"code fences. Each array element is an object with EXACTLY these keys: "
			"\"name\" (string, short title), "
			"\"year\" (integer; negative = BCE), "
			"\"kind\" (string; one of: event, invention, discovery, work, monument, "
			"institution, idea, treaty), "
			"\"place\" (string, the city or region), "
			"\"lat\" (number, latitude of that place), "
			"\"lon\" (number, longitude of that place), "
			"\"summary\" (string, one factual sentence). "
			"Cover not just battles and politics but the full range of significant "
			"facts: inventions, scientific discoveries, landmark works of art or "
			"literature, monuments, institutions, influential ideas, and treaties. "
			"Include only well-established, well-documented facts. Never invent "
			"names, dates, or coordinates; if you are unsure, omit the item. Use the "
			"real modern coordinates of the named place.";
		s += zh ? " Write \"summary\" in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87); keep keys and \"name\" in English."
		        : " Write everything in English.";
		return s;
	}

	std::string EventGenUserPrompt(const std::string& civ, int firstYear, int lastYear,
	                               float centerLat, float centerLon, int count,
	                               const std::vector<std::string>& existingNames)
	{
		std::ostringstream o;
		o << "List up to " << count << " of the most significant, well-documented "
		     "events and facts (battles, politics, inventions, discoveries, works, "
		     "monuments, institutions, ideas, treaties) of \"" << civ
		  << "\" between year " << firstYear << " and "
		  << lastYear << " (negative = BCE). They took place broadly in the region "
		     "around latitude " << centerLat << ", longitude " << centerLon << ".";
		if (!existingNames.empty())
		{
			o << " Do NOT repeat any of these already-known events: ";
			for (size_t i = 0; i < existingNames.size() && i < 40; ++i)
				o << (i ? ", " : "") << existingNames[i];
			o << ".";
		}
		o << " Output the JSON array only.";
		return o.str();
	}

	// ------------------------------------------------------------------
	//  Parsing (tolerant)
	// ------------------------------------------------------------------
	static void AppendUtf8(std::string& out, uint32_t cp)
	{
		if (cp < 0x80) out += (char)cp;
		else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
		else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
		else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
	}

	static bool FindJsonString(const std::string& json, const std::string& key, std::string& out)
	{
		const std::string needle = "\"" + key + "\"";
		size_t k = json.find(needle);
		if (k == std::string::npos) return false;
		size_t c = json.find(':', k + needle.size());
		if (c == std::string::npos) return false;
		size_t q = json.find('"', c + 1);
		if (q == std::string::npos) return false;
		out.clear();
		size_t i = q + 1;
		while (i < json.size())
		{
			char ch = json[i];
			if (ch == '"') return true;
			if (ch == '\\' && i + 1 < json.size())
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
			out += ch;
			++i;
		}
		return false;
	}

	static bool FindJsonNumber(const std::string& json, const std::string& key, double& out)
	{
		const std::string needle = "\"" + key + "\"";
		size_t k = json.find(needle);
		if (k == std::string::npos) return false;
		size_t c = json.find(':', k + needle.size());
		if (c == std::string::npos) return false;
		size_t i = c + 1;
		while (i < json.size() && (json[i] == ' ' || json[i] == '\t' || json[i] == '\n')) ++i;
		size_t start = i;
		while (i < json.size())
		{
			char ch = json[i];
			if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' ||
			    ch == 'e' || ch == 'E') ++i;
			else break;
		}
		if (i == start) return false;
		out = std::strtod(json.substr(start, i - start).c_str(), nullptr);
		return true;
	}

	// Split the top-level objects out of the first [...] block in `reply`.
	static std::vector<std::string> SplitObjects(const std::string& reply)
	{
		std::vector<std::string> objs;
		const size_t lb = reply.find('[');
		const size_t rb = reply.rfind(']');
		if (lb == std::string::npos || rb == std::string::npos || rb < lb) return objs;

		int depth = 0; bool inStr = false, esc = false; size_t objStart = 0;
		for (size_t i = lb + 1; i < rb; ++i)
		{
			char c = reply[i];
			if (inStr)
			{
				if (esc) esc = false;
				else if (c == '\\') esc = true;
				else if (c == '"') inStr = false;
				continue;
			}
			if (c == '"') { inStr = true; continue; }
			if (c == '{') { if (depth == 0) objStart = i; ++depth; }
			else if (c == '}')
			{
				--depth;
				if (depth == 0) objs.push_back(reply.substr(objStart, i - objStart + 1));
			}
		}
		return objs;
	}

	std::vector<GenEvent> ParseGenEvents(const std::string& reply)
	{
		std::vector<GenEvent> out;
		for (const std::string& obj : SplitObjects(reply))
		{
			GenEvent e;
			if (!FindJsonString(obj, "name", e.Name) || e.Name.empty()) continue;
			double y = 0;
			if (!FindJsonNumber(obj, "year", y)) continue;
			e.Year = (int)y;
			FindJsonString(obj, "summary", e.Summary);
			FindJsonString(obj, "place", e.Place);
			FindJsonString(obj, "kind", e.Kind);
			double la = 0, lo = 0;
			if (FindJsonNumber(obj, "lat", la) && FindJsonNumber(obj, "lon", lo))
			{
				e.Lat = (float)la; e.Lon = (float)lo; e.HasCoords = true;
			}
			out.push_back(std::move(e));
		}
		return out;
	}

} // namespace HistoricalMap
