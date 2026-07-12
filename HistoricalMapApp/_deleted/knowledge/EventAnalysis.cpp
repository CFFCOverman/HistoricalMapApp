#include "EventAnalysis.h"

#include "EntityExtractor.h"   // GroundHits — the shared Wikidata funnel (M104)
#include "LlmAskClient.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace HistoricalMap {

	// ---------------------------------------------------------------- helpers
	// (File-static JSON scanners, same tolerant style as EntityExtractor's: the
	// model is asked for strict JSON but we parse defensively anyway.)

	static std::string UrlEncode(const std::string& s)
	{
		static const char* hex = "0123456789ABCDEF";
		std::string o;
		o.reserve(s.size() * 3);
		for (unsigned char c : s)
		{
			if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
				o += (char)c;
			else { o += '%'; o += hex[c >> 4]; o += hex[c & 0xF]; }
		}
		return o;
	}

	static size_t JsonStr(const std::string& j, const std::string& key, size_t from, std::string& out)
	{
		out.clear();
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat, from);
		if (k == std::string::npos) return std::string::npos;
		size_t c = j.find(':', k + pat.size());
		if (c == std::string::npos) return std::string::npos;
		size_t q = j.find('"', c);
		if (q == std::string::npos) return std::string::npos;
		for (size_t i = q + 1; i < j.size(); ++i)
		{
			if (j[i] == '\\')
			{
				if (i + 1 >= j.size()) break;
				const char e = j[++i];
				switch (e)
				{
					case 'n':  out += '\n'; break;
					case 't':  out += '\t'; break;
					case 'r':  out += '\r'; break;
					case 'b':  out += '\b'; break;
					case 'f':  out += '\f'; break;
					case '/':  out += '/';  break;
					case '"':  out += '"';  break;
					case '\\': out += '\\'; break;
					case 'u':
					{
						auto hx = [](char c)->int {
							if (c >= '0' && c <= '9') return c - '0';
							if (c >= 'a' && c <= 'f') return c - 'a' + 10;
							if (c >= 'A' && c <= 'F') return c - 'A' + 10;
							return -1; };
						if (i + 4 < j.size())
						{
							int a0 = hx(j[i+1]), a1 = hx(j[i+2]), a2 = hx(j[i+3]), a3 = hx(j[i+4]);
							if (a0 >= 0 && a1 >= 0 && a2 >= 0 && a3 >= 0)
							{
								unsigned cp = (a0<<12)|(a1<<8)|(a2<<4)|a3; i += 4;
								if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 < j.size() && j[i+1]=='\\' && j[i+2]=='u')
								{
									int b0=hx(j[i+3]),b1=hx(j[i+4]),b2=hx(j[i+5]),b3=hx(j[i+6]);
									if (b0>=0&&b1>=0&&b2>=0&&b3>=0)
									{ unsigned lo=(b0<<12)|(b1<<8)|(b2<<4)|b3; cp=0x10000+((cp-0xD800)<<10)+(lo-0xDC00); i+=6; }
								}
								if      (cp < 0x80)    out += (char)cp;
								else if (cp < 0x800) { out += (char)(0xC0|(cp>>6));  out += (char)(0x80|(cp&0x3F)); }
								else if (cp < 0x10000){ out += (char)(0xE0|(cp>>12)); out += (char)(0x80|((cp>>6)&0x3F)); out += (char)(0x80|(cp&0x3F)); }
								else { out += (char)(0xF0|(cp>>18)); out += (char)(0x80|((cp>>12)&0x3F)); out += (char)(0x80|((cp>>6)&0x3F)); out += (char)(0x80|(cp&0x3F)); }
							}
						}
						break;
					}
					default: out += e; break;
				}
				continue;
			}
			if (j[i] == '"') return k;
			out += j[i];
		}
		return std::string::npos;
	}

	static bool JsonNum(const std::string& j, const std::string& key, size_t from, double& out)
	{
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat, from);
		if (k == std::string::npos) return false;
		size_t c = j.find(':', k + pat.size());
		if (c == std::string::npos) return false;
		size_t i = c + 1;
		while (i < j.size() && std::isspace((unsigned char)j[i])) ++i;
		const size_t start = i;
		if (i < j.size() && (j[i] == '-' || j[i] == '+')) ++i;
		bool digits = false;
		while (i < j.size() && (std::isdigit((unsigned char)j[i]) || j[i] == '.' ||
		                        j[i] == 'e' || j[i] == 'E' ||
		                        ((j[i] == '-' || j[i] == '+') && (j[i-1] == 'e' || j[i-1] == 'E'))))
		{
			if (std::isdigit((unsigned char)j[i])) digits = true;
			++i;
		}
		if (!digits) return false;
		out = std::strtod(j.substr(start, i - start).c_str(), nullptr);
		return true;
	}

	// Top-level objects of the JSON array starting at `arrayStart` ('[').
	static std::vector<std::string> SplitObjects(const std::string& j, size_t arrayStart)
	{
		std::vector<std::string> out;
		if (arrayStart == std::string::npos || arrayStart >= j.size() || j[arrayStart] != '[') return out;
		int depth = 0; bool inStr = false; size_t objStart = std::string::npos;
		for (size_t i = arrayStart + 1; i < j.size(); ++i)
		{
			const char c = j[i];
			if (inStr) { if (c == '\\') ++i; else if (c == '"') inStr = false; continue; }
			if (c == '"') inStr = true;
			else if (c == '{') { if (depth++ == 0) objStart = i; }
			else if (c == '}') { if (--depth == 0 && objStart != std::string::npos) out.push_back(j.substr(objStart, i - objStart + 1)); }
			else if (c == ']' && depth == 0) break;
		}
		return out;
	}

	// The '[' that OPENS the value of `"key":[ ... ]`, or npos.
	static size_t ArrayStart(const std::string& j, const std::string& key)
	{
		const std::string pat = "\"" + key + "\"";
		const size_t k = j.find(pat);
		if (k == std::string::npos) return std::string::npos;
		const size_t c = j.find(':', k + pat.size());
		if (c == std::string::npos) return std::string::npos;
		size_t i = c + 1;
		while (i < j.size() && std::isspace((unsigned char)j[i])) ++i;
		return (i < j.size() && j[i] == '[') ? i : std::string::npos;
	}

	static std::string Lower(const std::string& s)
	{
		std::string o = s;
		for (char& ch : o) ch = (char)std::tolower((unsigned char)ch);
		return o;
	}

	// ------------------------------------------------ Wikipedia article fetch
	//
	// RAG grounding: the model's judgement must be based on a real article.
	// Exact title first (following redirects); full-text search as fallback so
	// "Russia Ukraine war" still lands on "Russian invasion of Ukraine".
	// Returns false when neither finds anything — then there is no analysis.

	static bool FetchArticle(const std::string& topic, HttpAbortSlot* http,
	                         std::string& outTitle, std::string& outText)
	{
		auto tryTitle = [&](const std::string& title) -> bool
		{
			const std::string path =
				"/w/api.php?action=query&prop=extracts&explaintext=1&redirects=1"
				"&format=json&formatversion=2&titles=" + UrlEncode(title);
			HttpResponse r;
			if (!HttpsGet(L"en.wikipedia.org", std::wstring(path.begin(), path.end()), r, http))
				return false;
			if (r.Body.find("\"missing\"") != std::string::npos) return false;

			std::string t, x;
			const size_t pages = r.Body.find("\"pages\"");
			if (pages == std::string::npos) return false;
			if (JsonStr(r.Body, "title",   pages, t) == std::string::npos || t.empty()) return false;
			if (JsonStr(r.Body, "extract", pages, x) == std::string::npos || x.empty()) return false;
			outTitle = t;
			outText  = x;
			return true;
		};

		if (tryTitle(topic)) return true;

		// Search fallback: take the top hit's title.
		const std::string spath =
			"/w/api.php?action=query&list=search&srlimit=1&format=json"
			"&formatversion=2&srsearch=" + UrlEncode(topic);
		HttpResponse sr;
		if (!HttpsGet(L"en.wikipedia.org", std::wstring(spath.begin(), spath.end()), sr, http))
			return false;
		std::string best;
		const size_t arr = sr.Body.find("\"search\"");
		if (arr == std::string::npos) return false;
		if (JsonStr(sr.Body, "title", arr, best) == std::string::npos || best.empty())
			return false;
		return tryTitle(best);
	}

	// ------------------------------------------------------------ LLM prompts

	static std::string AnalyzeSystemPrompt()
	{
		return
			"You explain one subject - an event, a person, a civilization, or a\n"
			"city (current or historical) - for an interactive learning globe.\n"
			"Reply with JSON ONLY - one object, no prose, no code fences. Schema:\n"
			"{\"summary\": string,\n"
			" \"development\": string,\n"
			" \"countries\":[{\"name\":string, \"role\":string, \"strength\":number}],\n"
			" \"people\":[{\"title\":string, \"role\":string}],\n"
			" \"related\":[{\"title\":string, \"role\":string}]}\n"
			"Rules:\n"
			"- summary: at most 40 words - the one-paragraph gist.\n"
			"- development: the RICH, STRUCTURED explanation a curious learner\n"
			"  wants - how this subject arose, unfolded, and why it mattered.\n"
			"  Write it as SEVERAL SECTIONS. Each section is a short heading line\n"
			"  ENDING WITH A COLON, then 2-5 sentences (or a few lines each\n"
			"  starting with \"- \"). Separate lines with real newlines (\\n).\n"
			"  Choose headings that fit the subject. For an EVENT: Background,\n"
			"  Key actors / factions, How it unfolded, Why it turned out this way,\n"
			"  Human cost, Consequences, and a Timeline (one \"YEAR - what\" per\n"
			"  line). For a PERSON: Origins, Rise, Key acts, Legacy. For a\n"
			"  CIVILIZATION: Origins, Expansion, Institutions, Decline, Legacy.\n"
			"  For a CITY: Founding, Growth, Turning points, Significance today.\n"
			"  Explicitly CONNECT the key people and related events to one\n"
			"  another and to the subject - show how they link, cause, or\n"
			"  follow each other; the deep answer is about the connections.\n"
			"  300-600 words. Ground every claim in the article; invent nothing.\n"
			"- countries: every country meaningfully involved, most central first,\n"
			"  at most 10. name = the country's exact English Wikipedia title.\n"
			"  role = at most 10 words on its part. strength = your judgement of\n"
			"  how central its involvement is, 0.0..1.0 (1.0 = a principal party).\n"
			"- people: EVERY concrete person you named in development, at most 12.\n"
			"  title = exact English Wikipedia title.\n"
			"- related: EVERY concrete event / treaty / faction / organization /\n"
			"  movement / policy you named in development, at most 14. title =\n"
			"  exact English Wikipedia title.\n"
			"- Do NOT include coordinates or dates anywhere. They are looked up in\n"
			"  a database; anything you invent will be discarded.\n"
			"- Base everything on the provided article text. Do not invent\n"
			"  participants the article does not support.";
	}

	static std::string ChainSystemPrompt()
	{
		return
			"You trace the historical cause-and-effect chain behind one affair,\n"
			"for one country's path into it (or for the affair itself).\n"
			"Reply with JSON ONLY - an array, OLDEST FIRST, 5 to 10 elements:\n"
			"[{\"title\":string, \"link\":string}]\n"
			"Rules:\n"
			"- title = the exact English Wikipedia article title of a concrete,\n"
			"  documented event / treaty / crisis / reform / period.\n"
			"- link = at most 15 words: how this step leads toward the affair.\n"
			"- Chronological order, causes before consequences.\n"
			"- Prefer concrete events over vague eras; every title must exist on\n"
			"  English Wikipedia - omit anything you are unsure of.\n"
			"- Do NOT include coordinates or dates. They are looked up in a\n"
			"  database; anything you invent will be discarded.";
	}

	// ---------------------------------------------------------- EventAnalysis

	EventAnalysis::EventAnalysis(AiConfig cfg)
		: m_Cfg(std::move(cfg))
	{
		if (m_Cfg.Ok()) m_Llm = std::make_unique<LlmAskClient>(m_Cfg);
	}

	EventAnalysis::~EventAnalysis() { Stop(); }

	bool EventAnalysis::Available() const { return m_Cfg.Ok(); }

	void EventAnalysis::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);
		if (m_Thread.joinable()) m_Thread.join();
		m_Cancel.store(false);
		m_Running.store(false);
	}

	void EventAnalysis::AnalyzeAsync(std::string topic,
	                                 std::vector<std::pair<std::string, LatLon>> hints,
	                                 AnalyzeCallback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&EventAnalysis::RunAnalyzeWorker, this,
			std::move(topic), std::move(hints), std::move(cb));
	}

	void EventAnalysis::ChainAsync(std::string topic, std::string country,
	                               std::string context, ChainCallback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&EventAnalysis::RunChainWorker, this,
			std::move(topic), std::move(country), std::move(context), std::move(cb));
	}

	// ------------------------------------------------------- horizontal worker

	void EventAnalysis::RunAnalyzeWorker(std::string topic,
	                                     std::vector<std::pair<std::string, LatLon>> hints,
	                                     AnalyzeCallback cb)
	{
		AnalysisResult res;
		res.Topic    = topic;
		res.Provider = "ai+wikidata";   // M107: judgement by the model

		auto finish = [&]()
		{
			if (m_Cancel.load()) { m_Running.store(false); return; }
			auto payload = std::make_shared<AnalysisResult>(std::move(res));
			auto done    = std::make_shared<AnalyzeCallback>(std::move(cb));
			Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
			m_Running.store(false);
		};

		if (!m_Llm)
		{
			res.Error = "No AI key configured.";
			finish();
			return;
		}

		// 1. The article. No article, no analysis — the model may not free-
		//    associate about an affair we cannot show it.
		std::string title, text;
		if (!FetchArticle(topic, &m_Http, title, text))
		{
			res.Error = "No Wikipedia article found for this topic.";
			finish();
			return;
		}
		res.Topic = title;
		if (text.size() > 12000) text.resize(12000);
		if (m_Cancel.load()) { finish(); return; }

		// 2. Judgement: who, how strongly, in what role.
		const LlmResult lr = m_Llm->Complete(AnalyzeSystemPrompt(),
			"Affair: " + title + "\n\nArticle:\n" + text, &m_Http);
		if (!lr.Ok)
		{
			res.Error = lr.Error.empty() ? "AI request failed." : lr.Error;
			finish();
			return;
		}

		JsonStr(lr.Text, "summary", 0, res.Summary);
		JsonStr(lr.Text, "development", 0, res.Development);

		for (const std::string& obj : SplitObjects(lr.Text, ArrayStart(lr.Text, "countries")))
		{
			AnalysisCountry c;
			if (JsonStr(obj, "name", 0, c.Name) == std::string::npos || c.Name.empty()) continue;
			JsonStr(obj, "role", 0, c.Role);
			double s = 0.0;
			if (JsonNum(obj, "strength", 0, s))
				c.Strength = (float)std::min(1.0, std::max(0.0, s));
			res.Countries.push_back(std::move(c));
			if (res.Countries.size() >= 10) break;
		}

		auto parseHits = [&](const char* key, std::vector<SearchHit>& out, size_t cap)
		{
			for (const std::string& obj : SplitObjects(lr.Text, ArrayStart(lr.Text, key)))
			{
				SearchHit h;
				if (JsonStr(obj, "title", 0, h.Title) == std::string::npos || h.Title.empty()) continue;
				std::string role;
				JsonStr(obj, "role", 0, role);
				h.Snippet  = role;
				h.Channel  = Channel_Ai;      // the SELECTION is the model's judgement
				h.Provider = "analysis";      // grounding appends "+wikidata"
				out.push_back(std::move(h));
				if (out.size() >= cap) break;
			}
		};
		parseHits("people",  res.People,  12);
		parseHits("related", res.Related, 14);

		if (res.Countries.empty() && res.People.empty() && res.Related.empty())
		{
			res.Error = "The model named no usable participants.";
			finish();
			return;
		}
		if (m_Cancel.load()) { finish(); return; }

		// 3. Locations for the countries: main-thread snapshot first (instant,
		//    offline), Wikidata P625 for the misses.
		std::vector<SearchHit> countryMisses;
		for (auto& c : res.Countries)
		{
			const std::string want = Lower(c.Name);
			for (const auto& [name, loc] : hints)
			{
				const std::string have = Lower(name);
				if (have == want ||
				    have.find(want) != std::string::npos ||
				    want.find(have) != std::string::npos)
				{
					c.Location    = loc;
					c.HasLocation = true;
					break;
				}
			}
			if (!c.HasLocation)
			{
				SearchHit h;
				h.Title    = c.Name;
				h.Channel  = Channel_Web;   // grounding decides; no invented coords in play
				h.Provider = "analysis";
				countryMisses.push_back(std::move(h));
			}
		}
		if (!countryMisses.empty() && !m_Cancel.load())
		{
			GroundHits(countryMisses, &m_Http);
			for (const auto& h : countryMisses)
			{
				if (!h.HasCoords) continue;
				const std::string want = Lower(h.Title);
				for (auto& c : res.Countries)
				{
					if (c.HasLocation) continue;
					const std::string have = Lower(c.Name);
					if (have == want ||
					    want.find(have) != std::string::npos ||
					    have.find(want) != std::string::npos)
					{
						c.Location    = LatLon{ h.Lat, h.Lon };
						c.HasLocation = true;
						break;
					}
				}
			}
		}
		if (m_Cancel.load()) { finish(); return; }

		// 4. Ground the people and related entities — the same M104 funnel a
		//    search result goes through, so every node inherits Save / Compare.
		GroundHits(res.People,  &m_Http);
		if (m_Cancel.load()) { finish(); return; }
		GroundHits(res.Related, &m_Http);
		if (m_Cancel.load()) { finish(); return; }

		// 5. The affair's own point on the globe (and its date). Broad topics
		//    (e.g. "Climate change") legitimately have none — fall back to the
		//    strongest located country so the arcs still have an anchor.
		{
			std::vector<SearchHit> self(1);
			self[0].Title    = title;
			self[0].Channel  = Channel_Web;
			self[0].Provider = "analysis";
			GroundHits(self, &m_Http);
			if (self[0].HasCoords)
			{
				res.Epicenter    = LatLon{ self[0].Lat, self[0].Lon };
				res.HasEpicenter = true;
			}
			if (self[0].Year != INT_MIN) res.Year = self[0].Year;
		}
		if (!res.HasEpicenter)
		{
			float best = -1.0f;
			for (const auto& c : res.Countries)
			{
				if (!c.HasLocation || c.Strength <= best) continue;
				best             = c.Strength;
				res.Epicenter    = c.Location;
				res.HasEpicenter = true;
			}
		}

		res.Ok = true;
		HZ_INFO("EventAnalysis: '{}' -> {} countries, {} people, {} related.",
			res.Topic, res.Countries.size(), res.People.size(), res.Related.size());
		finish();
	}

	// --------------------------------------------------------- vertical worker

	void EventAnalysis::RunChainWorker(std::string topic, std::string country,
	                                   std::string context, ChainCallback cb)
	{
		ChainResult res;
		res.Topic   = topic;
		res.Country = country;

		auto finish = [&]()
		{
			if (m_Cancel.load()) { m_Running.store(false); return; }
			auto payload = std::make_shared<ChainResult>(std::move(res));
			auto done    = std::make_shared<ChainCallback>(std::move(cb));
			Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
			m_Running.store(false);
		};

		if (!m_Llm)
		{
			res.Error = "No AI key configured.";
			finish();
			return;
		}

		if (context.size() > 2000) context.resize(2000);
		std::string user = "Affair: " + topic + "\n";
		user += "Country: " + (country.empty() ? std::string("(the affair itself)") : country) + "\n";
		if (!context.empty()) user += "Context:\n" + context + "\n";

		const LlmResult lr = m_Llm->Complete(ChainSystemPrompt(), user, &m_Http);
		if (!lr.Ok)
		{
			res.Error = lr.Error.empty() ? "AI request failed." : lr.Error;
			finish();
			return;
		}

		// Parse [{title, link}] — order is the model's chronology claim; the
		// grounded years will re-sort it with real dates below.
		struct Step { std::string Title, Link; };
		std::vector<Step> steps;
		for (const std::string& obj : SplitObjects(lr.Text, lr.Text.find('[')))
		{
			Step s;
			if (JsonStr(obj, "title", 0, s.Title) == std::string::npos || s.Title.empty()) continue;
			JsonStr(obj, "link", 0, s.Link);
			steps.push_back(std::move(s));
			if (steps.size() >= 10) break;
		}
		if (steps.empty())
		{
			res.Error = "The model produced no usable chain.";
			finish();
			return;
		}
		if (m_Cancel.load()) { finish(); return; }

		// Ground every step. Titles the funnel cannot resolve stay Article /
		// unplaced — visible in the list, absent from the globe. Honest.
		std::vector<SearchHit> hits(steps.size());
		for (size_t i = 0; i < steps.size(); ++i)
		{
			hits[i].Title    = steps[i].Title;
			hits[i].Channel  = Channel_Ai;
			hits[i].Provider = "analysis";
			hits[i].Snippet  = steps[i].Link;
		}
		GroundHits(hits, &m_Http);

		res.Nodes.reserve(hits.size());
		for (size_t i = 0; i < hits.size(); ++i)
		{
			AnalysisChainNode n;
			n.Hit  = std::move(hits[i]);
			n.Link = steps[i].Link;
			res.Nodes.push_back(std::move(n));
		}

		// Real dates outrank the model's ordering; undated nodes keep their
		// model-claimed position relative to each other, after the dated ones.
		std::stable_sort(res.Nodes.begin(), res.Nodes.end(),
			[](const AnalysisChainNode& a, const AnalysisChainNode& b)
			{
				const bool ay = a.Hit.Year != INT_MIN, by = b.Hit.Year != INT_MIN;
				if (ay && by) return a.Hit.Year < b.Hit.Year;
				return ay && !by;   // dated before undated; undated keep order
			});

		res.Ok = true;
		HZ_INFO("EventAnalysis: chain '{}' / '{}' -> {} node(s).",
			res.Topic, res.Country.empty() ? "(self)" : res.Country, res.Nodes.size());
		finish();
	}

	// ------------------------------------------------------ perspectives (M127)

	static std::string PerspectivesSystemPrompt()
	{
		return
			"You judge one affair from TWO OPPOSING SIDES for an interactive globe.\n"
			"The user names the affair and HOW they want it split (their intent):\n"
			"supporters vs opponents, beneficiaries vs harmed, and so on.\n"
			"Reply with JSON ONLY - one object, no prose, no code fences. Schema:\n"
			"{\"side_a\":string, \"side_b\":string,\n"
			" \"evidence\":[{\"side\":\"a\", \"claim\":string, \"title\":string, \"weight\":number}]}\n"
			"Rules:\n"
			"- side_a / side_b: short labels (at most 5 words), named from the\n"
			"  user's intent. side_a is the first/left side of the intent.\n"
			"- evidence: 6 to 14 items total, covering BOTH sides as far as the\n"
			"  facts allow. side is \"a\" or \"b\".\n"
			"- claim: at most 20 words - ONE concrete argument or fact.\n"
			"- title: the exact English Wikipedia article title that documents\n"
			"  the claim (an event, treaty, report, organization, person). Every\n"
			"  title must exist - omit anything you are unsure of.\n"
			"- weight: 0.0..1.0 - how strongly this evidence supports its side.\n"
			"- Base everything on the provided article text. Do not invent facts.\n"
			"- Do NOT include coordinates or dates anywhere - they are looked up\n"
			"  in a database; anything you invent will be discarded.";
	}

	void EventAnalysis::PerspectivesAsync(std::string topic, std::string intent,
	                                      PerspectivesCallback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&EventAnalysis::RunPerspectivesWorker, this,
			std::move(topic), std::move(intent), std::move(cb));
	}

	void EventAnalysis::RunPerspectivesWorker(std::string topic, std::string intent,
	                                          PerspectivesCallback cb)
	{
		PerspectivesResult res;
		res.Topic  = topic;
		res.Intent = intent;

		auto finish = [&]()
		{
			if (m_Cancel.load()) { m_Running.store(false); return; }
			auto payload = std::make_shared<PerspectivesResult>(std::move(res));
			auto done    = std::make_shared<PerspectivesCallback>(std::move(cb));
			Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
			m_Running.store(false);
		};

		if (!m_Llm) { res.Error = "No AI key configured."; finish(); return; }

		// 1. The article — the judgement must be grounded in real text.
		std::string title, text;
		if (!FetchArticle(topic, &m_Http, title, text))
		{
			res.Error = "No Wikipedia article found for this topic.";
			finish();
			return;
		}
		res.Topic = title;
		if (text.size() > 12000) text.resize(12000);
		if (m_Cancel.load()) { finish(); return; }

		// 2. Judgement: the two sides + evidence, along the user's intent.
		if (intent.empty()) intent = "supporters versus opponents";
		res.Intent = intent;
		const LlmResult lr = m_Llm->Complete(PerspectivesSystemPrompt(),
			"Affair: " + title + "\nIntent: " + intent + "\n\nArticle:\n" + text,
			&m_Http);
		if (!lr.Ok)
		{
			res.Error = lr.Error.empty() ? "AI request failed." : lr.Error;
			finish();
			return;
		}

		JsonStr(lr.Text, "side_a", 0, res.SideA);
		JsonStr(lr.Text, "side_b", 0, res.SideB);
		if (res.SideA.empty()) res.SideA = "Side A";
		if (res.SideB.empty()) res.SideB = "Side B";

		for (const std::string& obj : SplitObjects(lr.Text, ArrayStart(lr.Text, "evidence")))
		{
			EvidenceItem e;
			std::string side;
			JsonStr(obj, "side", 0, side);
			e.Side = (Lower(side) == "b") ? 2 : 1;
			if (JsonStr(obj, "title", 0, e.Hit.Title) == std::string::npos || e.Hit.Title.empty())
				continue;
			JsonStr(obj, "claim", 0, e.Claim);
			double w = 0.5;
			if (JsonNum(obj, "weight", 0, w))
				e.Weight = (float)std::min(1.0, std::max(0.0, w));
			e.Hit.Channel  = Channel_Ai;      // the SELECTION is the model's judgement
			e.Hit.Provider = "perspectives";  // grounding appends "+wikidata"
			e.Hit.Snippet  = e.Claim;
			res.Evidence.push_back(std::move(e));
			if (res.Evidence.size() >= 14) break;
		}
		if (res.Evidence.empty())
		{
			res.Error = "The model produced no usable evidence.";
			finish();
			return;
		}
		if (m_Cancel.load()) { finish(); return; }

		// 3. Ground every piece of evidence — the same M104 funnel as a search
		//    result, so each inherits Save / navigation / honesty about gaps.
		{
			std::vector<SearchHit> hits;
			hits.reserve(res.Evidence.size());
			for (const auto& e : res.Evidence) hits.push_back(e.Hit);
			GroundHits(hits, &m_Http);
			for (size_t i = 0; i < hits.size(); ++i)
				res.Evidence[i].Hit = std::move(hits[i]);
		}
		if (m_Cancel.load()) { finish(); return; }

		// 4. The affair's own anchor point, for the globe arcs.
		{
			std::vector<SearchHit> self(1);
			self[0].Title    = title;
			self[0].Channel  = Channel_Web;
			self[0].Provider = "perspectives";
			GroundHits(self, &m_Http);
			if (self[0].HasCoords)
			{
				res.Epicenter    = LatLon{ self[0].Lat, self[0].Lon };
				res.HasEpicenter = true;
			}
		}

		// Strongest evidence first, within each side.
		std::stable_sort(res.Evidence.begin(), res.Evidence.end(),
			[](const EvidenceItem& x, const EvidenceItem& y)
			{
				if (x.Side != y.Side) return x.Side < y.Side;
				return x.Weight > y.Weight;
			});

		res.Ok = true;
		HZ_INFO("EventAnalysis: perspectives '{}' ({}) -> {} evidence item(s).",
			res.Topic, res.Intent, res.Evidence.size());
		finish();
	}

} // namespace HistoricalMap
