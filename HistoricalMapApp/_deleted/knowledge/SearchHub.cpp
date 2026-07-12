#include "SearchHub.h"

#include "LlmAskClient.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace HistoricalMap {

	const char* HitKindName(HitKind k)
	{
		switch (k)
		{
			case HitKind::City:    return "city";
			case HitKind::Event:   return "event";
			case HitKind::Person:  return "person";
			case HitKind::Region:  return "region";
			case HitKind::Country: return "country";
			case HitKind::Policy:  return "policy";
			case HitKind::Organization: return "organization";   // M143
			default:               return "article";
		}
	}

	// ---------------------------------------------------------------- helpers

	static std::string UrlEncode(const std::string& s)
	{
		static const char* hex = "0123456789ABCDEF";
		std::string o;
		o.reserve(s.size() * 3);
		for (unsigned char c : s)
		{
			if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
				o += (char)c;
			else
			{
				o += '%';
				o += hex[c >> 4];
				o += hex[c & 0xF];
			}
		}
		return o;
	}

	static std::string Lower(std::string s)
	{
		for (auto& c : s) c = (char)std::tolower((unsigned char)c);
		return s;
	}

	// Decode the subset of JSON string escapes Wikipedia/Google actually emit.
	static std::string JsonUnescape(const std::string& in)
	{
		std::string o;
		o.reserve(in.size());
		for (size_t i = 0; i < in.size(); ++i)
		{
			if (in[i] != '\\' || i + 1 >= in.size()) { o += in[i]; continue; }
			switch (in[++i])
			{
				case 'n': o += '\n'; break;
				case 't': o += '\t'; break;
				case 'r': break;
				case 'u':
				{
					if (i + 4 >= in.size()) break;
					const unsigned cp = (unsigned)std::strtoul(in.substr(i + 1, 4).c_str(), nullptr, 16);
					i += 4;
					// Minimal UTF-8 encode (BMP only; surrogate pairs pass through
					// as replacement, which is fine for snippets).
					if (cp < 0x80) o += (char)cp;
					else if (cp < 0x800)
					{
						o += (char)(0xC0 | (cp >> 6));
						o += (char)(0x80 | (cp & 0x3F));
					}
					else if (cp >= 0xD800 && cp <= 0xDFFF) o += '?';
					else
					{
						o += (char)(0xE0 | (cp >> 12));
						o += (char)(0x80 | ((cp >> 6) & 0x3F));
						o += (char)(0x80 | (cp & 0x3F));
					}
					break;
				}
				default: o += in[i]; break;
			}
		}
		return o;
	}

	// Find "key":"value" starting at `from`. Returns npos when absent.
	static size_t FindJsonString(const std::string& j, const std::string& key,
	                             size_t from, std::string& out)
	{
		out.clear();
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat, from);
		if (k == std::string::npos) return std::string::npos;
		size_t c = j.find(':', k + pat.size());
		if (c == std::string::npos) return std::string::npos;
		size_t q = j.find('"', c);
		if (q == std::string::npos) return std::string::npos;
		std::string raw;
		for (size_t i = q + 1; i < j.size(); ++i)
		{
			if (j[i] == '\\') { raw += j[i]; if (i + 1 < j.size()) raw += j[++i]; continue; }
			if (j[i] == '"') { out = JsonUnescape(raw); return k; }
			raw += j[i];
		}
		return std::string::npos;
	}

	// Find "key": <number> starting at `from`. Handles ints and floats, signed.
	static bool FindJsonNumber(const std::string& j, const std::string& key,
	                           size_t from, size_t limit, double& out)
	{
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat, from);
		if (k == std::string::npos || k >= limit) return false;
		size_t c = j.find(':', k + pat.size());
		if (c == std::string::npos) return false;
		size_t i = c + 1;
		while (i < j.size() && std::isspace((unsigned char)j[i])) ++i;
		size_t start = i;
		if (i < j.size() && (j[i] == '-' || j[i] == '+')) ++i;
		bool digits = false;
		while (i < j.size() && (std::isdigit((unsigned char)j[i]) || j[i] == '.' || j[i] == 'e' || j[i] == 'E' ||
		                        ((j[i] == '-' || j[i] == '+') && (j[i - 1] == 'e' || j[i - 1] == 'E'))))
		{
			if (std::isdigit((unsigned char)j[i])) digits = true;
			++i;
		}
		if (!digits) return false;
		out = std::strtod(j.substr(start, i - start).c_str(), nullptr);
		return true;
	}

	// Split the top-level objects of a JSON array that begins at `arrayStart`
	// (which must point at '['). Returns each object's substring.
	static std::vector<std::string> SplitJsonObjects(const std::string& j, size_t arrayStart)
	{
		std::vector<std::string> out;
		if (arrayStart == std::string::npos || arrayStart >= j.size() || j[arrayStart] != '[')
			return out;
		int depth = 0;
		bool inStr = false;
		size_t objStart = std::string::npos;
		for (size_t i = arrayStart + 1; i < j.size(); ++i)
		{
			const char c = j[i];
			if (inStr)
			{
				if (c == '\\') ++i;
				else if (c == '"') inStr = false;
				continue;
			}
			if (c == '"') { inStr = true; continue; }
			if (c == '{') { if (depth == 0) objStart = i; ++depth; }
			else if (c == '}')
			{
				if (--depth == 0 && objStart != std::string::npos)
					out.push_back(j.substr(objStart, i - objStart + 1));
			}
			else if (c == ']' && depth == 0) break;
		}
		return out;
	}

	// Strip HTML tags (Google snippets and wiki search snippets contain <b>...).
	static std::string StripTags(const std::string& s)
	{
		std::string o;
		bool in = false;
		for (char c : s)
		{
			if (c == '<') in = true;
			else if (c == '>') in = false;
			else if (!in) o += c;
		}
		return o;
	}

	// ------------------------------------------------------------ heuristics

	int GuessYear(const std::string& text)
	{
		// Pass 1: a parenthesised life span or a "born ... died" range —
		// "(1809–1882)". The first number is the one we want.
		// Pass 2: "in 1453" / "founded in 753 BC" / "由 1453 年".
		// We scan for digit runs of 1-4 and score them by nearby context.
		const std::string low = Lower(text);
		int best = INT_MIN;
		int bestScore = 0;

		for (size_t i = 0; i < low.size();)
		{
			if (!std::isdigit((unsigned char)low[i])) { ++i; continue; }
			size_t j = i;
			while (j < low.size() && std::isdigit((unsigned char)low[j])) ++j;
			const size_t len = j - i;
			if (len == 0 || len > 4) { i = j; continue; }

			int val = std::atoi(low.substr(i, len).c_str());
			if (val == 0) { i = j; continue; }

			// BC/BCE within the next few characters flips the sign.
			const std::string tail = low.substr(j, 6);
			const bool bc = tail.find("bc") != std::string::npos ||
			                tail.find("bce") != std::string::npos;
			if (bc) val = -val;
			else if (len < 3) { i = j; continue; }   // "12" alone is not a year

			// Context scoring: prefer numbers introduced by a year-ish word.
			const size_t back = i >= 14 ? i - 14 : 0;
			const std::string lead = low.substr(back, i - back);
			int score = 1;
			if (bc) score += 3;
			if (lead.find(" in ")      != std::string::npos) score += 2;
			if (lead.find("founded")   != std::string::npos) score += 4;
			if (lead.find("born")      != std::string::npos) score += 4;
			if (lead.find("established")!= std::string::npos) score += 4;
			if (i > 0 && low[i - 1] == '(') score += 3;

			if (score > bestScore) { bestScore = score; best = val; }
			i = j;
		}
		// Reject implausible "years" that are really populations or areas.
		if (best != INT_MIN && (best > 2100 || best < -4000)) return INT_MIN;
		return best;
	}

	// Match `w` only at word boundaries. Without this the role "king" matches
	// inside "kingdom", and every kingdom gets classified as a person ("The
	// Kingdom of Mutapa was a kingdom..."). Same trap for monk/monkey.
	static bool ContainsWord(const std::string& hay, const std::string& w)
	{
		size_t p = 0;
		while ((p = hay.find(w, p)) != std::string::npos)
		{
			const bool leftOk  = (p == 0) || !std::isalpha((unsigned char)hay[p - 1]);
			const size_t e     = p + w.size();
			const bool rightOk = (e >= hay.size()) || !std::isalpha((unsigned char)hay[e]);
			if (leftOk && rightOk) return true;
			++p;
		}
		return false;
	}

	HitKind ClassifyExtract(const std::string& title, const std::string& extract)
	{
		const std::string t = Lower(title);
		const std::string x = Lower(extract);
		if (x.empty()) return HitKind::Article;

		// Only look at the first sentence-ish window: Wikipedia's lede states
		// what the subject *is* ("X was a Roman emperor"). Later sentences
		// mention cities and wars regardless of the subject.
		const std::string lede = x.substr(0, std::min<size_t>(x.size(), 260));

		auto has = [&](const char* s) { return lede.find(s) != std::string::npos; };

		// Policy FIRST. A treaty or an act is not a battle, but "Treaty of
		// Versailles" would otherwise be swallowed by the "treaty of" event rule
		// below. Generic nouns ("act", "code") are only trusted in the TITLE —
		// in running prose "act" and "reform" appear constantly.
		{
			// Unambiguous instrument nouns: trustworthy anywhere. ("Magna Carta"
			// never says "charter" in its title, only in the lede.)
			static const char* strongWords[] = {
				"edict", "decree", "proclamation", "charter", "concordat",
				"ordinance", "constitution", "doctrine", "amendment",
			};
			for (const char* p : strongWords)
				if (ContainsWord(t, p) || ContainsWord(lede, p)) return HitKind::Policy;

			// Ambiguous in prose ("the act of", "a policy of appeasement"), so
			// only trusted in the title: "Civil Rights Act of 1964".
			static const char* weakWords[] = { "act", "policy", "bull" };
			for (const char* p : weakWords)
				if (ContainsWord(t, p)) return HitKind::Policy;

			static const char* policyPhrase[] = {
				"treaty of", "peace of", "code of", "pact of", "concordat",
			};
			for (const char* p : policyPhrase)
				if (t.find(p) != std::string::npos) return HitKind::Policy;

			static const char* policyLede[] = {
				" was a treaty", " is a treaty", " was a law", " is a law",
				" was an act", " is a policy", " was a policy", " was a decree",
				" was a peace treaty", " was an agreement", " is an agreement",
			};
			for (const char* p : policyLede)
				if (lede.find(p) != std::string::npos) return HitKind::Policy;
		}

		// Person: a birth-death parenthetical, or an explicit role noun.
		if (has(" was a ") || has(" was an ") || has(" is a ") || has(" is an ") ||
		    has(" was the ") || has(" is the "))
		{
			static const char* roles[] = {
				"emperor", "king", "queen", "pharaoh", "sultan", "caliph", "tsar",
				"philosopher", "general", "statesman", "poet", "painter", "composer",
				"scientist", "mathematician", "physicist", "astronomer", "explorer",
				"politician", "president", "prime minister", "monk", "prophet",
				"historian", "physician", "writer", "playwright", "sculptor",
			};
			for (const char* r : roles)
				if (ContainsWord(lede, r)) return HitKind::Person;
		}

		// Event: battles, wars, treaties, sieges, revolutions.
		static const char* events[] = {
			"battle of", "siege of", "treaty of", "war of", " war (", "revolution",
			"massacre", "uprising", "rebellion", "conquest of", "fall of",
			"assassination", "eruption", "earthquake", "plague", "council of",
		};
		for (const char* e : events)
			if (t.find(e) != std::string::npos || lede.find(e) != std::string::npos)
				return HitKind::Event;

		// City: settlement nouns.
		static const char* cities[] = {
			" is a city", " was a city", " is the capital", " was the capital",
			" is a town", " was a town", "metropolis", " is a municipality",
			"archaeological site", " was an ancient city", " is a port city",
		};
		for (const char* c : cities)
			if (lede.find(c) != std::string::npos) return HitKind::City;

		// Modern country BEFORE historical region — "France is a country in
		// Western Europe" must not be filed next to the Achaemenid Empire.
		// Present tense is the tell: a country still exists.
		static const char* countries[] = {
			" is a country", " is a sovereign state", " is a landlocked country",
			" is an island country", " is a nation", " is a republic",
			" is a constitutional monarchy", " is a federal republic",
		};
		for (const char* c : countries)
			if (lede.find(c) != std::string::npos) return HitKind::Country;

		// Historical region / polity — past tense.
		static const char* regions[] = {
			" was an empire", " was a kingdom", " was a dynasty",
			" was a civilization", " was a state", "caliphate",
			" was a confederation", " was a republic", " was a country",
		};
		for (const char* r : regions)
			if (lede.find(r) != std::string::npos) return HitKind::Region;

		return HitKind::Article;
	}

	// ------------------------------------------------------------- Wikipedia

	// One call gets us search-ranked pages WITH intro text and coordinates.
	// generator=search means we never have to guess the exact article title.
	static bool FetchWikipedia(const std::string& query, HttpAbortSlot* http,
	                           std::vector<SearchHit>& out, std::string& err)
	{
		const std::string path =
			"/w/api.php?action=query&generator=search&gsrsearch=" + UrlEncode(query) +
			"&gsrlimit=8&prop=extracts%7Ccoordinates"
			"&exintro=1&explaintext=1&colimit=max"
			"&format=json&formatversion=2";

		HttpResponse r;
		if (!HttpsGet(L"en.wikipedia.org", std::wstring(path.begin(), path.end()), r, http))
		{
			err = r.Status == 0
				? ("Wikipedia unreachable: " + (r.Error.empty() ? "offline" : r.Error))
				: ("Wikipedia HTTP " + std::to_string(r.Status));
			return false;
		}

		const size_t pagesKey = r.Body.find("\"pages\"");
		if (pagesKey == std::string::npos) { err = "Wikipedia: no results."; return false; }
		const size_t arr = r.Body.find('[', pagesKey);

		for (const std::string& obj : SplitJsonObjects(r.Body, arr))
		{
			SearchHit h;
			h.Channel  = Channel_Web;
			h.Provider = "wikipedia";

			if (FindJsonString(obj, "title", 0, h.Title) == std::string::npos || h.Title.empty())
				continue;
			FindJsonString(obj, "extract", 0, h.Snippet);

			// Cap the snippet — the Information window shows the full article
			// through the existing Reader, not here.
			if (h.Snippet.size() > 600)
			{
				h.Snippet.resize(600);
				const size_t dot = h.Snippet.rfind('.');
				if (dot != std::string::npos && dot > 200) h.Snippet.resize(dot + 1);
				else h.Snippet += "...";
			}

			// coordinates: [ { "lat": .., "lon": .. } ]
			const size_t co = obj.find("\"coordinates\"");
			if (co != std::string::npos)
			{
				double lat = 0.0, lon = 0.0;
				if (FindJsonNumber(obj, "lat", co, obj.size(), lat) &&
				    FindJsonNumber(obj, "lon", co, obj.size(), lon))
				{
					h.Lat = (float)lat;
					h.Lon = (float)lon;
					h.HasCoords = true;
				}
			}

			std::string urlTitle = h.Title;
			for (auto& ch : urlTitle) if (ch == ' ') ch = '_';
			h.Url  = "https://en.wikipedia.org/wiki/" + UrlEncode(urlTitle);
			h.Kind = ClassifyExtract(h.Title, h.Snippet);
			h.Year = GuessYear(h.Snippet);
			out.push_back(std::move(h));
		}

		if (out.empty()) { err = "Wikipedia: no results."; return false; }
		return true;
	}

	// ---------------------------------------------------------- Google (CSE)

	// Google gives titles, snippets and links — no coordinates, no structure.
	// So these land as Article hits: good for reading, not for the globe. We
	// still run the classifier so an obvious "Battle of X" gets its icon.
	static bool FetchGoogle(const std::string& query, const AiConfig& cfg,
	                        HttpAbortSlot* http, std::vector<SearchHit>& out,
	                        std::string& err)
	{
		const std::string path =
			"/customsearch/v1?key=" + UrlEncode(cfg.GoogleApiKey) +
			"&cx=" + UrlEncode(cfg.GoogleCx) +
			"&num=5&q=" + UrlEncode(query);

		HttpResponse r;
		if (!HttpsGet(L"www.googleapis.com", std::wstring(path.begin(), path.end()), r, http))
		{
			// 403 here almost always means the key is missing the Custom Search
			// API scope, or the daily free quota (100/day) is exhausted.
			err = r.Status == 403
				? "Google: 403 (check the API key scope or daily quota)."
				: (r.Status == 0 ? ("Google unreachable: " + r.Error)
				                 : ("Google HTTP " + std::to_string(r.Status)));
			return false;
		}

		const size_t itemsKey = r.Body.find("\"items\"");
		if (itemsKey == std::string::npos) { err = "Google: no results."; return false; }

		for (const std::string& obj : SplitJsonObjects(r.Body, r.Body.find('[', itemsKey)))
		{
			SearchHit h;
			h.Channel  = Channel_Web;
			h.Provider = "google";
			if (FindJsonString(obj, "title", 0, h.Title) == std::string::npos || h.Title.empty())
				continue;
			std::string snip;
			FindJsonString(obj, "snippet", 0, snip);
			h.Snippet = StripTags(snip);
			FindJsonString(obj, "link", 0, h.Url);
			h.Kind = ClassifyExtract(h.Title, h.Snippet);
			h.Year = GuessYear(h.Snippet);
			out.push_back(std::move(h));
		}
		if (out.empty()) { err = "Google: no results."; return false; }
		return true;
	}

	// ----------------------------------------------------------------- AI

	static std::string AiSystemPrompt()
	{
		return
			"You are a historical gazetteer. Given a search term, return the entities a "
			"historical atlas should show for it.\n"
			"Reply with JSON ONLY — a single array, no prose, no code fences.\n"
			"Each element: {\"name\":string, "
			"\"kind\":\"city\"|\"event\"|\"person\"|\"region\"|\"country\"|\"policy\", "
			"\"year\":integer (negative = BCE; the founding year for a city, the year it "
			"happened for an event, the birth year for a person, the year enacted for a "
			"policy), \"lat\":number, \"lon\":number, \"summary\":string (<=45 words)}\n"
			"Use \"policy\" for treaties, acts, edicts, charters and doctrines; \"country\" "
			"for present-day sovereign states; \"region\" for historical empires and dynasties.\n"
			"Rules:\n"
			"- At most 6 elements, most relevant first.\n"
			"- lat/lon must be the real modern coordinates of the place. If you are not "
			"confident of the coordinates, OMIT the element entirely rather than guessing.\n"
			"- Omit any element you are not confident is real. An empty array [] is a "
			"valid and preferred answer when unsure.";
	}

	static std::vector<SearchHit> ParseAiHits(const std::string& reply)
	{
		std::vector<SearchHit> out;
		const size_t arr = reply.find('[');
		if (arr == std::string::npos) return out;

		for (const std::string& obj : SplitJsonObjects(reply, arr))
		{
			SearchHit h;
			h.Channel  = Channel_Ai;
			h.Provider = "ai";
			if (FindJsonString(obj, "name", 0, h.Title) == std::string::npos || h.Title.empty())
				continue;
			FindJsonString(obj, "summary", 0, h.Snippet);

			std::string kind;
			FindJsonString(obj, "kind", 0, kind);
			kind = Lower(kind);
			if      (kind == "city")    h.Kind = HitKind::City;
			else if (kind == "event")   h.Kind = HitKind::Event;
			else if (kind == "person")  h.Kind = HitKind::Person;
			else if (kind == "region")  h.Kind = HitKind::Region;
			else if (kind == "country") h.Kind = HitKind::Country;
			else if (kind == "policy")  h.Kind = HitKind::Policy;
			else                        h.Kind = HitKind::Article;

			double y = 0.0, lat = 0.0, lon = 0.0;
			if (FindJsonNumber(obj, "year", 0, obj.size(), y)) h.Year = (int)y;
			const bool hasLat = FindJsonNumber(obj, "lat", 0, obj.size(), lat);
			const bool hasLon = FindJsonNumber(obj, "lon", 0, obj.size(), lon);
			if (hasLat && hasLon &&
			    lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0 &&
			    !(lat == 0.0 && lon == 0.0))     // null island = the model punted
			{
				h.Lat = (float)lat;
				h.Lon = (float)lon;
				h.HasCoords = true;
			}
			out.push_back(std::move(h));
		}
		return out;
	}

	// ------------------------------------------------------------- SearchHub

	SearchHub::SearchHub(AiConfig cfg)
		: m_Cfg(std::move(cfg))
	{
		if (m_Cfg.Ok())
			m_Llm = std::make_unique<LlmAskClient>(m_Cfg);
	}

	SearchHub::~SearchHub() { Stop(); }

	void SearchHub::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);
		if (m_Thread.joinable()) m_Thread.join();
		m_Cancel.store(false);
		m_Running.store(false);
	}

	void SearchHub::QueryAsync(const std::string& query, int channels, bool useGoogle, Callback cb)
	{
		Stop();   // only one query in flight
		if (query.empty() || (channels & (Channel_Web | Channel_Ai)) == 0)
		{
			SearchResults r;
			r.Ok = true;
			cb(std::move(r));
			return;
		}
		m_Running.store(true);
		m_Thread = std::thread(&SearchHub::RunWorker, this, query, channels, useGoogle, std::move(cb));
	}

	void SearchHub::RunWorker(std::string query, int channels, bool useGoogle, Callback cb)
	{
		SearchResults res;

		if ((channels & Channel_Web) && !m_Cancel.load())
		{
			std::vector<SearchHit> wiki;
			std::string err;
			if (FetchWikipedia(query, &m_Http, wiki, err))
				res.Hits.insert(res.Hits.end(), wiki.begin(), wiki.end());
			else
				res.WebError = err;

			if (useGoogle && GoogleAvailable() && !m_Cancel.load())
			{
				std::vector<SearchHit> g;
				std::string gerr;
				if (FetchGoogle(query, m_Cfg, &m_Http, g, gerr))
					res.Hits.insert(res.Hits.end(), g.begin(), g.end());
				else if (res.WebError.empty())
					res.WebError = gerr;
			}
		}

		if ((channels & Channel_Ai) && !m_Cancel.load())
		{
			if (!m_Llm)
			{
				res.AiError = "No AI key configured (Settings -> Data -> AI).";
			}
			else
			{
				const LlmResult lr = m_Llm->Complete(AiSystemPrompt(),
					"Search term: " + query, &m_Http);
				if (lr.Ok)
				{
					std::vector<SearchHit> ai = ParseAiHits(lr.Text);
					if (ai.empty()) res.AiError = "AI returned no usable entities.";
					res.Hits.insert(res.Hits.end(), ai.begin(), ai.end());
				}
				else
				{
					res.AiError = lr.Error.empty() ? "AI request failed." : lr.Error;
				}
			}
		}

		res.Ok = !res.Hits.empty() || (res.WebError.empty() && res.AiError.empty());
		if (m_Cancel.load()) { m_Running.store(false); return; }

		auto payload = std::make_shared<SearchResults>(std::move(res));
		auto done    = std::make_shared<Callback>(std::move(cb));
		Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
		m_Running.store(false);
	}

} // namespace HistoricalMap
