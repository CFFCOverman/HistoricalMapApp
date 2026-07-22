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
		std::string Name;      // readable event (helps understand the topic)
		std::string WikiKey;   // distilled exact English Wikipedia title for search
		bool        AiOnly = false;
	};

	struct ConceptPersonNoun
	{
		int         BirthYear = 0;
		int         DeathYear = 0;
		std::string Name;      // canonical English Wikipedia title of the person
		std::string Kind;      // "organization" or empty/"individual"
		bool        AiOnly = false;
	};

	struct ConceptCountryNoun
	{
		std::string Name;      // canonical English Wikipedia title of the country/polity
		int         StartYear = 0;   // founding year
		int         EndYear   = 0;   // dissolution (0 = still exists)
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
		std::vector<ConceptPersonNoun> People;  // M166: concise person nouns for wiki linking
		std::vector<ConceptCountryNoun> Countries; // M167: concise country nouns for wiki linking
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
			"  \"events\": [ {\"name\": \"a readable event that helps understand the topic (a short phrase, in the summary language)\", \"wiki\": \"the DISTILLED exact ENGLISH Wikipedia article title to look this event up - a NOUN phrase, always English, never a sentence, e.g. 'Battle of Red Cliffs'\", \"year\": <signed int>, \"ai\": <bool>} ],\n"
			"  \"people\": [ {\"name\": \"the exact ENGLISH Wikipedia article title of a key PERSON or ORGANIZATION central to the topic - a name in English, e.g. 'Julius Caesar' or 'Roman Senate', never a sentence\", \"kind\": \"individual OR organization\", \"birthYear\": <signed int; birth for a person, founding year for an organization, 0 if unknown>, \"deathYear\": <signed int; death or dissolution, 0 if unknown or ongoing>, \"ai\": <bool>} ],\n"
			"  \"countries\": [ {\"name\": \"exact ENGLISH Wikipedia title of a real STATE / empire / kingdom / dynasty / polity, e.g. 'Roman Empire' - NEVER an ocean, sea, river, region or geographic feature; always English\", \"startYear\": <signed int; founding, 0 if unknown>, \"endYear\": <signed int; dissolution, 0 if still exists>, \"ai\": <bool>} ]\n"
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
			"give a THOROUGH list of AT LEAST 10 and up to 20 \"events\" - this is "
			"the MOST IMPORTANT output: be comprehensive and NEVER stop at one or two. "
			"Cover the concrete events, battles, treaties, reforms, foundations and "
			"turning points that explain the topic. For EACH event give a readable "
			"\"name\" (a short phrase, in the summary language) AND a distilled "
			"\"wiki\" = its exact ENGLISH Wikipedia article title (a noun, always "
			"English) for lookup. Also give up to 10 \"people\": the "
			"key individuals AND organizations (rulers, thinkers, generals, founders; "
			"plus institutions, empires-as-institutions, churches, companies, leagues, "
			"dynasties, universities) most central to the topic. Set \"kind\" to "
			"\"organization\" for a group or institution, else \"individual\". Name "
			"each by its EXACT English Wikipedia article title, with birth/founding and "
			"death/dissolution years (negative for BCE, 0 if unknown). Also give up "
			"to 20 \"countries\": the states, empires, kingdoms, dynasties or polities "
			"central to the topic - REAL political entities ONLY, NEVER oceans, seas, "
			"rivers, regions or geographic features. Name each by its EXACT English "
			"Wikipedia article title (always English), with founding and dissolution "
			"years (negative for BCE, 0 if unknown/ongoing). Write "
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
			"\"required\":[\"essence\",\"timeline\",\"edges\",\"events\",\"people\",\"countries\"],"
			"\"properties\":{"
			"\"essence\":{\"type\":\"string\"},"
			"\"events\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"name\",\"wiki\",\"year\",\"ai\"],"
			"\"properties\":{"
			"\"name\":{\"type\":\"string\"},"
			"\"wiki\":{\"type\":\"string\"},"
			"\"year\":{\"type\":\"integer\"},"
			"\"ai\":{\"type\":\"boolean\"}}}},"
			"\"people\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"name\",\"kind\",\"birthYear\",\"deathYear\",\"ai\"],"
			"\"properties\":{"
			"\"name\":{\"type\":\"string\"},"
			"\"kind\":{\"type\":\"string\"},"
			"\"birthYear\":{\"type\":\"integer\"},"
			"\"deathYear\":{\"type\":\"integer\"},"
			"\"ai\":{\"type\":\"boolean\"}}}},"
			"\"countries\":{\"type\":\"array\",\"items\":{"
			"\"type\":\"object\",\"additionalProperties\":false,"
			"\"required\":[\"name\",\"startYear\",\"endYear\",\"ai\"],"
			"\"properties\":{"
			"\"name\":{\"type\":\"string\"},"
			"\"startYear\":{\"type\":\"integer\"},"
			"\"endYear\":{\"type\":\"integer\"},"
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
				FindString(obj, "wiki", ev.WikiKey);
				FindBool(obj, "ai", ev.AiOnly);
				if (ev.Name.empty()) continue;
				g.Events.push_back(std::move(ev));
			}
		}

		std::string ppl;
		if (ExtractArray(reply, "people", ppl))
		{
			for (const std::string& obj : SplitObjects(ppl))
			{
				ConceptPersonNoun pn;
				double by = 0, dy = 0;
				FindNumber(obj, "birthYear", by);
				FindNumber(obj, "deathYear", dy);
				pn.BirthYear = (int)by;
				pn.DeathYear = (int)dy;
				FindString(obj, "name", pn.Name);
				FindString(obj, "kind", pn.Kind);
				FindBool(obj, "ai", pn.AiOnly);
				if (pn.Name.empty()) continue;
				g.People.push_back(std::move(pn));
			}
		}

		std::string ctr;
		if (ExtractArray(reply, "countries", ctr))
		{
			for (const std::string& obj : SplitObjects(ctr))
			{
				ConceptCountryNoun cn;
				double sy = 0, ey = 0;
				FindNumber(obj, "startYear", sy);
				FindNumber(obj, "endYear", ey);
				cn.StartYear = (int)sy;
				cn.EndYear = (int)ey;
				FindString(obj, "name", cn.Name);
				FindBool(obj, "ai", cn.AiOnly);
				if (cn.Name.empty()) continue;
				g.Countries.push_back(std::move(cn));
			}
		}

		g.Ok = !g.Timeline.empty() || !g.Edges.empty() || !g.Essence.empty() || !g.Events.empty() || !g.People.empty() || !g.Countries.empty();
		if (!g.Ok) g.Error = "no structured content parsed";
		return g;
	}

	// ------------------------------------------------------------------
	//  M173: STUDY GUIDE - a separate, deeper output. A phased/chaptered
	//  narrative that EXPLAINS a topic (cause -> event -> consequence ->
	//  significance) so it reads like learning, not a scatter of one-liners.
	//  Generated on its own AI call - does NOT touch ConceptGraph or its tabs.
	// ------------------------------------------------------------------
	struct StudyPhase
	{
		std::string Title;
		std::string Years;
		std::string Text;
	};

	inline std::string StudySystemPrompt(bool zh)
	{
		std::string lang = zh ? "Simplified Chinese" : "English";
		return
			"You are a rigorous history tutor writing a STUDY GUIDE that makes a "
			"reader truly UNDERSTAND a topic. Break the TOPIC into 4 to 8 "
			"CHRONOLOGICAL phases/chapters. Output STRICT JSON ONLY - no prose, no "
			"markdown fences:\n"
			"{\"phases\":[{\"title\":\"phase name\",\"years\":\"short year-range "
			"label\",\"text\":\"3 to 6 sentences that EXPLAIN this phase - its cause, "
			"what happened, its consequence, and WHY it matters; teach, do not just "
			"list\"}]}\n"
			"Ground on the reference article when present; you may add well-known "
			"facts from your own knowledge. Be substantive and educational. Write "
			"title and text in " + lang + ".";
	}

	inline std::string StudyUserPrompt(const std::string& subject, const std::string& body)
	{
		std::string ref = body;
		if (ref.size() > 6000) ref = ref.substr(0, 6000);
		std::string u = "TOPIC: " + subject + "\n\nREFERENCE ARTICLE";
		if (ref.empty()) u += " (none - use your own knowledge)";
		u += ":\n" + ref + "\n\nReturn the JSON now.";
		return u;
	}

	inline std::vector<StudyPhase> ParseStudyPhases(const std::string& reply)
	{
		using namespace conceptdetail;
		std::vector<StudyPhase> out;
		std::string arr;
		if (!ExtractArray(reply, "phases", arr)) return out;
		for (const std::string& obj : SplitObjects(arr))
		{
			StudyPhase ph;
			FindString(obj, "title", ph.Title);
			FindString(obj, "years", ph.Years);
			FindString(obj, "text", ph.Text);
			if (ph.Title.empty() && ph.Text.empty()) continue;
			out.push_back(std::move(ph));
		}
		return out;
	}

	// ------------------------------------------------------------------
	//  M174: COMPARE - a reference-class benchmark. Infers the CLASS the topic
	//  is an instance of (rise / fall / revolution / renaissance ...), names
	//  comparable cases, extracts the class's recurring factors, and rates THIS
	//  case against them so the reader sees what is typical vs distinctive.
	//  Separate AI call - does NOT touch ConceptGraph / Study.
	// ------------------------------------------------------------------
	struct CompareFactor
	{
		std::string Name;
		std::string Rating;   // absent | present | dominant (for this case)
		std::string Note;
	};

	struct CompareResult
	{
		std::string ClassName;                 // the inferred class/pattern
		std::vector<std::string>   Cases;      // comparable cases (clickable)
		std::vector<CompareFactor> Factors;
		std::string Synthesis;                 // typical vs distinctive + significance
	};

	inline std::string ComparePromptSystem(bool zh)
	{
		std::string lang = zh ? "Simplified Chinese" : "English";
		return
			"You are a comparative historian. The TOPIC is a historical question or "
			"phenomenon. Do a REFERENCE-CLASS comparison so the reader can judge what "
			"is typical vs distinctive. FIRST infer the general CLASS the topic is an "
			"instance of (e.g. 'the decline of an empire', 'the rise of a dynasty', 'a "
			"revolution', 'a cultural renaissance'), THEN build the comparison. Output "
			"STRICT JSON ONLY - no prose, no fences:\n"
			"{\"class\":\"the class/pattern\",\"cases\":[{\"name\":\"a comparable "
			"case of the SAME class from world history\"}],\"factors\":[{\"name\":\"a "
			"recurring driver of this class\",\"rating\":\"exactly one of: absent, "
			"present, dominant (for THIS case)\",\"note\":\"one line\"}],\"synthesis\":"
			"\"one paragraph: what is TYPICAL vs DISTINCTIVE about this case and its "
			"significance\"}\n"
			"Give 3 to 5 cases and 5 to 8 factors. Write class, note and synthesis in "
			+ lang + "; keep case names canonical.";
	}

	inline std::string ComparePromptUser(const std::string& subject, const std::string& body)
	{
		std::string ref = body;
		if (ref.size() > 4000) ref = ref.substr(0, 4000);
		std::string u = "TOPIC: " + subject + "\n\nREFERENCE ARTICLE";
		if (ref.empty()) u += " (none - use your own knowledge)";
		u += ":\n" + ref + "\n\nReturn the JSON now.";
		return u;
	}

	inline CompareResult ParseCompareResult(const std::string& reply)
	{
		using namespace conceptdetail;
		CompareResult c;
		FindString(reply, "class", c.ClassName);
		FindString(reply, "synthesis", c.Synthesis);
		std::string casesArr;
		if (ExtractArray(reply, "cases", casesArr))
			for (const std::string& obj : SplitObjects(casesArr))
			{
				std::string nm;
				FindString(obj, "name", nm);
				if (!nm.empty()) c.Cases.push_back(nm);
			}
		std::string facArr;
		if (ExtractArray(reply, "factors", facArr))
			for (const std::string& obj : SplitObjects(facArr))
			{
				CompareFactor f;
				FindString(obj, "name", f.Name);
				FindString(obj, "rating", f.Rating);
				FindString(obj, "note", f.Note);
				if (!f.Name.empty()) c.Factors.push_back(std::move(f));
			}
		return c;
	}

} // namespace HistoricalMap
