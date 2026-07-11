#include "EntityExtractor.h"

#include "LlmAskClient.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <memory>

namespace HistoricalMap {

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
			else { o += '%'; o += hex[c >> 4]; o += hex[c & 0xF]; }
		}
		return o;
	}

	// "key":"value" starting at `from`. Returns the key position, or npos.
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
			if (j[i] == '\\') { if (i + 1 < j.size()) out += j[++i]; continue; }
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

	// ------------------------------------------------------- Wikidata mapping

	// P31 → our kinds. Wikidata's ontology is deep (a "city" may be a
	// "big city" or a "city with millions of inhabitants"); we cover the classes
	// that actually show up and let everything else fall through to Article,
	// which means "shown, but not placed on the globe".
	HitKind KindFromInstanceOf(const std::string& qid)
	{
		// Person
		if (qid == "Q5") return HitKind::Person;

		// Settlements
		if (qid == "Q515"     || qid == "Q1549591" || qid == "Q3957"    ||
		    qid == "Q5119"    || qid == "Q1637706" || qid == "Q200250"  ||
		    qid == "Q486972"  || qid == "Q532")
			return HitKind::City;

		// Present-day states
		if (qid == "Q6256"    || qid == "Q3624078" || qid == "Q1520223")
			return HitKind::Country;

		// Historical polities
		if (qid == "Q3024240" || qid == "Q48349"   || qid == "Q417175"  ||
		    qid == "Q164950"  || qid == "Q7270"    || qid == "Q99541706")
			return HitKind::Region;

		// M143: organizations — company / enterprise / corporation /
		// international org / political party / university / educational &
		// religious org / guild / nonprofit / NGO. An actor with a lifespan
		// at a place, stored as a people-kind (not a bordered polity).
		if (qid == "Q43229"   || qid == "Q783794"  || qid == "Q4830453" ||
		    qid == "Q6881511" || qid == "Q167037"  || qid == "Q484652"  ||
		    qid == "Q7278"    || qid == "Q3918"    || qid == "Q2385804" ||
		    qid == "Q1530022" || qid == "Q2742167" || qid == "Q1412224" ||
		    qid == "Q163740"  || qid == "Q79913")
			return HitKind::Organization;

		// Instruments: treaty / law / statute / constitution / international agreement
		if (qid == "Q131569"  || qid == "Q7748"    || qid == "Q820655"  ||
		    qid == "Q7755"    || qid == "Q625298"  || qid == "Q1128608" ||
		    qid == "Q54989"   || qid == "Q1250464")
			return HitKind::Policy;

		// Happenings: event / war / battle / revolution / treaty-signing / conflict
		if (qid == "Q1656682" || qid == "Q198"     || qid == "Q178561"  ||
		    qid == "Q10931"   || qid == "Q180684"  || qid == "Q1190554" ||
		    qid == "Q13418847"|| qid == "Q350604"  || qid == "Q2334719")
			return HitKind::Event;

		return HitKind::Article;
	}

	// Wikidata times are "+1919-06-28T00:00:00Z" / "-0550-01-01T00:00:00Z".
	// The sign is mandatory and the year is zero-padded to 4+ digits, so naive
	// atoi on the whole string works for CE but silently mangles BCE.
	int ParseWikidataYear(const std::string& t)
	{
		if (t.size() < 5) return INT_MIN;
		const char sign = t[0];
		if (sign != '+' && sign != '-') return INT_MIN;

		size_t i = 1;
		std::string digits;
		while (i < t.size() && std::isdigit((unsigned char)t[i])) digits += t[i++];
		if (digits.empty()) return INT_MIN;
		if (i >= t.size() || t[i] != '-') return INT_MIN;   // must be followed by -MM

		long y = std::strtol(digits.c_str(), nullptr, 10);
		if (y == 0) return INT_MIN;             // Wikidata uses year 0 as "unknown"
		if (y > 3000) return INT_MIN;           // geological dates — not our timeline
		return (int)(sign == '-' ? -y : y);
	}

	// ------------------------------------------------------------ step 1: LLM

	static std::string ExtractSystemPrompt()
	{
		return
			"You identify the entities a historical atlas should show for an article.\n"
			"Reply with JSON ONLY: an array, no prose, no code fences.\n"
			"Each element: {\"title\":string, \"role\":string}\n"
			"  title = the EXACT English Wikipedia article title for the entity "
			"(e.g. \"Donald Trump\", not \"Trump\"; \"Section 301 of the Trade Act of 1974\").\n"
			"  role  = at most 8 words on what it does in this article.\n"
			"Rules:\n"
			"- At most 12 elements, most central first.\n"
			"- Only people, countries, cities, policies (treaties/acts/edicts) and events.\n"
			"- Do NOT include coordinates, dates, or types. Those are looked up in a "
			"database; anything you invent will be discarded.\n"
			"- Omit publishers, news outlets, citations and generic concepts.\n"
			"- If unsure a title exists on Wikipedia, omit the element.";
	}

	struct Candidate { std::string Title, Role; };

	static std::vector<Candidate> ParseCandidates(const std::string& reply)
	{
		std::vector<Candidate> out;
		const size_t arr = reply.find('[');
		if (arr == std::string::npos) return out;
		for (const std::string& obj : SplitObjects(reply, arr))
		{
			Candidate c;
			if (JsonStr(obj, "title", 0, c.Title) == std::string::npos || c.Title.empty()) continue;
			JsonStr(obj, "role", 0, c.Role);
			out.push_back(std::move(c));
		}
		return out;
	}

	// ------------------------------------------- step 2: titles → Wikidata QIDs

	// One call resolves up to 50 titles, following redirects. formatversion=2
	// gives us a flat pages[] array with the canonical title on each entry.
	// Resolve ONE title. Batching 50 titles per call is tempting, but the
	// response comes back keyed by the *canonical* title after redirects and
	// normalisation ("trump" -> "Donald Trump"), so re-associating each result
	// with the title we asked for needs a fuzzy match that quietly mispairs
	// entities. One call each is exact, and 12 requests is nothing next to the
	// hundreds WorldEnrichment already makes.
	static bool ResolveOne(const std::string& title, HttpAbortSlot* http,
	                       std::string& outCanonical, std::string& outQid)
	{
		const std::string path =
			"/w/api.php?action=query&prop=pageprops&ppprop=wikibase_item"
			"&redirects=1&format=json&formatversion=2&titles=" + UrlEncode(title);

		HttpResponse r;
		if (!HttpsGet(L"en.wikipedia.org", std::wstring(path.begin(), path.end()), r, http))
			return false;

		const size_t pagesKey = r.Body.find("\"pages\"");
		if (pagesKey == std::string::npos) return false;

		for (const std::string& page : SplitObjects(r.Body, r.Body.find('[', pagesKey)))
		{
			if (page.find("\"missing\"") != std::string::npos) return false;   // no such article
			if (JsonStr(page, "title", 0, outCanonical) == std::string::npos) return false;
			if (JsonStr(page, "wikibase_item", 0, outQid) == std::string::npos || outQid.empty())
				return false;   // article exists but has no Wikidata item
			return true;
		}
		return false;
	}

	static bool ResolveQids(const std::vector<Candidate>& cands, HttpAbortSlot* http,
	                        std::vector<std::pair<Candidate, std::string>>& out)
	{
		for (const auto& in : cands)
		{
			std::string canonical, qid;
			if (!ResolveOne(in.Title, http, canonical, qid)) continue;
			Candidate c;
			c.Title = canonical;   // the redirect target, not what the model guessed
			c.Role  = in.Role;
			out.emplace_back(std::move(c), qid);
		}
		return !out.empty();
	}

	// ------------------------------------- step 3: QID → type, coords, date

	// Fetch one entity. Batching is possible but the response nests entities in
	// a keyed object, and one-at-a-time keeps the parser honest and abortable.
	// `fallbackLoc` (optional): when the entity itself has no P625, receives
	// the QID of a RELATED entity whose coordinate can stand in — a person's
	// birthplace (P19), an event's location (P276), country (P17) or first
	// participant (P710). Abstract affairs (a trade war) and people have no
	// coordinate of their own; their geography lives one hop away (M113).
	static bool FetchEntity(const std::string& qid, HttpAbortSlot* http, SearchHit& out,
	                        std::string* fallbackLoc = nullptr)
	{
		const std::string path =
			"/w/api.php?action=wbgetentities&ids=" + UrlEncode(qid) +
			"&props=claims%7Cdescriptions&languages=en&format=json";

		HttpResponse r;
		if (!HttpsGet(L"www.wikidata.org", std::wstring(path.begin(), path.end()), r, http))
			return false;
		const std::string& b = r.Body;

		// Type: first P31 claim's value id.
		const size_t p31 = b.find("\"P31\"");
		if (p31 != std::string::npos)
		{
			std::string cls;
			if (JsonStr(b, "id", b.find("\"datavalue\"", p31), cls) != std::string::npos)
				out.Kind = KindFromInstanceOf(cls);
		}

		// Coordinates: P625 → latitude / longitude.
		const size_t p625 = b.find("\"P625\"");
		if (p625 != std::string::npos)
		{
			double lat = 0.0, lon = 0.0;
			if (JsonNum(b, "latitude", p625, lat) && JsonNum(b, "longitude", p625, lon) &&
			    lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0)
			{
				out.Lat = (float)lat;
				out.Lon = (float)lon;
				out.HasCoords = true;
			}
		}

		// Date: inception (P571) for places/things, birth (P569) for people,
		// start time (P580) / point in time (P585) for events and policies.
		bool eventishDate = false;
		for (const char* prop : { "\"P571\"", "\"P569\"", "\"P580\"", "\"P585\"" })
		{
			const size_t p = b.find(prop);
			if (p == std::string::npos) continue;
			std::string t;
			if (JsonStr(b, "time", p, t) == std::string::npos) continue;
			const int y = ParseWikidataYear(t);
			if (y != INT_MIN)
			{
				out.Year = y;
				// "P58x" → third digit '8' means P580/P585 (see list above).
				eventishDate = (prop[3] == '8');
				break;
			}
		}
		// M110: Wikidata's ontology is deeper than our P31 table ("trade war",
		// "protest wave", "military operation"...). But only OCCURRENCES carry
		// a start time (P580) or point in time (P585) — places have P571,
		// people P569. So an unmapped class whose date came from P580/P585 is
		// an event, by the data's own shape.
		// M113: ...UNLESS the entity has its own coordinate. Cities carry P585
		// as a population-census QUALIFIER, which this flat scan can't tell
		// from a real claim — Busan was becoming an "event of 1992". A located
		// thing with an unmapped class stays an Article; a located occurrence
		// (a battle) is already mapped by P31.
		if (out.Kind == HitKind::Article && eventishDate && !out.HasCoords)
			out.Kind = HitKind::Event;

		// M113: no coordinate of its own → note where one could come from.
		if (!out.HasCoords && fallbackLoc)
		{
			fallbackLoc->clear();
			// A person's geography is their birthplace; an event's is its
			// location, then its country, then its first participant.
			const char* props[4] = { "\"P19\"", "\"P276\"", "\"P17\"", "\"P710\"" };
			const int   first = (out.Kind == HitKind::Person) ? 0 : 1;
			const int   last  = (out.Kind == HitKind::Person) ? 0 : 3;
			for (int pi = first; pi <= last && fallbackLoc->empty(); ++pi)
			{
				const size_t p = b.find(props[pi]);
				if (p == std::string::npos) continue;
				std::string idv;
				if (JsonStr(b, "id", b.find("\"datavalue\"", p), idv) != std::string::npos &&
				    !idv.empty() && idv[0] == 'Q')
					*fallbackLoc = idv;
			}
		}

		// A one-line description makes a decent snippet when we have nothing else.
		std::string desc;
		const size_t d = b.find("\"descriptions\"");
		if (d != std::string::npos) JsonStr(b, "value", d, desc);
		if (!desc.empty()) out.Snippet = desc;

		return true;
	}

	// ------------------------------------------------ M104: the grounding pass
	//
	// This is the single funnel every remote row goes through, whichever channel
	// produced it. Before grounding, a hit's Kind is a guess (a regex over the
	// lede, or the model's own word for it) and an AI hit's coordinates are
	// invention. After grounding, all three facts come from Wikidata.
	//
	// The asymmetry that matters: a Wikipedia hit's coordinates arrived from
	// prop=coordinates and are real, so if Wikidata has none we keep them. An AI
	// hit's coordinates were never evidence, so if Wikidata has none we throw
	// them away and the hit becomes unplaceable — which is the truth.
	int GroundHits(std::vector<SearchHit>& hits, HttpAbortSlot* abort)
	{
		int grounded = 0;
		for (auto& h : hits)
		{
			if (h.Grounded || h.Title.empty()) continue;

			std::string canonical, qid;
			if (!ResolveOne(h.Title, abort, canonical, qid))
			{
				// No Wikipedia article, or no Wikidata item behind it. An AI row
				// that names nothing real must not keep its made-up coordinates.
				if (h.FromAi()) h.HasCoords = false;
				continue;
			}

			SearchHit facts;
			facts.Kind = HitKind::Article;
			std::string fbLoc;
			if (!FetchEntity(qid, abort, facts, &fbLoc))
			{
				if (h.FromAi()) h.HasCoords = false;
				continue;
			}
			// M113: borrow the related entity's coordinate — a person stands
			// at their birthplace, an abstract affair at its location/country/
			// first participant. One extra lookup, only when needed.
			if (!facts.HasCoords && !fbLoc.empty() &&
			    (facts.Kind == HitKind::Person || facts.Kind == HitKind::Event ||
			     facts.Kind == HitKind::Policy))
			{
				SearchHit loc;
				if (FetchEntity(fbLoc, abort, loc) && loc.HasCoords)
				{
					facts.Lat = loc.Lat;
					facts.Lon = loc.Lon;
					facts.HasCoords = true;
				}
			}

			// Type from P31 beats every heuristic we have.
			if (facts.Kind != HitKind::Article) h.Kind = facts.Kind;

			// Coordinates: Wikidata wins; otherwise see the asymmetry above.
			if (facts.HasCoords)
			{
				h.Lat = facts.Lat;
				h.Lon = facts.Lon;
				h.HasCoords = true;
			}
			else if (h.FromAi())
			{
				h.HasCoords = false;   // discard the model's invention
			}

			if (facts.Year != INT_MIN) h.Year = facts.Year;

			// Prefer the canonical title so the ingest layer dedupes properly
			// ("Trump" and "Donald Trump" must not become two people).
			h.Title = canonical;
			std::string urlTitle = canonical;
			for (auto& ch : urlTitle) if (ch == ' ') ch = '_';
			h.Url = "https://en.wikipedia.org/wiki/" + UrlEncode(urlTitle);

			if (h.Provider.find("wikidata") == std::string::npos)
				h.Provider += "+wikidata";
			h.Grounded = true;
			++grounded;
			// Cancellation is handled inside HttpsGet: aborting the slot makes the
			// next request return immediately, so the loop drains fast.
		}
		return grounded;
	}

	void EntityExtractor::GroundAsync(std::vector<SearchHit> hits, GroundCallback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&EntityExtractor::RunGroundWorker, this,
			std::move(hits), std::move(cb));
	}

	void EntityExtractor::RunGroundWorker(std::vector<SearchHit> hits, GroundCallback cb)
	{
		const int n = GroundHits(hits, &m_Http);
		HZ_INFO("EntityExtractor: grounded {}/{} hit(s) against Wikidata.", n, hits.size());

		if (m_Cancel.load()) { m_Running.store(false); return; }
		auto payload = std::make_shared<std::vector<SearchHit>>(std::move(hits));
		auto done    = std::make_shared<GroundCallback>(std::move(cb));
		Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
		m_Running.store(false);
	}

	// ------------------------------------------------------- EntityExtractor

	EntityExtractor::EntityExtractor(AiConfig cfg)
		: m_Cfg(std::move(cfg))
	{
		if (m_Cfg.Ok()) m_Llm = std::make_unique<LlmAskClient>(m_Cfg);
	}

	EntityExtractor::~EntityExtractor() { Stop(); }

	bool EntityExtractor::Available() const { return m_Cfg.Ok(); }

	void EntityExtractor::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);
		if (m_Thread.joinable()) m_Thread.join();
		m_Cancel.store(false);
		m_Running.store(false);
	}

	void EntityExtractor::ExtractAsync(std::string title, std::string text, Callback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&EntityExtractor::RunWorker, this,
			std::move(title), std::move(text), std::move(cb));
	}

	void EntityExtractor::RunWorker(std::string title, std::string text, Callback cb)
	{
		ExtractResult res;
		res.Article = title;

		auto finish = [&]()
		{
			if (m_Cancel.load()) { m_Running.store(false); return; }
			auto payload = std::make_shared<ExtractResult>(std::move(res));
			auto done    = std::make_shared<Callback>(std::move(cb));
			Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
			m_Running.store(false);
		};

		if (!m_Llm)
		{
			res.Error = "No AI key configured.";
			finish();
			return;
		}

		// 1. Salience. Cap the text: the lede plus a few sections carry the
		//    entities; feeding 100 KB just burns tokens.
		if (text.size() > 12000) text.resize(12000);
		const LlmResult lr = m_Llm->Complete(ExtractSystemPrompt(),
			"Article: " + title + "\n\n" + text, &m_Http);
		if (!lr.Ok)
		{
			res.Error = lr.Error.empty() ? "AI request failed." : lr.Error;
			finish();
			return;
		}

		std::vector<Candidate> cands = ParseCandidates(lr.Text);
		if (cands.empty())
		{
			res.Error = "The model named no usable entities.";
			finish();
			return;
		}
		if (cands.size() > 12) cands.resize(12);
		if (m_Cancel.load()) { finish(); return; }

		// 2. Identity.
		std::vector<std::pair<Candidate, std::string>> resolved;
		if (!ResolveQids(cands, &m_Http, resolved))
		{
			res.Error = "Could not resolve any title to a Wikidata item.";
			finish();
			return;
		}

		// 3. Facts. Every number below comes from Wikidata, never the model.
		int placed = 0;
		for (const auto& [cand, qid] : resolved)
		{
			if (m_Cancel.load()) break;

			SearchHit h;
			h.Channel  = Channel_Web;      // the FACTS are from the web, not the LLM
			h.Provider = "ai+wikidata";    // ...but the LLM chose which ones
			h.Title    = cand.Title;
			h.Kind     = HitKind::Article;

			std::string fbLoc;
			if (!FetchEntity(qid, &m_Http, h, &fbLoc)) continue;
			// M113: coordless person/event → borrow the related place's P625.
			if (!h.HasCoords && !fbLoc.empty() &&
			    (h.Kind == HitKind::Person || h.Kind == HitKind::Event ||
			     h.Kind == HitKind::Policy))
			{
				SearchHit loc;
				if (FetchEntity(fbLoc, &m_Http, loc) && loc.HasCoords)
				{
					h.Lat = loc.Lat;
					h.Lon = loc.Lon;
					h.HasCoords = true;
				}
			}
			// Every fact on this hit came from Wikidata; nothing to re-ground.
			h.Grounded = true;

			// The model's role note is the most useful one-liner we have; fall
			// back to Wikidata's description (set inside FetchEntity).
			if (!cand.Role.empty())
				h.Snippet = cand.Role + (h.Snippet.empty() ? "" : "  --  " + h.Snippet);

			std::string urlTitle = h.Title;
			for (auto& ch : urlTitle) if (ch == ' ') ch = '_';
			h.Url = "https://en.wikipedia.org/wiki/" + UrlEncode(urlTitle);

			if (h.HasCoords) ++placed;
			res.Hits.push_back(std::move(h));
		}

		res.Ok = !res.Hits.empty();
		if (!res.Ok && res.Error.empty()) res.Error = "No entities survived lookup.";
		HZ_INFO("EntityExtractor: '{}' -> {} entities ({} placeable).",
			title, res.Hits.size(), placed);
		finish();
	}

} // namespace HistoricalMap
