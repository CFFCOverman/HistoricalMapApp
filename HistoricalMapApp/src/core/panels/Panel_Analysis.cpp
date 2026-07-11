// Panel_Analysis.cpp — 分析/Viz/Ask(异同分析器一半)从 HistoricalMapLayer.cpp 搬出(解耦 阶段一)。
// 仍是 HistoricalMapLayer:: 方法;file-local Viz helper 随方法一并迁入。

#include "HistoricalMapLayer.h"
#include "UiHelpers.h"
#include "Palette.h"

#include <imgui.h>
#include <imgui_internal.h>   // PushItemFlag — see UiBeginDisabled below
#include <glm/gtc/matrix_transform.hpp>

#include <Hazel/Renderer/Renderer2D.h>
#include <Hazel/Renderer/RenderCommand.h>
#include <Hazel/Core/Input.h>
#include <Hazel/Core/Application.h>
#include <Hazel/Events/MouseEvent.h>
#include <Hazel/Events/ApplicationEvent.h>
#include <Hazel/Events/KeyEvent.h>

#include <filesystem>
#include <fstream>
#include <cstring>
#include <cctype>
#include <cmath>
#include <algorithm>
#include <unordered_set>

#include "RegionLoader.h"
#include "EventLoader.h"
#include "CityLoader.h"
#include "CountryLoader.h"
#include "AdminLoader.h"
#include "PersonLoader.h"
#include "StubWikipediaClient.h"
#include "HttpsWikipediaClient.h"
#include "StubAIEventClient.h"
#include "LocalAIEventClient.h"
#include "YearFormat.h"
#include "SessionState.h"
#include "AnalysisHistory.h"
#include "Localization.h"
#include "DataLocalization.h"
#include "LoadingScreen.h"
#include "AiEventGen.h"
#include "AiPersonGen.h"
#include "AiCountryFacts.h"
#include "CurrentEvents.h"
#include "Http.h"
#include "Triangulate.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include "Palette.h"

namespace HistoricalMap {

// --- file-local Viz helpers (随 ApplyVizDirectives/RunAsk 一起搬) ---

	static size_t VizJsonStr(const std::string& j, const std::string& key, std::string& out)
	{
		out.clear();
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat);
		if (k == std::string::npos) return std::string::npos;
		size_t cl = j.find(':', k + pat.size());
		if (cl == std::string::npos) return std::string::npos;
		size_t q = j.find('"', cl);
		if (q == std::string::npos) return std::string::npos;
		for (size_t i = q + 1; i < j.size(); ++i)
		{
			if (j[i] == '\\') { if (i + 1 < j.size()) out += j[++i]; continue; }
			if (j[i] == '"') return k;
			out += j[i];
		}
		return std::string::npos;
	}

	static bool VizJsonNum(const std::string& j, const std::string& key, double& out)
	{
		const std::string pat = "\"" + key + "\"";
		size_t k = j.find(pat);
		if (k == std::string::npos) return false;
		size_t cl = j.find(':', k + pat.size());
		if (cl == std::string::npos) return false;
		size_t i = cl + 1;
		while (i < j.size() && std::isspace((unsigned char)j[i])) ++i;
		const size_t start = i;
		if (i < j.size() && (j[i] == '-' || j[i] == '+')) ++i;
		bool digits = false;
		while (i < j.size() && (std::isdigit((unsigned char)j[i]) || j[i] == '.'))
		{
			if (std::isdigit((unsigned char)j[i])) digits = true;
			++i;
		}
		if (!digits) return false;
		out = std::strtod(j.substr(start, i - start).c_str(), nullptr);
		return true;
	}

	static std::vector<std::string> VizSplitObjects(const std::string& j)
	{
		std::vector<std::string> out;
		const std::string pat = "\"viz\"";
		size_t k = j.find(pat);
		if (k == std::string::npos) return out;
		size_t arr = j.find('[', k + pat.size());
		if (arr == std::string::npos) return out;
		int depth = 0; bool inStr = false; size_t objStart = std::string::npos;
		for (size_t i = arr + 1; i < j.size(); ++i)
		{
			const char ch = j[i];
			if (inStr) { if (ch == '\\') ++i; else if (ch == '"') inStr = false; continue; }
			if (ch == '"') inStr = true;
			else if (ch == '{') { if (depth++ == 0) objStart = i; }
			else if (ch == '}') { if (--depth == 0 && objStart != std::string::npos) out.push_back(j.substr(objStart, i - objStart + 1)); }
			else if (ch == ']' && depth == 0) break;
		}
		return out;
	}

	static int VizColorIdx(const std::string& s)
	{
		if (s == "blue") return 1;
		if (s == "red")  return 2;
		if (s == "teal") return 3;
		return 0;   // gold
	}

	// The tool contract appended to every AI system prompt that may want to
	// SHOW something. Names only — the app owns every coordinate (M104).
	static std::string VizToolPrompt()
	{
		return
			"\n\nGLOBE TOOL: after your answer, on a NEW line, you may write [[VIZ]] "
			"followed by ONE JSON object:\n"
			"{\"viz\":[{\"op\":\"mark\",\"target\":\"<entity name>\",\"color\":\"gold|blue|red|teal\","
			"\"size\":0.2-1.0,\"note\":\"<=8 words\"},"
			"{\"op\":\"link\",\"from\":\"<name>\",\"to\":\"<name>\",\"color\":\"gold\"},"
			"{\"op\":\"flyto\",\"target\":\"<name>\"},"
			"{\"op\":\"year\",\"value\":<integer, negative = BCE>}]}\n"
			"Use 3 to 10 ops that best SHOW on a 3D globe what the user is trying "
			"to understand. Targets are real place/entity names (countries, "
			"cities, events, people) - NEVER coordinates; the app looks every "
			"location up. If nothing is worth showing, omit [[VIZ]] entirely.";
	}

	// Resolve an entity name to a point using the LOCAL layers first —
	// cities, countries, people, events, civilizations, pinned web hits.
	bool HistoricalMapLayer::ResolveEntityPoint(const std::string& name, LatLon& out) const
	{
		if (name.empty()) return false;
		auto low = [](const std::string& s)
		{
			std::string o = s;
			for (char& ch : o) ch = (char)std::tolower((unsigned char)ch);
			return o;
		};
		const std::string q = low(name);
		auto match = [&](const std::string& n)
		{
			const std::string ln = low(n);
			return ln == q ||
			       (q.size() >= 4 && ln.find(q) != std::string::npos) ||
			       (ln.size() >= 4 && q.find(ln) != std::string::npos);
		};

		for (const auto& ct : m_Cities.All())
			if (match(ct.Name)) { out = ct.Location; return true; }
		if (const Country* co = m_Countries.Find(name)) { out = co->Location; return true; }
		for (const auto& pr : m_People.All())
			if (match(pr.Name) || (!pr.AlternateName.empty() && pr.AlternateName == name))
			{
				if (pr.BirthPlace.Latitude != 0.0f || pr.BirthPlace.Longitude != 0.0f)
				{
					out = pr.BirthPlace;
					return true;
				}
			}
		for (const auto& e : m_Events.All())
			if (match(e.Name)) { out = e.Location; return true; }
		for (const auto& cv : m_Regions.All())
			if (match(cv.Name) && !cv.Snapshots.empty())
			{
				const auto& bb = cv.Snapshots.front().BBox;
				out = LatLon{ (bb.MinLat + bb.MaxLat) * 0.5f,
				              (bb.MinLon + bb.MaxLon) * 0.5f };
				return true;
			}
		if (const SearchHit* hh = FindPinnedHit(name))
			if (hh->HasCoords) { out = LatLon{ hh->Lat, hh->Lon }; return true; }
		return false;
	}

	// A grounded coordinate arrived (local pass or Wikidata) — apply it to
	// every mark/link that was waiting for this title.
	void HistoricalMapLayer::ApplyVizCoord(const std::string& title, const LatLon& loc)
	{
		for (auto& m : m_VizMarks)
			if (!m.HasLoc && m.Target == title)
			{
				m.Loc    = loc;
				m.HasLoc = true;
				if (m.Fly)
				{
					m.Fly = false;
					m_OrbitCamera.SetTargetYaw(loc.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(loc.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(170.0f);
					m_IdleSeconds = 0.0f;
				}
			}
		for (auto& l : m_VizLinks)
		{
			if (!l.HasA && l.From == title) { l.A = loc; l.HasA = true; }
			if (!l.HasB && l.To   == title) { l.B = loc; l.HasB = true; }
		}
	}

	// Ground the still-unresolved viz targets through the Wikidata funnel on
	// a worker thread; coordinates land back on the main thread.
	void HistoricalMapLayer::ResolveVizTargets()
	{
		std::vector<SearchHit> need;
		auto want = [&](const std::string& t)
		{
			if (t.empty()) return;
			for (const auto& n : need) if (n.Title == t) return;
			SearchHit s;
			s.Title    = t;
			s.Channel  = Channel_Web;
			s.Provider = "viz";
			need.push_back(std::move(s));
		};
		for (const auto& m : m_VizMarks) if (!m.HasLoc) want(m.Target);
		for (const auto& l : m_VizLinks)
		{
			if (!l.HasA) want(l.From);
			if (!l.HasB) want(l.To);
		}
		if (need.empty()) return;

		// One worker at a time — reap the previous run first.
		m_VizCancel.store(true);
		HttpAbort(&m_VizHttp);
		if (m_VizThread.joinable()) m_VizThread.join();
		m_VizCancel.store(false);

		m_VizThread = std::thread([this, need]() mutable
		{
			GroundHits(need, &m_VizHttp);
			if (m_VizCancel.load()) return;
			Hazel::Application::Get().SubmitToMainThread([this, need = std::move(need)]()
			{
				for (const auto& hh : need)
					if (hh.HasCoords)
						ApplyVizCoord(hh.Title, LatLon{ hh.Lat, hh.Lon });
			});
		});
	}

	// Parse + execute the AI's [[VIZ]] block, returning the prose with the
	// block stripped. Missing/absent block → text passes through untouched.
	std::string HistoricalMapLayer::ApplyVizDirectives(std::string text)
	{
		size_t cut = text.find("[[VIZ]]");
		std::string json;
		if (cut != std::string::npos)
		{
			json = text.substr(cut + 7);
			while (cut > 0 && (text[cut - 1] == '\n' || text[cut - 1] == '\r' ||
			                   text[cut - 1] == ' '))
				--cut;
			text.resize(cut);
		}
		else
		{
			const size_t v = text.find("{\"viz\"");
			if (v == std::string::npos) return text;
			json = text.substr(v);
			text.resize(v);
		}

		m_VizMarks.clear();
		m_VizLinks.clear();
		m_ShowVizOverlay = true;

		for (const std::string& obj : VizSplitObjects(json))
		{
			std::string op;
			VizJsonStr(obj, "op", op);
			if (op == "year")
			{
				double y = 0.0;
				if (VizJsonNum(obj, "value", y))
					m_Year = glm::clamp((int)y, m_YearMin, m_YearMax);
			}
			else if (op == "flyto")
			{
				VizMark m;
				VizJsonStr(obj, "target", m.Target);
				if (m.Target.empty()) continue;
				m.Fly  = true;
				m.Size = 0.0f;   // invisible: a pure camera move
				if (ResolveEntityPoint(m.Target, m.Loc))
				{
					m.HasLoc = true;
					m.Fly    = false;
					m_OrbitCamera.SetTargetYaw(m.Loc.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(m.Loc.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(170.0f);
					m_IdleSeconds = 0.0f;
				}
				m_VizMarks.push_back(std::move(m));
			}
			else if (op == "mark")
			{
				VizMark m;
				VizJsonStr(obj, "target", m.Target);
				if (m.Target.empty()) continue;
				std::string col;
				VizJsonStr(obj, "color", col);
				m.Color = VizColorIdx(col);
				double s = 0.6;
				if (VizJsonNum(obj, "size", s))
					m.Size = (float)std::min(1.0, std::max(0.2, s));
				VizJsonStr(obj, "note", m.Note);
				m.HasLoc = ResolveEntityPoint(m.Target, m.Loc);
				m_VizMarks.push_back(std::move(m));
				if (m_VizMarks.size() >= 12) continue;
			}
			else if (op == "link")
			{
				VizLink l;
				VizJsonStr(obj, "from", l.From);
				VizJsonStr(obj, "to",   l.To);
				if (l.From.empty() || l.To.empty()) continue;
				std::string col;
				VizJsonStr(obj, "color", col);
				l.Color = VizColorIdx(col);
				VizJsonStr(obj, "note", l.Note);
				l.HasA = ResolveEntityPoint(l.From, l.A);
				l.HasB = ResolveEntityPoint(l.To,   l.B);
				m_VizLinks.push_back(std::move(l));
				if (m_VizLinks.size() >= 8) continue;
			}
			if (m_VizMarks.size() >= 12 && m_VizLinks.size() >= 8) break;
		}

		ResolveVizTargets();   // Wikidata for whatever the local layers missed
		return text;
	}

	// M141: every "+ Ask AI" goes through here — dedup by kind+name, and
	// pop the Ask AI window so the user sees the collection grow (same feel
	// as the Analyze bracket).
	// M142: file an item into the AI library WITHOUT popping the window — the
	// silent half of AddToAskBasket, so a deep dive can collect its subject
	// without stealing focus from the answer.
	void HistoricalMapLayer::AddToLibrary(BasketItem item)
	{
		for (const auto& b : m_Basket)
			if (b.Kind == item.Kind && b.Name == item.Name) return;
		m_Basket.push_back(std::move(item));
	}

	void HistoricalMapLayer::AddToAskBasket(BasketItem item)
	{
		AddToLibrary(std::move(item));
		m_ShowAskAI = true;   // the explicit "+ library" gesture opens the library
	}

	// M142: the one behavior behind 发展 / 询问AI / +AI. It produces ONE rich
	// LLM answer about `subject` (background, actors, timeline, causes,
	// consequences — the deep answer), files the subject into the AI library so
	// it joins the pool the user later picks from for follow-up deep questions,
	// and lets the analysis pass classify + save-to-disk + land its elements on
	// the globe automatically. `openLibrary` pops the library for the
	// collect-oriented entry points (+AI, 询问AI); 发展 leaves focus on the answer.
	void HistoricalMapLayer::RunDeepDive(const std::string& subject, BasketKind kind, bool openLibrary)
	{
		if (subject.empty()) return;
		AddToLibrary({ kind, subject });
		if (openLibrary) m_ShowAskAI = true;
		RunAnalysisDispatch(subject, /*autoFile=*/true);
	}

	std::string HistoricalMapLayer::ComposeComparisonAnalysis() const
	{
		// Offline "AI": a deterministic similarities-and-differences report
		// over the basket, drawing on the databases and the TF-IDF index.
		struct Item
		{
			std::string Name;
			const char* Kind = "?";
			int    Y0 = 0, Y1 = 0;
			bool   HasYears = false;
			LatLon Loc{ 0.0f, 0.0f };
			bool   HasLoc = false;
			int    EventIndex = -1;   // for cosine similarity between events
			int    PersonRef  = -1;   // M119: index into m_People.All()
			std::unordered_set<std::string> Tokens;
		};

		auto tokenize = [](const std::string& text, std::unordered_set<std::string>& out)
		{
			static const std::unordered_set<std::string> kStop = {
				"the", "and", "with", "from", "that", "this", "were", "was",
				"are", "for", "into", "over", "under", "its", "his", "her",
				"their", "after", "before", "between", "which", "who", "had",
				"has", "have", "not", "but", "all", "one", "two", "first",
				"more", "most", "when", "where", "then", "than", "them",
				"they", "there", "also", "been", "being", "became", "against",
				"some", "such", "while", "within", "later", "early", "still",
			};
			std::string cur;
			auto flush = [&]()
			{
				if (cur.size() >= 4 && !kStop.count(cur)) out.insert(cur);
				cur.clear();
			};
			for (char ch : text)
			{
				const unsigned char c = (unsigned char)ch;
				if (std::isalnum(c)) cur += (char)std::tolower(c);
				else flush();
			}
			flush();
		};

		// Resolve basket entries against the databases.
		std::vector<Item> items;
		for (const auto& b : m_Basket)
		{
			Item it;
			it.Name = b.Name;
			if (b.Kind == BasketKind::Civ)
			{
				it.Kind = T("civilization");
				for (const auto& c : m_Regions.All())
					if (c.Name == b.Name)
					{
						it.Y0 = c.FirstYear(); it.Y1 = c.LastYear(); it.HasYears = true;
						if (!c.Snapshots.empty())
						{
							const auto& bb = c.Snapshots.front().BBox;
							it.Loc = { (bb.MinLat + bb.MaxLat) * 0.5f,
							           (bb.MinLon + bb.MaxLon) * 0.5f };
							it.HasLoc = true;
						}
						tokenize(c.Name + " " + c.Summary, it.Tokens);
						for (const auto& m : c.Mentions) tokenize(m, it.Tokens);
						break;
					}
			}
			else if (b.Kind == BasketKind::Evt)
			{
				it.Kind = T("event");
				const auto& all = m_Events.All();
				for (int i = 0; i < (int)all.size(); ++i)
					if (all[i].Name == b.Name)
					{
						it.Y0 = it.Y1 = all[i].Year; it.HasYears = true;
						it.Loc = all[i].Location;    it.HasLoc = true;
						it.EventIndex = i;
						tokenize(all[i].Name + " " + all[i].Description + " " + all[i].CivName, it.Tokens);
						break;
					}
			}
			else if (b.Kind == BasketKind::Per)   // M119: people compare too
			{
				it.Kind = T("person");
				const auto& all = m_People.All();
				for (int i = 0; i < (int)all.size(); ++i)
					if (all[i].Name == b.Name)
					{
						const auto& p = all[i];
						it.Y0 = p.BirthYear; it.Y1 = p.DeathYear;
						it.HasYears = (p.BirthYear != 0 || p.DeathYear != 0);
						it.Loc = p.BirthPlace;
						it.HasLoc = (p.BirthPlace.Latitude != 0.0f || p.BirthPlace.Longitude != 0.0f);
						it.PersonRef = i;
						tokenize(p.Name + " " + p.AlternateName + " " + p.Description + " " + p.CivName, it.Tokens);
						for (const auto& le : p.Timeline) tokenize(le.Text, it.Tokens);
						break;
					}
			}
			else if (b.Kind == BasketKind::Cnt)   // M119: present-day countries
			{
				it.Kind = T("country");
				if (const Country* co = m_Countries.Find(b.Name))
				{
					it.Loc = co->Location; it.HasLoc = true;
					tokenize(co->Name + " " + co->Capital + " " + co->Region + " " + co->Government, it.Tokens);
					for (const auto& lg : co->Languages) tokenize(lg, it.Tokens);
				}
			}
			else if (b.Kind == BasketKind::Web)   // M119: pinned web entities
			{
				it.Kind = T("web entity");
				if (const SearchHit* h = FindPinnedHit(b.Name))
				{
					if (h->Year != INT_MIN) { it.Y0 = it.Y1 = h->Year; it.HasYears = true; }
					if (h->HasCoords) { it.Loc = LatLon{ h->Lat, h->Lon }; it.HasLoc = true; }
					tokenize(h->Title + " " + h->Snippet, it.Tokens);
				}
			}
			else
			{
				it.Kind = T("city");
				for (const auto& c : m_Cities.All())
					if (c.Name == b.Name)
					{
						if (c.FoundedYear != 0) { it.Y0 = c.FoundedYear; it.Y1 = m_YearMax; it.HasYears = true; }
						it.Loc = c.Location; it.HasLoc = true;
						tokenize(c.Name + " " + c.Description, it.Tokens);
						for (const auto& k : c.Keywords) tokenize(k, it.Tokens);
						break;
					}
			}
			items.push_back(std::move(it));
			if (items.size() >= 4) break;   // keep the report readable
		}
		if (items.size() < 2)
			return "Add at least two items to the basket, then analyze.";

		auto distKm = [](const LatLon& a, const LatLon& b)
		{
			const float R  = 6371.0f;
			const float la1 = glm::radians(a.Latitude);
			const float la2 = glm::radians(b.Latitude);
			const float dla = la2 - la1;
			const float dlo = glm::radians(b.Longitude - a.Longitude);
			const float h = std::sin(dla * 0.5f) * std::sin(dla * 0.5f) +
			                std::cos(la1) * std::cos(la2) *
			                std::sin(dlo * 0.5f) * std::sin(dlo * 0.5f);
			return 2.0f * R * std::asin(std::min(1.0f, std::sqrt(h)));
		};

		// M123: document frequencies over the event corpus — rare, meaningful
		// words ("tariff", "blockade") outrank filler when themes are ranked.
		std::unordered_map<std::string, int> df;
		for (const auto& e : m_Events.All())
		{
			std::unordered_set<std::string> toks;
			tokenize(e.Name + " " + e.Description + " " + e.CivName, toks);
			for (const auto& t : toks) df[t]++;
		}
		const float nDocs = (float)std::max<size_t>(m_Events.All().size(), 1);
		auto idf = [&](const std::string& t) -> float
		{
			auto it = df.find(t);
			return std::log(1.0f + nDocs / (float)((it == df.end() ? 0 : it->second) + 1));
		};
		// M123: name the geography instead of only counting kilometres.
		auto placeName = [&](const LatLon& p) -> std::string
		{
			const City* nc = m_Cities.Nearest(p, 15.0f);
			return nc ? nc->Name : std::string();
		};

		std::string out = "Comparison analysis (offline synthesis)\n";

		for (size_t a = 0; a < items.size(); ++a)
		for (size_t b = a + 1; b < items.size(); ++b)
		{
			const Item& A = items[a];
			const Item& B = items[b];
			out += "\n== " + A.Name + "  vs  " + B.Name + " ==\n";

			// --- Similarities ---
			out += "Similarities:\n";
			int simCount = 0;
			if (std::string(A.Kind) == B.Kind)
			{
				out += "- Both are " + std::string(A.Kind) + "s.\n";
				++simCount;
			}
			if (A.HasYears && B.HasYears)
			{
				const int overlap = std::min(A.Y1, B.Y1) - std::max(A.Y0, B.Y0);
				if (overlap >= 0)
				{
					out += "- Contemporaries: their timelines overlap for " +
					       std::to_string(overlap) + " year(s) around " +
					       FormatYear((std::min(A.Y1, B.Y1) + std::max(A.Y0, B.Y0)) / 2) + ".\n";
					++simCount;
				}
			}
			if (A.HasLoc && B.HasLoc)
			{
				const float km = distKm(A.Loc, B.Loc);
				if (km < 1500.0f)
				{
					out += "- Same region: only about " +
					       std::to_string((int)km) + " km apart";
					const std::string pa = placeName(A.Loc), pb = placeName(B.Loc);   // M123
					if (!pa.empty() && pa == pb)       out += " (both near " + pa + ")";
					else if (!pa.empty() && !pb.empty()) out += " (" + pa + " / " + pb + ")";
					out += ".\n";
					++simCount;
				}
			}
			// Shared themes — intersection of token sets. M123: ranked by IDF,
			// so rare meaningful words beat long common ones.
			size_t sharedThemeCount = 0;
			{
				std::vector<std::string> shared;
				for (const auto& t : A.Tokens)
					if (B.Tokens.count(t)) shared.push_back(t);
				sharedThemeCount = shared.size();
				std::sort(shared.begin(), shared.end(),
					[&](const std::string& x, const std::string& y)
					{
						const float ix = idf(x), iy = idf(y);
						return ix != iy ? ix > iy : x < y;
					});
				if (!shared.empty())
				{
					std::string joined;
					for (size_t i = 0; i < shared.size() && i < 6; ++i)
						joined += (i ? ", " : "") + shared[i];
					out += "- Shared themes: " + joined + ".\n";
					++simCount;
				}
			}
			if (A.EventIndex >= 0 && B.EventIndex >= 0)
			{
				const auto sims = m_Similarity.TopSimilar(A.EventIndex, (int)m_Similarity.Size());
				for (const auto& m : sims)
					if (m.EventIndex == B.EventIndex)
					{
						out += "- Text similarity score: " +
						       std::to_string((int)(m.Score * 100.0f)) + "%.\n";
						++simCount;
						break;
					}
			}

			// M119: person-aware rules - person vs person and person vs event.
			if (A.PersonRef >= 0 && B.PersonRef >= 0)
			{
				const auto& pa = m_People.All()[A.PersonRef];
				const auto& pb = m_People.All()[B.PersonRef];
				if (!pa.CivName.empty() && pa.CivName == pb.CivName)
				{
					out += "- Same civilization/affiliation: " + pa.CivName + ".\n";
					++simCount;
				}
				int shared = 0; std::string firstShared;
				for (const auto& e : m_Events.All())
				{
					const std::string blob = e.Name + " " + e.Description;
					if (blob.find(pa.Name) != std::string::npos &&
					    blob.find(pb.Name) != std::string::npos)
					{
						if (shared == 0) firstShared = e.Name;
						++shared;
					}
				}
				if (shared > 0)
				{
					out += "- Linked by " + std::to_string(shared) +
					       " shared event(s), e.g. " + firstShared + ".\n";
					++simCount;
				}
			}
			{
				auto personVsEvent = [&](const Item& P, const Item& E)
				{
					if (P.PersonRef < 0 || E.EventIndex < 0) return;
					const auto& p  = m_People.All()[P.PersonRef];
					const auto& ev = m_Events.All()[E.EventIndex];
					if (p.BirthYear != 0 && ev.Year >= p.BirthYear && ev.Year <= p.DeathYear)
					{
						out += "- " + p.Name + " was alive when " + ev.Name +
						       " happened (aged about " +
						       std::to_string(ev.Year - p.BirthYear) + ").\n";
						++simCount;
					}
					if ((ev.Name + " " + ev.Description).find(p.Name) != std::string::npos)
					{
						out += "- The event names " + p.Name + " directly.\n";
						++simCount;
					}
					if (!p.CivName.empty() && p.CivName == ev.CivName)
					{
						out += "- Both belong to " + p.CivName + ".\n";
						++simCount;
					}
				};
				personVsEvent(A, B);
				personVsEvent(B, A);
			}
			// M123: direct connections — events that mention BOTH subjects, for
			// any pair of kinds (the Per×Per case is covered above).
			if (!(A.PersonRef >= 0 && B.PersonRef >= 0) &&
			    A.Name != B.Name && A.Name.size() >= 4 && B.Name.size() >= 4)
			{
				int link = 0; std::string first;
				for (const auto& e : m_Events.All())
				{
					const std::string blob = e.Name + " " + e.Description;
					if (blob.find(A.Name) != std::string::npos &&
					    blob.find(B.Name) != std::string::npos)
					{
						if (link == 0) first = e.Name;
						++link;
					}
				}
				if (link > 0)
				{
					out += "- Directly connected: " + std::to_string(link) +
					       " event(s) mention both, e.g. " + first + ".\n";
					++simCount;
				}
			}
			if (simCount == 0)
				out += "- Little in common in the local database.\n";

			// --- Differences ---
			out += "Differences:\n";
			if (std::string(A.Kind) != B.Kind)
				out += "- " + A.Name + " is a " + A.Kind + "; " +
				       B.Name + " is a " + B.Kind + ".\n";
			if (A.HasYears && B.HasYears)
			{
				const int overlap = std::min(A.Y1, B.Y1) - std::max(A.Y0, B.Y0);
				if (overlap < 0)
					out += "- Separated in time by " + std::to_string(-overlap) +
					       " years (" + FormatYear(A.Y1) + " vs " + FormatYear(B.Y0 < A.Y0 ? B.Y1 : B.Y0) + ").\n";
				const int spanA = A.Y1 - A.Y0, spanB = B.Y1 - B.Y0;
				if (spanA > 0 || spanB > 0)
					out += "- " + A.Name + " spans " + std::to_string(spanA) +
					       " year(s); " + B.Name + " spans " + std::to_string(spanB) + ".\n";
			}
			if (A.HasLoc && B.HasLoc)
			{
				const float km = distKm(A.Loc, B.Loc);
				if (km >= 1500.0f)
				{
					out += "- Geographically distant: about " +
					       std::to_string((int)km) + " km apart";
					const std::string pa = placeName(A.Loc), pb = placeName(B.Loc);   // M123
					if (!pa.empty() && !pb.empty()) out += " (" + pa + " vs " + pb + ")";
					out += ".\n";
				}
			}
			// Distinctive themes on each side. M123: ranked by IDF.
			{
				auto uniques = [&](const Item& X, const Item& Y)
				{
					std::vector<std::string> u;
					for (const auto& t : X.Tokens)
						if (!Y.Tokens.count(t)) u.push_back(t);
					std::sort(u.begin(), u.end(),
						[&](const std::string& x, const std::string& y)
						{
							const float ix = idf(x), iy = idf(y);
							return ix != iy ? ix > iy : x < y;
						});
					if (u.size() > 4) u.resize(4);
					std::string joined;
					for (size_t i = 0; i < u.size(); ++i) joined += (i ? ", " : "") + u[i];
					return joined;
				};
				const std::string ua = uniques(A, B), ub = uniques(B, A);
				if (!ua.empty()) out += "- Distinctive to " + A.Name + ": " + ua + ".\n";
				if (!ub.empty()) out += "- Distinctive to " + B.Name + ": " + ub + ".\n";
			}

			// M123: one-line verdict, so the report leads somewhere.
			{
				const size_t uniN = A.Tokens.size() + B.Tokens.size() - sharedThemeCount;
				const float jac = uniN > 0 ? (float)sharedThemeCount / (float)uniN : 0.0f;
				int score = (int)(50.0f * std::min(1.0f, jac * 3.0f));
				if (std::string(A.Kind) == B.Kind) score += 15;
				if (A.HasYears && B.HasYears &&
				    std::min(A.Y1, B.Y1) - std::max(A.Y0, B.Y0) >= 0) score += 20;
				if (A.HasLoc && B.HasLoc && distKm(A.Loc, B.Loc) < 1500.0f) score += 15;
				score = std::min(score, 100);
				out += "Verdict: overall similarity ~" + std::to_string(score) + "% (" +
				       (score >= 60 ? "high" : score >= 30 ? "moderate" : "low") + ").\n";
			}
		}

		out += "\nTip: every word above is clickable - it opens the Reader.";
		return out;
	}

	void HistoricalMapLayer::OpenAskAI(const std::string& query)
	{
		m_ShowAskAI = true;
		RunAsk(query);   // M141: an empty query just opens the window
	}

	// M141: THE ask system (the Simiducer is gone). One conversation,
	// grounded three ways: the MATERIALS the user collected in the bracket
	// (offline digest), the offline retrieval for each question (AIService:
	// related events + routing suggestions), and what the conversation has
	// already established. Every reply may draw on the globe ([[VIZ]]).
	void HistoricalMapLayer::RunAsk(const std::string& query)
	{
		if (query.empty()) return;

		// Offline retrieval first: instant related-event links, the routing
		// chips (Analyze / Judge both sides), and the grounding context.
		m_AskAIAnswer  = m_AIService.Ask(query);
		m_AskFromCache = false;

		// New materials -> new thread (the materials are the subject).
		{
			std::string sig;
			for (const auto& b : m_Basket) sig += b.Name + "\x1f";
			if (sig != m_CmpSig)
			{
				m_CmpSig = sig;
				m_CmpChat.clear();
			}
		}

		m_CmpChat.push_back({ true, query });

		// No LLM configured -> the offline retrieval carries the dialogue.
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_CmpChat.push_back({ false,
				(m_AskAIAnswer.Ok && !m_AskAIAnswer.Text.empty())
					? m_AskAIAnswer.Text
					: std::string(T("(no local matches - configure AI in Settings for full dialogue)")) });
			m_AskState = FetchState::Idle;
			return;
		}

		m_AskState = FetchState::Loading;
		const bool zh = (GetLanguage() == Language::Chinese);
		std::string sys =
			"You are a concise, rigorous historian inside an interactive "
			"3D-globe history app, in an ongoing conversation with the user. "
			"Ground every answer ONLY in the provided materials, the retrieved "
			"context, and what the conversation already established. Use "
			"general knowledge only to connect or explain ideas, never to "
			"invent specific dates, places, or events. If uncertain, say so "
			"briefly. At most 220 words per reply.";
		sys += zh ? " Reply in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87)."
		          : " Reply in English.";
		sys += VizToolPrompt();
		if (!m_Basket.empty())
		{
			sys += "\n\nThe user's collected MATERIALS:\n";
			for (const auto& b : m_Basket)
				sys += "- " + b.Name + "\n";
			if (m_Basket.size() >= 2)
				sys += "\nDatabase digest of the materials:\n" + ComposeComparisonAnalysis();
		}

		// The whole transcript goes to the model. The per-question retrieval
		// context rides only on the SENT copy of the newest user turn, so
		// the transcript the user sees stays clean.
		std::vector<LlmChatTurn> turns;
		turns.reserve(m_CmpChat.size());
		for (const auto& msg : m_CmpChat)
			turns.push_back({ msg.FromUser, msg.Text });
		if (m_AskAIAnswer.Ok && !m_AskAIAnswer.Text.empty() &&
		    !turns.empty() && turns.back().FromUser)
			turns.back().Text +=
				"\n\n[Context retrieved from the app's historical database]\n" +
				m_AskAIAnswer.Text;

		const uint64_t myToken = m_CmpToken.fetch_add(1, std::memory_order_relaxed) + 1;
		m_LlmAsk->ChatAsync(sys, std::move(turns),
			[this, myToken](LlmResult r)
			{
				if (myToken != m_CmpToken.load(std::memory_order_relaxed))
					return;   // the conversation moved on without this reply

				if (r.Ok)
				{
					m_AskFromCache = r.FromCache;
					m_CmpChat.push_back({ false, ApplyVizDirectives(std::move(r.Text)) });
					m_AskState = FetchState::Loaded;
				}
				else
				{
					m_CmpChat.push_back({ false, r.Error.empty()
						? std::string("AI request failed.") : r.Error });
					m_AskState = FetchState::Failed;
				}
			});
	}

} // namespace HistoricalMap
