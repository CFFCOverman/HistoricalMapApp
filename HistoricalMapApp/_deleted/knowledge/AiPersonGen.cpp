#include "AiPersonGen.h"

#include <cstdint>
#include <cstdlib>
#include <sstream>

namespace HistoricalMap {

	// ------------------------------------------------------------------
	//  Prompts
	// ------------------------------------------------------------------
	std::string PersonGenSystemPrompt(bool zh)
	{
		std::string s =
			"You are a rigorous historian populating an interactive world-map app. "
			"Output ONLY a JSON array and nothing else — no prose, no markdown, no "
			"code fences. Each element is an object with EXACTLY these keys: "
			"\"name\" (string, common English name), "
			"\"altName\" (string, native-script name or \"\"), "
			"\"birthYear\" (integer; negative = BCE), "
			"\"deathYear\" (integer; negative = BCE), "
			"\"role\" (string, short descriptor e.g. \"Roman general\"), "
			"\"place\" (string, birthplace city or region), "
			"\"lat\" (number, latitude of that place), "
			"\"lon\" (number, longitude of that place), "
			"\"summary\" (string, one factual sentence). "
			"Include only well-established, well-documented historical people. Never "
			"invent names, dates, or coordinates; if unsure, omit the item. Use the "
			"real modern coordinates of the birthplace.";
		s += zh ? " Write \"summary\" and \"role\" in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87); keep keys and \"name\" in English."
		        : " Write everything in English.";
		return s;
	}

	std::string PersonGenUserPrompt(const std::string& civ, int firstYear, int lastYear,
	                                float centerLat, float centerLon, int count,
	                                const std::vector<std::string>& existingNames)
	{
		std::ostringstream o;
		o << "List up to " << count << " of the most significant, well-documented "
		     "people of \"" << civ << "\" who lived between year " << firstYear
		  << " and " << lastYear << " (negative = BCE), broadly in the region around "
		     "latitude " << centerLat << ", longitude " << centerLon << ".";
		if (!existingNames.empty())
		{
			o << " Do NOT repeat any of these already-known people: ";
			for (size_t i = 0; i < existingNames.size() && i < 40; ++i)
				o << (i ? ", " : "") << existingNames[i];
			o << ".";
		}
		o << " Output the JSON array only.";
		return o.str();
	}

	// ------------------------------------------------------------------
	//  Parsing (same helpers as AiEventGen, kept local)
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
			else if (c == '}') { --depth; if (depth == 0) objs.push_back(reply.substr(objStart, i - objStart + 1)); }
		}
		return objs;
	}

	std::vector<GenPerson> ParseGenPersons(const std::string& reply)
	{
		std::vector<GenPerson> out;
		for (const std::string& obj : SplitObjects(reply))
		{
			GenPerson p;
			if (!FindJsonString(obj, "name", p.Name) || p.Name.empty()) continue;
			double by = 0, dy = 0;
			if (!FindJsonNumber(obj, "birthYear", by)) continue;
			p.BirthYear = (int)by;
			p.DeathYear = FindJsonNumber(obj, "deathYear", dy) ? (int)dy : p.BirthYear;
			FindJsonString(obj, "altName", p.AltName);
			FindJsonString(obj, "role", p.Role);
			FindJsonString(obj, "place", p.Place);
			FindJsonString(obj, "summary", p.Summary);
			double la = 0, lo = 0;
			if (FindJsonNumber(obj, "lat", la) && FindJsonNumber(obj, "lon", lo))
			{
				p.Lat = (float)la; p.Lon = (float)lo; p.HasCoords = true;
			}
			out.push_back(std::move(p));
		}
		return out;
	}

} // namespace HistoricalMap
