#include "WebEntityGraph.h"

#include "EntityExtractor.h"   // KindFromInstanceOf, ParseWikidataYear

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <set>
#include <unordered_map>

namespace HistoricalMap {

	// ---------------------------------------------------------------- helpers
	// (Same tolerant file-static JSON scanners as EntityExtractor / EventAnalysis.)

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

	static std::string Lower(const std::string& s)
	{
		std::string o = s;
		for (char& ch : o) ch = (char)std::tolower((unsigned char)ch);
		return o;
	}

	// Bracket-match the object that starts at the first '{' at/after `from`.
	static std::string MatchObject(const std::string& j, size_t from)
	{
		const size_t open = j.find('{', from);
		if (open == std::string::npos) return {};
		int depth = 0; bool inStr = false;
		for (size_t i = open; i < j.size(); ++i)
		{
			const char c = j[i];
			if (inStr) { if (c == '\\') ++i; else if (c == '"') inStr = false; continue; }
			if (c == '"') inStr = true;
			else if (c == '{') ++depth;
			else if (c == '}')
			{
				if (--depth == 0) return j.substr(open, i - open + 1);
			}
		}
		return {};
	}

	// The whole entity object for one QID inside a wbgetentities reply.
	static std::string EntityBlock(const std::string& body, const std::string& qid)
	{
		const size_t k = body.find("\"" + qid + "\":");
		if (k == std::string::npos) return {};
		return MatchObject(body, k);
	}

	// All item QIDs claimed under `prop` ("P710", "P828", ...) in an entity
	// block: bracket-match the statements array, take each statement's first
	// datavalue id.
	static std::vector<std::string> ClaimIds(const std::string& block, const char* prop)
	{
		std::vector<std::string> out;
		const size_t k = block.find(std::string("\"") + prop + "\"");
		if (k == std::string::npos) return out;
		const size_t arr = block.find('[', k);
		for (const std::string& stmt : SplitObjects(block, arr))
		{
			const size_t dv = stmt.find("\"datavalue\"");
			if (dv == std::string::npos) continue;
			std::string id;
			if (JsonStr(stmt, "id", dv, id) != std::string::npos &&
			    !id.empty() && id[0] == 'Q')
				out.push_back(id);
		}
		return out;
	}

	// ------------------------------------------------------------ demonyms
	//
	// Mentions of a country hide behind its adjective ("Chinese tariffs",
	// "American farmers"). A small static table covers the countries that
	// actually appear in current affairs; misses just cost a few counts.

	static const std::vector<std::pair<const char*, const char*>>& Demonyms()
	{
		static const std::vector<std::pair<const char*, const char*>> kMap = {
			{ "united states", "american" }, { "united states", "u.s." },
			{ "china", "chinese" },       { "russia", "russian" },
			{ "ukraine", "ukrainian" },   { "united kingdom", "british" },
			{ "france", "french" },       { "germany", "german" },
			{ "japan", "japanese" },      { "india", "indian" },
			{ "iran", "iranian" },        { "israel", "israeli" },
			{ "south korea", "korean" },  { "north korea", "korean" },
			{ "canada", "canadian" },     { "mexico", "mexican" },
			{ "brazil", "brazilian" },    { "australia", "australian" },
			{ "turkey", "turkish" },      { "italy", "italian" },
			{ "spain", "spanish" },       { "poland", "polish" },
			{ "saudi arabia", "saudi" },  { "egypt", "egyptian" },
			{ "vietnam", "vietnamese" },  { "taiwan", "taiwanese" },
			{ "netherlands", "dutch" },   { "switzerland", "swiss" },
			{ "greece", "greek" },        { "sweden", "swedish" },
		};
		return kMap;
	}

	// Occurrences of `needle` in `hay` (both lowercase). ASCII needles are
	// matched on word boundaries; needles starting with a non-ASCII byte
	// (中文 labels) are matched as raw substrings.
	static int CountMentions(const std::string& hay, const std::string& needle)
	{
		if (needle.size() < 3) return 0;   // "US" etc. handled via demonyms
		int n = 0;
		const bool ascii = (unsigned char)needle.front() < 0x80;
		size_t p = 0;
		while ((p = hay.find(needle, p)) != std::string::npos)
		{
			bool ok = true;
			if (ascii)
			{
				if (p > 0 && std::isalnum((unsigned char)hay[p - 1])) ok = false;
				const size_t e = p + needle.size();
				if (e < hay.size() && std::isalnum((unsigned char)hay[e])) ok = false;
			}
			if (ok) ++n;
			p += needle.size();
		}
		return n;
	}

	// ------------------------------------------------------------- pipeline

	namespace {
		struct Ent
		{
			std::string Qid;
			std::string Title;    // Wikipedia title (from links) or Wikidata label
			std::string Desc;
			HitKind     Kind = HitKind::Article;
			bool        HasCoords = false;
			float       Lat = 0.0f, Lon = 0.0f;
			int         Year = INT_MIN;
			// M113: where a coordinate could come from when P625 is absent
			std::string FallbackLocQid;
			// salience inputs
			int         Lead = 0, Body = 0;
			bool        Participant = false;   // P710 on the topic
			bool        P17 = false;           // P17 on the topic
			float Raw() const
			{
				return 3.0f * (float)Lead + (float)Body +
				       (Participant ? 6.0f : 0.0f) + (P17 ? 3.0f : 0.0f);
			}
		};
	}

	static SearchHit MakeHit(const Ent& e)
	{
		SearchHit h;
		h.Channel  = Channel_Web;
		h.Provider = "wikipedia+wikidata";
		h.Grounded = true;               // every fact below came from Wikidata
		h.Kind     = e.Kind;
		h.Title    = e.Title;
		h.Snippet  = e.Desc;
		h.Year     = e.Year;
		h.Lat      = e.Lat;
		h.Lon      = e.Lon;
		h.HasCoords = e.HasCoords;
		std::string urlTitle = e.Title;
		for (auto& ch : urlTitle) if (ch == ' ') ch = '_';
		h.Url = "https://en.wikipedia.org/wiki/" + UrlEncode(urlTitle);
		return h;
	}

	// Parse one entity block into an Ent (facts only; salience comes later).
	static void ParseEntity(const std::string& block, Ent& e)
	{
		// Label + description (English).
		{
			const size_t lab = block.find("\"labels\"");
			std::string v;
			if (lab != std::string::npos &&
			    JsonStr(block, "value", lab, v) != std::string::npos && !v.empty())
			{
				if (e.Title.empty()) e.Title = v;   // links already carry a title
			}
			const size_t d = block.find("\"descriptions\"");
			if (d != std::string::npos)
				JsonStr(block, "value", d, e.Desc);
		}
		// Type from P31.
		{
			const size_t p31 = block.find("\"P31\"");
			if (p31 != std::string::npos)
			{
				std::string cls;
				if (JsonStr(block, "id", block.find("\"datavalue\"", p31), cls) != std::string::npos)
					e.Kind = KindFromInstanceOf(cls);
			}
		}
		// Coordinates from P625.
		{
			const size_t p625 = block.find("\"P625\"");
			if (p625 != std::string::npos)
			{
				double lat = 0.0, lon = 0.0;
				if (JsonNum(block, "latitude", p625, lat) &&
				    JsonNum(block, "longitude", p625, lon) &&
				    lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0)
				{
					e.Lat = (float)lat;
					e.Lon = (float)lon;
					e.HasCoords = true;
				}
			}
		}
		// Date: inception / birth / start / point in time.
		bool eventishDate = false;
		for (const char* prop : { "\"P571\"", "\"P569\"", "\"P580\"", "\"P585\"" })
		{
			const size_t p = block.find(prop);
			if (p == std::string::npos) continue;
			std::string t;
			if (JsonStr(block, "time", p, t) == std::string::npos) continue;
			const int y = ParseWikidataYear(t);
			if (y != INT_MIN)
			{
				e.Year = y;
				// "P58x" → third digit '8' means P580/P585 (see list above).
				eventishDate = (prop[3] == '8');
				break;
			}
		}
		// M110: an unmapped P31 class whose date came from start-time / point-
		// in-time is an OCCURRENCE — "trade war", "protest wave", "military
		// operation"... — even though our P31 table has never heard of it.
		// M113: ...unless it has its own coordinate — cities carry P585 as a
		// population-census qualifier, which this flat scan can't distinguish.
		if (e.Kind == HitKind::Article && eventishDate && !e.HasCoords)
			e.Kind = HitKind::Event;

		// M113: no coordinate of its own → note where one could come from:
		// a person's birthplace (P19); an event's location (P276), country
		// (P17) or first participant (P710).
		if (!e.HasCoords)
		{
			const char* props[4] = { "\"P19\"", "\"P276\"", "\"P17\"", "\"P710\"" };
			const int first = (e.Kind == HitKind::Person) ? 0 : 1;
			const int last  = (e.Kind == HitKind::Person) ? 0 : 3;
			for (int pi = first; pi <= last && e.FallbackLocQid.empty(); ++pi)
			{
				const size_t p = block.find(props[pi]);
				if (p == std::string::npos) continue;
				std::string idv;
				if (JsonStr(block, "id", block.find("\"datavalue\"", p), idv) != std::string::npos &&
				    !idv.empty() && idv[0] == 'Q')
					e.FallbackLocQid = idv;
			}
		}
	}

	// ---------------------------------------------------------- WebEntityGraph

	WebEntityGraph::~WebEntityGraph() { Stop(); }

	void WebEntityGraph::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);
		if (m_Thread.joinable()) m_Thread.join();
		m_Cancel.store(false);
		m_Running.store(false);
	}

	void WebEntityGraph::AnalyzeAsync(std::string topic,
	                                  std::vector<std::pair<std::string, LatLon>> hints,
	                                  Callback cb)
	{
		Stop();
		m_Running.store(true);
		m_Thread = std::thread(&WebEntityGraph::RunWorker, this,
			std::move(topic), std::move(hints), std::move(cb));
	}

	void WebEntityGraph::RunWorker(std::string topic,
	                               std::vector<std::pair<std::string, LatLon>> hints,
	                               Callback cb)
	{
		AnalysisResult res;
		res.Topic    = topic;
		res.Provider = "wikipedia+wikidata";

		auto finish = [&]()
		{
			if (m_Cancel.load()) { m_Running.store(false); return; }
			auto payload = std::make_shared<AnalysisResult>(std::move(res));
			auto done    = std::make_shared<Callback>(std::move(cb));
			Hazel::Application::Get().SubmitToMainThread([payload, done]() { (*done)(std::move(*payload)); });
			m_Running.store(false);
		};

		// ---- 1. Topic: canonical title, QID, plaintext extract --------------
		std::string title, topicQid, text;
		{
			auto tryTitle = [&](const std::string& t) -> bool
			{
				const std::string path =
					"/w/api.php?action=query&prop=pageprops%7Cextracts&ppprop=wikibase_item"
					"&explaintext=1&redirects=1&format=json&formatversion=2&titles=" + UrlEncode(t);
				HttpResponse r;
				if (!HttpsGet(L"en.wikipedia.org", std::wstring(path.begin(), path.end()), r, &m_Http))
					return false;
				if (r.Body.find("\"missing\"") != std::string::npos) return false;
				const size_t pages = r.Body.find("\"pages\"");
				if (pages == std::string::npos) return false;
				std::string ct, qid, x;
				if (JsonStr(r.Body, "title", pages, ct) == std::string::npos || ct.empty()) return false;
				JsonStr(r.Body, "wikibase_item", pages, qid);
				JsonStr(r.Body, "extract", pages, x);
				if (x.empty()) return false;
				title = ct; topicQid = qid; text = x;
				return true;
			};
			if (!tryTitle(topic))
			{
				const std::string spath =
					"/w/api.php?action=query&list=search&srlimit=1&format=json"
					"&formatversion=2&srsearch=" + UrlEncode(topic);
				HttpResponse sr;
				std::string best;
				if (HttpsGet(L"en.wikipedia.org", std::wstring(spath.begin(), spath.end()), sr, &m_Http))
				{
					const size_t arr = sr.Body.find("\"search\"");
					if (arr != std::string::npos)
						JsonStr(sr.Body, "title", arr, best);
				}
				if (best.empty() || !tryTitle(best))
				{
					res.Error = "No Wikipedia article found for this topic.";
					finish();
					return;
				}
			}
		}
		res.Topic = title;
		if (m_Cancel.load()) { finish(); return; }

		// The extract, lowercased once, for mention counting; and its first
		// paragraph as the (data-only) summary.
		if (text.size() > 60000) text.resize(60000);
		const std::string lowText = Lower(text);
		const size_t leadLen = std::min<size_t>(lowText.size(), 1500);
		{
			size_t para = text.find('\n');
			if (para == std::string::npos || para < 80) para = std::min<size_t>(text.size(), 400);
			res.Summary = text.substr(0, std::min<size_t>(para, 500));
		}

		// ---- 2. The article's wikilinks: human-curated entity mentions ------
		// One call; each page carries its canonical title and Wikidata QID.
		std::vector<std::pair<std::string, std::string>> links;   // title, qid
		{
			const std::string path =
				"/w/api.php?action=query&generator=links&gpllimit=500&gplnamespace=0"
				"&prop=pageprops&ppprop=wikibase_item&redirects=1"
				"&format=json&formatversion=2&titles=" + UrlEncode(title);
			HttpResponse r;
			if (HttpsGet(L"en.wikipedia.org", std::wstring(path.begin(), path.end()), r, &m_Http))
			{
				const size_t pages = r.Body.find("\"pages\"");
				for (const std::string& page : SplitObjects(r.Body, r.Body.find('[', pages)))
				{
					if (page.find("\"missing\"") != std::string::npos) continue;
					std::string t, q;
					if (JsonStr(page, "title", 0, t) == std::string::npos || t.empty()) continue;
					if (JsonStr(page, "wikibase_item", 0, q) == std::string::npos || q.empty()) continue;
					links.emplace_back(std::move(t), std::move(q));
				}
			}
		}
		if (m_Cancel.load()) { finish(); return; }

		// ---- 3. The topic's own claims: participants, countries, causality --
		std::vector<std::string> pParticipant, pCountry, pCause, pEffect, pFollows, pFollowed;
		if (!topicQid.empty())
		{
			const std::string path =
				"/w/api.php?action=wbgetentities&ids=" + UrlEncode(topicQid) +
				"&props=claims%7Cdescriptions&languages=en&format=json";
			HttpResponse r;
			if (HttpsGet(L"www.wikidata.org", std::wstring(path.begin(), path.end()), r, &m_Http))
			{
				const std::string block = EntityBlock(r.Body, topicQid);
				if (!block.empty())
				{
					Ent self;
					ParseEntity(block, self);
					if (self.HasCoords)
					{
						res.Epicenter    = LatLon{ self.Lat, self.Lon };
						res.HasEpicenter = true;
					}
					if (self.Year != INT_MIN) res.Year = self.Year;

					pParticipant = ClaimIds(block, "P710");
					pCountry     = ClaimIds(block, "P17");
					pCause       = ClaimIds(block, "P828");
					pEffect      = ClaimIds(block, "P1542");
					pFollows     = ClaimIds(block, "P155");
					pFollowed    = ClaimIds(block, "P156");
				}
			}
		}
		if (m_Cancel.load()) { finish(); return; }

		// ---- 4. Batched facts for every QID ---------------------------------
		// Claim QIDs first (they must survive the cap), then the links.
		std::vector<std::string> order;
		std::set<std::string>    seen;
		auto push = [&](const std::string& q)
		{
			if (!q.empty() && q != topicQid && seen.insert(q).second)
				order.push_back(q);
		};
		for (const auto& v : { pParticipant, pCountry, pCause, pEffect, pFollows, pFollowed })
			for (const auto& q : v) push(q);
		for (const auto& [t, q] : links) push(q);
		if (order.size() > 200) order.resize(200);   // ~4 batch calls, plenty

		std::unordered_map<std::string, Ent> ents;
		// Link titles win over Wikidata labels (they match the article text).
		for (const auto& [t, q] : links)
		{
			Ent& e = ents[q];
			e.Qid   = q;
			e.Title = t;
		}

		for (size_t i = 0; i < order.size() && !m_Cancel.load(); i += 50)
		{
			std::string ids;
			for (size_t k = i; k < order.size() && k < i + 50; ++k)
			{
				if (!ids.empty()) ids += "|";
				ids += order[k];
			}
			const std::string path =
				"/w/api.php?action=wbgetentities&ids=" + UrlEncode(ids) +
				"&props=claims%7Cdescriptions%7Clabels&languages=en&format=json";
			HttpResponse r;
			if (!HttpsGet(L"www.wikidata.org", std::wstring(path.begin(), path.end()), r, &m_Http))
				continue;
			for (size_t k = i; k < order.size() && k < i + 50; ++k)
			{
				const std::string block = EntityBlock(r.Body, order[k]);
				if (block.empty()) continue;
				Ent& e = ents[order[k]];
				e.Qid = order[k];
				ParseEntity(block, e);
			}
		}
		if (m_Cancel.load()) { finish(); return; }

		// ---- 4b. M113: borrow coordinates for coordless people / events ------
		// A person stands at their birthplace, an abstract affair at its
		// location / country / first participant. Most fallback targets were
		// already fetched (they tend to be linked entities); only the misses
		// cost extra requests, batched.
		{
			std::set<std::string> need;
			for (const auto& [q, e] : ents)
			{
				if (e.HasCoords || e.FallbackLocQid.empty()) continue;
				if (e.Kind != HitKind::Person && e.Kind != HitKind::Event &&
				    e.Kind != HitKind::Policy) continue;
				if (!ents.count(e.FallbackLocQid))
					need.insert(e.FallbackLocQid);
			}
			std::unordered_map<std::string, std::pair<float, float>> extra;
			std::vector<std::string> needV(need.begin(), need.end());
			if (needV.size() > 50) needV.resize(50);
			for (size_t i = 0; i < needV.size() && !m_Cancel.load(); i += 50)
			{
				std::string ids;
				for (size_t k = i; k < needV.size() && k < i + 50; ++k)
				{
					if (!ids.empty()) ids += "|";
					ids += needV[k];
				}
				const std::string path =
					"/w/api.php?action=wbgetentities&ids=" + UrlEncode(ids) +
					"&props=claims&format=json";
				HttpResponse r;
				if (!HttpsGet(L"www.wikidata.org", std::wstring(path.begin(), path.end()), r, &m_Http))
					continue;
				for (size_t k = i; k < needV.size() && k < i + 50; ++k)
				{
					const std::string block = EntityBlock(r.Body, needV[k]);
					if (block.empty()) continue;
					const size_t p625 = block.find("\"P625\"");
					if (p625 == std::string::npos) continue;
					double lat = 0.0, lon = 0.0;
					if (JsonNum(block, "latitude", p625, lat) &&
					    JsonNum(block, "longitude", p625, lon))
						extra[needV[k]] = { (float)lat, (float)lon };
				}
			}
			for (auto& [q, e] : ents)
			{
				if (e.HasCoords || e.FallbackLocQid.empty()) continue;
				if (e.Kind != HitKind::Person && e.Kind != HitKind::Event &&
				    e.Kind != HitKind::Policy) continue;
				auto in = ents.find(e.FallbackLocQid);
				if (in != ents.end() && in->second.HasCoords)
				{
					e.Lat = in->second.Lat; e.Lon = in->second.Lon; e.HasCoords = true;
					continue;
				}
				auto ex = extra.find(e.FallbackLocQid);
				if (ex != extra.end())
				{
					e.Lat = ex->second.first; e.Lon = ex->second.second; e.HasCoords = true;
				}
			}
		}

		// ---- 5. Salience: objective mention counts ---------------------------
		for (auto& [q, e] : ents)
		{
			if (e.Title.empty()) continue;
			const std::string lowTitle = Lower(e.Title);
			e.Lead = CountMentions(lowText.substr(0, leadLen), lowTitle);
			e.Body = CountMentions(lowText, lowTitle) - e.Lead;
			if (e.Body < 0) e.Body = 0;
			if (e.Kind == HitKind::Country)
			{
				for (const auto& [country, dem] : Demonyms())
				{
					if (lowTitle.find(country) == std::string::npos) continue;
					const int total = CountMentions(lowText, dem);
					const int lead  = CountMentions(lowText.substr(0, leadLen), dem);
					e.Lead += lead;
					e.Body += total - lead;   // don't double-weight the lead
				}
			}
		}
		for (const auto& q : pParticipant) { auto it = ents.find(q); if (it != ents.end()) it->second.Participant = true; }
		for (const auto& q : pCountry)     { auto it = ents.find(q); if (it != ents.end()) it->second.P17 = true; }

		// ---- 6. Assemble the result ------------------------------------------
		// Countries: typed as Country, or named by P17/P710.
		{
			std::vector<const Ent*> cs;
			for (const auto& [q, e] : ents)
				if (e.Kind == HitKind::Country && !e.Title.empty() &&
				    (e.Raw() > 0.0f || e.Participant || e.P17))
					cs.push_back(&e);
			std::sort(cs.begin(), cs.end(),
				[](const Ent* a, const Ent* b) { return a->Raw() > b->Raw(); });
			if (cs.size() > 12) cs.resize(12);

			float maxRaw = 1.0f;
			for (const Ent* e : cs) maxRaw = std::max(maxRaw, e->Raw());

			for (const Ent* e : cs)
			{
				AnalysisCountry c;
				c.Name     = e->Title;
				c.Strength = std::min(1.0f, std::max(0.05f, e->Raw() / maxRaw));
				const int mentions = e->Lead + e->Body;
				c.Role = e->Participant
					? "participant (Wikidata P710), " + std::to_string(mentions) + " mention(s)"
					: std::to_string(mentions) + " mention(s) in the article";
				// Location: main-thread snapshot first, then the entity's P625.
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
				if (!c.HasLocation && e->HasCoords)
				{
					c.Location    = LatLon{ e->Lat, e->Lon };
					c.HasLocation = true;
				}
				res.Countries.push_back(std::move(c));
			}
		}

		// People and related events / policies, by salience.
		{
			std::vector<const Ent*> ps, rs;
			for (const auto& [q, e] : ents)
			{
				if (e.Title.empty()) continue;
				if (e.Kind == HitKind::Person && e.Raw() > 0.0f) ps.push_back(&e);
				if ((e.Kind == HitKind::Event || e.Kind == HitKind::Policy ||
				     e.Kind == HitKind::Region) && e.Raw() > 0.0f)
					rs.push_back(&e);
			}
			auto bySalience = [](const Ent* a, const Ent* b) { return a->Raw() > b->Raw(); };
			std::sort(ps.begin(), ps.end(), bySalience);
			std::sort(rs.begin(), rs.end(), bySalience);
			if (ps.size() > 10) ps.resize(10);
			if (rs.size() > 10) rs.resize(10);
			for (const Ent* e : ps) res.People.push_back(MakeHit(*e));
			for (const Ent* e : rs) res.Related.push_back(MakeHit(*e));
		}

		// The knowledge graph's own causal chain. No model: these edges were
		// entered by Wikidata editors (P828 has-cause, P155 follows, P1542
		// has-effect, P156 followed-by).
		{
			auto addNodes = [&](const std::vector<std::string>& qids, const char* why,
			                    std::vector<AnalysisChainNode>& out)
			{
				for (const auto& q : qids)
				{
					auto it = ents.find(q);
					if (it == ents.end() || it->second.Title.empty()) continue;
					AnalysisChainNode n;
					n.Hit  = MakeHit(it->second);
					n.Link = why;
					out.push_back(std::move(n));
				}
			};
			addNodes(pCause,    "cause of the affair (Wikidata P828)",    res.TopicChain);
			addNodes(pFollows,  "immediately precedes it (Wikidata P155)", res.TopicChain);
			addNodes(pEffect,   "effect of the affair (Wikidata P1542)",  res.TopicEffects);
			addNodes(pFollowed, "immediately follows it (Wikidata P156)", res.TopicEffects);

			auto byYear = [](const AnalysisChainNode& a, const AnalysisChainNode& b)
			{
				const bool ay = a.Hit.Year != INT_MIN, by = b.Hit.Year != INT_MIN;
				if (ay && by) return a.Hit.Year < b.Hit.Year;
				return ay && !by;
			};
			std::stable_sort(res.TopicChain.begin(),   res.TopicChain.end(),   byYear);
			std::stable_sort(res.TopicEffects.begin(), res.TopicEffects.end(), byYear);
		}

		// Epicentre fallback: the strongest located country.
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

		res.Ok = !res.Countries.empty() || !res.People.empty() || !res.Related.empty();
		if (!res.Ok) res.Error = "The article's links resolved to no typed entities.";
		HZ_INFO("WebEntityGraph: '{}' -> {} countries, {} people, {} related, "
		        "{} cause / {} effect node(s), from {} link(s). No AI involved.",
			res.Topic, res.Countries.size(), res.People.size(), res.Related.size(),
			res.TopicChain.size(), res.TopicEffects.size(), links.size());
		finish();
	}

} // namespace HistoricalMap
