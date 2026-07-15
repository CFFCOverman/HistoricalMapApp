#pragma once

// ConceptLens (M150) — turn ANY concept into a compact, structured view:
//   - a one/two sentence "essence" (distillation),
//   - a chronological TIMELINE of the major milestones,
//   - a relation EDGE LIST (from -> to : relation) that the layer expands into
//     a collapsible tree rooted at the concept.
//
// Grounding: the layer feeds the fetched Wikipedia article as reference; the
// model may add facts from its own knowledge but must flag them ("ai": true)
// so the UI can mark them "unverified". Transport is the shared LlmAskClient.
//
// Header-only on purpose: no new .cpp, so a plain Build picks it up (no project
// regeneration). Parsing mirrors AiEventGen's tolerant hand JSON scan.

#include <string>
#include <vector>
#include <cstdint>
#include <cstdlib>
#include <cctype>

namespace HistoricalMap {

	struct ConceptMilestone
	{
		int         Year = 0;      // integer year for the timeline bar
		std::string Date;          // human label, e.g. "2020-03" or "313 CE"
		std::string Title;
		std::string Summary;
		bool        AiOnly = false;
	};

	struct ConceptEdge
	{
		std::string From;
		std::string To;
		std::string Rel;
		bool        AiOnly = false;
	};

	struct ConceptEventNoun
	{
		int         Year = 0;
		std::string Name;      // short, canonical, Wikipedia-matchable event title
		bool        AiOnly = false;
	};

	struct ConceptGraph
	{
		bool        Ok = false;
		std::string Subject;
		std::string Essence;
		std::vector<ConceptMilestone> Timeline;
		std::vector<ConceptEdge>      Edges;
		std::vector<ConceptEventNoun> Events;   // M165: concise event nouns for wiki linking
		std::string Error;
	};

	// ------------------------------------------------------------------
	//  Prompts
	// ------------------------------------------------------------------
	inline std::string ConceptSystemPrompt(bool zh)
	{
		std::string lang = zh ? "Simplified Chinese" : "English";
		return
			"You are a rigorous knowledge cartographer. Given a TOPIC and an "
			"optional reference article, output STRICT JSON ONLY - no prose, no "
			"markdown fences. Use EXACTLY these keys:\n"
			"{\n"
			"  \"essence\": \"one or two sentence distillation of what this "
			"concept fundamentally is\",\n"
			"  \"timeline\": [ {\"year\": <signed int, NEGATIVE for BCE e.g. 10 BCE = -10>, "
			"\"date\": \"short date label\", "
			"\"title\": \"short\", \"summary\": \"1-2 sentences\", \"ai\": <bool>} ],\n"
			"  \"edges\": [ {\"from\": \"node\", \"to\": \"related node\", "
			"\"rel\": \"short relation\", \"ai\": <bool>} ],\n"
			"  \"events\": [ {\"name\": \"the exact ENGLISH Wikipedia article title of a key event - a short English NOUN phrase, ALWAYS in English even when the summary is another language, never a sentence, e.g. 'Battle of Hastings'\", \"year\": <signed int>, \"ai\": <bool>} ]\n"
			"}\n"
			"The \"year\" MUST be a signed integer: NEGATIVE for BCE (476 BCE -> "
			"-476), positive for CE - never write a BCE year as a positive number. "
			"Keep milestones inside the concept's OWN era; do not add tangential "
			"far-off dates that would stretch the timeline. "
			"Rules: give up to 12 major, chronological timeline milestones and up "
			"to 16 edges. Ground every fact on the reference article when it is "
			"present; set \"ai\":true for anything you add from your own knowledge "
			"beyond the article, else \"ai\":false. Root the edges at the TOPIC "
			"itself (at least a few edges must have the topic as \"from\"). Keep "
			"node names short and canonical so they can match map elements. Also "
			"give up to 10 \"events\": the concrete events, battles, treaties or "
			"foundations most central to the topic, each named by its EXACT "
			"ENGLISH Wikipedia article title (a short English noun phrase, always English even in other-language mode, NOT a sentence) so it "
			"can be looked up precisely. Write "
			"essence, title, summary and rel in " + lang + ".";
	}

	// M152: OpenAI-compatible "response_format" value that pins the reply to
	// this exact structure (essence + timeline[] + edges[]). Both Ollama
	// (v0.5+) and LM Studio honour json_schema and constrain decoding at the
	// grammar level, so the local model physically cannot emit malformed JSON.
	inline std::string ConceptResponseFormat()
	{
		return
			"{\"type\":\"json_schema\",\"json_schema\":{"
			"\"name\":\"concept_graph\",\"strict\":true,\"schema\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"essence\",\"timeline\",\"edges\",\"events\"],"
			"\"properties\":{"
			"\"essence\":{\"type\":\"string\"},"
			"\"events\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"name\",\"year\",\"ai\"],"
			"\"properties\":{"
			"\"name\":{\"type\":\"string\"},"
			"\"year\":{\"type\":\"integer\"},"
			"\"ai\":{\"type\":\"boolean\"}}}},"
			"\"timeline\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"year\",\"date\",\"title\",\"summary\",\"ai\"],"
			"\"properties\":{"
			"\"year\":{\"type\":\"integer\"},"
			"\"date\":{\"type\":\"string\"},"
			"\"title\":{\"type\":\"string\"},"
			"\"summary\":{\"type\":\"string\"},"
			"\"ai\":{\"type\":\"boolean\"}}}},"
			"\"edges\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"from\",\"to\",\"rel\",\"ai\"],"
			"\"properties\":{"
			"\"from\":{\"type\":\"string\"},"
			"\"to\":{\"type\":\"string\"},"
			"\"rel\":{\"type\":\"string\"},"
			"\"ai\":{\"type\":\"boolean\"}}}}"
			"}}}}";
	}

	inline std::string ConceptUserPrompt(const std::string& subject,
	                                     const std::string& wikiBody)
	{
		std::string ref = wikiBody;
		if (ref.size() > 6000) ref = ref.substr(0, 6000);   // keep tokens sane
		std::string u = "TOPIC: " + subject + "\n\nREFERENCE ARTICLE";
		if (ref.empty()) u += " (none - use your own knowledge, mark all \"ai\":true)";
		u += ":\n" + ref + "\n\nReturn the JSON now.";
		return u;
	}

	// ------------------------------------------------------------------
	//  Parsing (tolerant, header-only)
	// ------------------------------------------------------------------
	namespace conceptdetail {

		inline void AppendUtf8(std::string& out, uint32_t cp)
		{
			if (cp < 0x80) out += (char)cp;
			else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
			else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
			else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
		}

		inline bool FindString(const std::string& json, const std::string& key, std::string& out)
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

		inline bool FindNumber(const std::string& json, const std::string& key, double& out)
		{
			const std::string needle = "\"" + key + "\"";
			size_t k = json.find(needle);
			if (k == std::string::npos) return false;
			size_t c = json.find(':', k + needle.size());
			if (c == std::string::npos) return false;
			size_t i = c + 1;
			while (i < json.size() && std::isspace((unsigned char)json[i])) ++i;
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

		inline bool FindBool(const std::string& json, const std::string& key, bool& out)
		{
			const std::string needle = "\"" + key + "\"";
			size_t k = json.find(needle);
			if (k == std::string::npos) return false;
			size_t c = json.find(':', k + needle.size());
			if (c == std::string::npos) return false;
			size_t i = c + 1;
			while (i < json.size() && std::isspace((unsigned char)json[i])) ++i;
			if (json.compare(i, 4, "true") == 0)  { out = true;  return true; }
			if (json.compare(i, 5, "false") == 0) { out = false; return true; }
			return false;
		}

		// Pull the [...] array that follows "key". Bracket- and string-aware.
		inline bool ExtractArray(const std::string& json, const std::string& key, std::string& out)
		{
			const std::string needle = "\"" + key + "\"";
			size_t k = json.find(needle);
			if (k == std::string::npos) return false;
			size_t lb = json.find('[', k + needle.size());
			if (lb == std::string::npos) return false;
			int depth = 0; bool inStr = false, esc = false;
			for (size_t i = lb; i < json.size(); ++i)
			{
				char c = json[i];
				if (inStr)
				{
					if (esc) esc = false;
					else if (c == '\\') esc = true;
					else if (c == '"') inStr = false;
					continue;
				}
				if (c == '"') { inStr = true; continue; }
				if (c == '[') ++depth;
				else if (c == ']') { --depth; if (depth == 0) { out = json.substr(lb, i - lb + 1); return true; } }
			}
			return false;
		}

		// Split top-level {...} objects out of a [...] block.
		inline std::vector<std::string> SplitObjects(const std::string& block)
		{
			std::vector<std::string> objs;
			const size_t lb = block.find('[');
			const size_t rb = block.rfind(']');
			if (lb == std::string::npos || rb == std::string::npos || rb < lb) return objs;
			int depth = 0; bool inStr = false, esc = false; size_t objStart = 0;
			for (size_t i = lb + 1; i < rb; ++i)
			{
				char c = block[i];
				if (inStr)
				{
					if (esc) esc = false;
					else if (c == '\\') esc = true;
					else if (c == '"') inStr = false;
					continue;
				}
				if (c == '"') { inStr = true; continue; }
				if (c == '{') { if (depth == 0) objStart = i; ++depth; }
				else if (c == '}') { --depth; if (depth == 0) objs.push_back(block.substr(objStart, i - objStart + 1)); }
			}
			return objs;
		}

	} // namespace conceptdetail

	inline ConceptGraph ParseConceptGraph(const std::string& reply, const std::string& subject)
	{
		using namespace conceptdetail;
		ConceptGraph g;
		g.Subject = subject;

		FindString(reply, "essence", g.Essence);

		std::string tl;
		if (ExtractArray(reply, "timeline", tl))
		{
			for (const std::string& obj : SplitObjects(tl))
			{
				ConceptMilestone m;
				double y = 0;
				FindNumber(obj, "year", y);
				m.Year = (int)y;
				FindString(obj, "date", m.Date);
				// Defensive (M156): the model sometimes writes a BCE year as a
				// positive number ("10 BCE" -> 10). If the date marks BC/BCE and
				// the year came back positive, flip its sign so the timeline axis
				// places it correctly instead of blowing up the span.
				if (m.Year > 0 && (m.Date.find("BCE") != std::string::npos ||
				                   m.Date.find("BC")  != std::string::npos ||
				                   m.Date.find("bce") != std::string::npos))
					m.Year = -m.Year;
				FindString(obj, "title", m.Title);
				FindString(obj, "summary", m.Summary);
				FindBool(obj, "ai", m.AiOnly);
				if (m.Title.empty() && m.Summary.empty()) continue;
				g.Timeline.push_back(std::move(m));
			}
		}

		std::string eg;
		if (ExtractArray(reply, "edges", eg))
		{
			for (const std::string& obj : SplitObjects(eg))
			{
				ConceptEdge e;
				FindString(obj, "from", e.From);
				FindString(obj, "to", e.To);
				FindString(obj, "rel", e.Rel);
				FindBool(obj, "ai", e.AiOnly);
				if (e.From.empty() || e.To.empty()) continue;
				g.Edges.push_back(std::move(e));
			}
		}

		std::string evs;
		if (ExtractArray(reply, "events", evs))
		{
			for (const std::string& obj : SplitObjects(evs))
			{
				ConceptEventNoun ev;
				double y = 0;
				FindNumber(obj, "year", y);
				ev.Year = (int)y;
				FindString(obj, "name", ev.Name);
				FindBool(obj, "ai", ev.AiOnly);
				if (ev.Name.empty()) continue;
				g.Events.push_back(std::move(ev));
			}
		}

		g.Ok = !g.Timeline.empty() || !g.Edges.empty() || !g.Essence.empty() || !g.Events.empty();
		if (!g.Ok) g.Error = "no structured content parsed";
		return g;
	}

} // namespace HistoricalMap
