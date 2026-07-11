// Actions.cpp — HistoricalMapLayer 的逻辑/动作方法(fetch/AI/分析/生成/导航/关系网 等)
// 从 god-file 搬出(解耦 阶段一);仍是 HistoricalMapLayer:: 方法。生命周期留在 HistoricalMapLayer.cpp。

#include "HistoricalMapLayer.h"
#include "UiHelpers.h"
#include "Palette.h"
#include "Paths.h"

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
#include "Paths.h"

namespace HistoricalMap {

// file-local geo helper(随 RefreshElementRelations 迁入)
	static float ElemDistKm(const LatLon& a, const LatLon& b)
	{
		const float R   = 6371.0f;
		const float la1 = glm::radians(a.Latitude);
		const float la2 = glm::radians(b.Latitude);
		const float dla = la2 - la1;
		const float dlo = glm::radians(b.Longitude - a.Longitude);
		const float h = std::sin(dla * 0.5f) * std::sin(dla * 0.5f) +
		                std::cos(la1) * std::cos(la2) *
		                std::sin(dlo * 0.5f) * std::sin(dlo * 0.5f);
		return 2.0f * R * std::asin(std::min(1.0f, std::sqrt(h)));
	}

	void HistoricalMapLayer::StartFetch(const Civilization& civ)
	{
		// Bump the token; any in-flight callbacks with the old token will no-op.
		const uint64_t myToken = m_FetchToken.fetch_add(1, std::memory_order_relaxed) + 1;

		m_FetchResult = {};
		m_FetchState  = FetchState::Loading;

		std::string title = ExtractWikipediaTitle(civ.WikipediaUrl);
		if (title.empty())
		{
			// World-layer polities (M66) carry no curated URL — their name
			// is almost always a valid Wikipedia title (redirects help too).
			title = civ.Name;
			for (auto& ch : title)
				if (ch == ' ') ch = '_';
		}

		// Callback runs on the main thread (the client guarantees it).
		const std::string civName = civ.Name;
		m_Wiki->FetchSummaryAsync(title,
			[this, myToken, civName](WikipediaSummary summary)
			{
				// Stale-result discard: user may have clicked elsewhere or
				// pressed Fetch again with a newer civ before we got here.
				if (myToken != m_FetchToken.load(std::memory_order_relaxed))
					return;

				// If the article genuinely doesn't exist (404 / no extract) —
				// as opposed to a transient rate-limit (429) — mark the polity
				// "attempted" so we stop re-fetching it on every reselection.
				if (!summary.Ok)
				{
					const std::string& e = summary.Error;
					const bool rateLimited = e.find("429") != std::string::npos;
					const bool noArticle =
						e.find("404") != std::string::npos ||
						e.find("no 'extract'") != std::string::npos ||
						e.find("No article") != std::string::npos;
					if (!rateLimited && noArticle)
					{
						m_Regions.ApplyEnrichment(civName, "", "", {});   // marks attempted
						if (m_Selected && m_Selected->Civ.Name == civName)
							m_Selected->Civ.EnrichmentAttempted = true;
					}
				}

				m_FetchResult = std::move(summary);
				m_FetchState  = m_FetchResult.Ok ? FetchState::Loaded : FetchState::Failed;
			});
	}

	void HistoricalMapLayer::CancelFetch()
	{
		// Bumping the token alone is enough to make any in-flight callback
		// no-op; reset the visible UI state too.
		m_FetchToken.fetch_add(1, std::memory_order_relaxed);
		m_FetchState  = FetchState::Idle;
		m_FetchResult = {};
	}

	void HistoricalMapLayer::StartAIBriefing(const Civilization& civ)
	{
		const uint64_t myToken = m_AIToken.fetch_add(1, std::memory_order_relaxed) + 1;

		m_AIResult = {};
		m_AIState  = FetchState::Loading;

		AIEventQuery q;
		q.CivName   = civ.Name;
		q.Year      = m_Year;
		q.Latitude  = m_HasLastClick ? m_LastClickLatLon.Latitude  : 0.0f;
		q.Longitude = m_HasLastClick ? m_LastClickLatLon.Longitude : 0.0f;

		m_AI->FetchAsync(q,
			[this, myToken](AIEventResponse r)
			{
				if (myToken != m_AIToken.load(std::memory_order_relaxed)) return;
				m_AIResult = std::move(r);
				m_AIState  = m_AIResult.Ok ? FetchState::Loaded : FetchState::Failed;
			});
	}

	void HistoricalMapLayer::CancelAIBriefing()
	{
		m_AIToken.fetch_add(1, std::memory_order_relaxed);
		m_AIState  = FetchState::Idle;
		m_AIResult = {};
	}

	void HistoricalMapLayer::ApplyDisplayMode(int mode)
	{
		m_DisplayMode = mode;
		auto* native = (GLFWwindow*)Hazel::Application::Get().GetWindow().GetNativeWindow();
		if (!native) return;
		GLFWmonitor* mon = glfwGetPrimaryMonitor();
		const GLFWvidmode* vm = mon ? glfwGetVideoMode(mon) : nullptr;
		if (!vm) return;

		if (mode == 1)   // maximized, with title bar
		{
			glfwSetWindowMonitor(native, nullptr, 100, 100, 1280, 720, 0);
			glfwSetWindowAttrib(native, GLFW_DECORATED, GLFW_TRUE);
			glfwRestoreWindow(native);
			glfwMaximizeWindow(native);
		}
		else if (mode == 2)   // small window, with title bar
		{
			glfwSetWindowAttrib(native, GLFW_DECORATED, GLFW_TRUE);
			glfwRestoreWindow(native);
			const int w = 1280, h = 720;
			glfwSetWindowMonitor(native, nullptr, (vm->width - w) / 2, (vm->height - h) / 2, w, h, 0);
		}
		else   // 0: borderless fullscreen
		{
			glfwSetWindowAttrib(native, GLFW_DECORATED, GLFW_FALSE);
			glfwSetWindowMonitor(native, nullptr, 0, 0, vm->width, vm->height, 0);
			glfwSetWindowPos(native, 0, 0);
		}
	}

	void HistoricalMapLayer::OpenAiSettings()
	{
		m_MenuPage = MenuPage::SettingsAI;
		AiConfig c = LoadAiConfig();
		m_AiProviderIdx = (c.Provider == "openai") ? 1
		                : (c.Provider == "openai-compat") ? 2 : 0;
		std::snprintf(m_AiKeyBuf,     sizeof(m_AiKeyBuf),     "%s", c.ApiKey.c_str());
		std::snprintf(m_AiModelBuf,   sizeof(m_AiModelBuf),   "%s", c.Model.c_str());
		std::snprintf(m_AiBaseUrlBuf, sizeof(m_AiBaseUrlBuf), "%s", c.BaseUrl.c_str());
		// M121: local model settings.
		m_AiUseLocal = c.UseLocal;
		std::snprintf(m_AiLocalEndpointBuf, sizeof(m_AiLocalEndpointBuf), "%s", c.LocalEndpoint.c_str());
		std::snprintf(m_AiLocalModelBuf,    sizeof(m_AiLocalModelBuf),    "%s", c.LocalModel.c_str());
		m_LocalModelsState = FetchState::Idle;
		m_LocalModelsMsg.clear();
		m_AiTestState = FetchState::Idle;
		m_AiTestMsg.clear();
		FetchLocalModels();   // M126: know immediately whether local AI is ready
	}

	void HistoricalMapLayer::SaveAiSettings()
	{
		// M121: start from the CURRENT config so fields this page doesn't edit
		// (Google search credentials) survive a save.
		AiConfig c = LoadAiConfig();
		c.Provider = (m_AiProviderIdx == 1) ? "openai"
		           : (m_AiProviderIdx == 2) ? "openai-compat" : "anthropic";
		c.ApiKey  = m_AiKeyBuf;
		c.Model   = m_AiModelBuf;     // empty is fine — EffectiveModel() picks a default
		c.BaseUrl = m_AiBaseUrlBuf;
		c.UseLocal      = m_AiUseLocal;          // M121
		c.LocalEndpoint = m_AiLocalEndpointBuf;
		c.LocalModel    = m_AiLocalModelBuf;
		SaveAiConfig(c);
		// Stop any in-flight work, then rebuild EVERY LLM-backed client so the
		// new provider (cloud or local) takes effect everywhere at once: Ask
		// AI, analysis, entity extraction, search AI channel.
		StopCurrentEvents();
		ReloadAiClients();   // M121
		m_AiTestState = FetchState::Idle;
		m_AiTestMsg.clear();
	}

	// M121: ask the local server which models are installed; results feed the
	// Settings page picker. Runs on the LlmAskClient worker; callback lands on
	// the main thread.
	void HistoricalMapLayer::FetchLocalModels()
	{
		if (!m_LlmAsk)
			m_LlmAsk = Hazel::CreateScope<LlmAskClient>(LoadAiConfig());
		m_LocalModelsState = FetchState::Loading;
		m_LocalModelsMsg.clear();
		m_LlmAsk->ListModelsAsync(m_AiLocalEndpointBuf,
			[this](LlmAskClient::ModelList r)
			{
				if (r.Ok)
				{
					m_LocalModelList   = std::move(r.Models);
					m_LocalModelsState = FetchState::Loaded;
					// Nothing picked yet → preselect the first model.
					if (m_AiLocalModelBuf[0] == '\0' && !m_LocalModelList.empty())
						std::snprintf(m_AiLocalModelBuf, sizeof(m_AiLocalModelBuf),
							"%s", m_LocalModelList[0].c_str());
				}
				else
				{
					m_LocalModelsState = FetchState::Failed;
					m_LocalModelsMsg   = r.Error;
				}
			});
	}

	void HistoricalMapLayer::TestAiConnection()
	{
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_AiTestState = FetchState::Failed;
			m_AiTestMsg   = "No API key.";
			return;
		}
		m_AiTestState = FetchState::Loading;
		m_AiTestMsg.clear();
		const uint64_t tok = m_AiTestToken.fetch_add(1, std::memory_order_relaxed) + 1;
		// Nonce in the message so the test always hits the network (not the cache).
		const std::string user = "ping " + std::to_string(tok);
		m_LlmAsk->AskAsync("Connection test. Reply with exactly: OK", user,
			[this, tok](LlmResult r)
			{
				if (tok != m_AiTestToken.load(std::memory_order_relaxed)) return;
				if (r.Ok) { m_AiTestState = FetchState::Loaded; m_AiTestMsg = "OK"; }
				else      { m_AiTestState = FetchState::Failed; m_AiTestMsg = r.Error; }
			});
	}

	void HistoricalMapLayer::GenerateEventsFor(const Civilization& civ)
	{
		if (!m_LlmAsk || !m_LlmAsk->Configured()) return;

		m_GenState = FetchState::Loading;
		m_GenMsg.clear();
		m_GenCiv = civ.Name;
		const uint64_t myToken = m_GenToken.fetch_add(1, std::memory_order_relaxed) + 1;

		const int first = civ.FirstYear();
		const int last  = civ.LastYear();
		const int mid   = (first + last) / 2;

		// Representative territory from the civ's region border data — used both
		// to steer the model and to ground/validate returned coordinates.
		const RegionSnapshot* snap = civ.SnapshotAt(mid);
		if (!snap && !civ.Snapshots.empty()) snap = &civ.Snapshots.front();
		const bool hasBBox = (snap != nullptr);
		BoundingBox bbox = hasBBox ? snap->BBox : BoundingBox{};
		const float clat = hasBBox ? (bbox.MinLat + bbox.MaxLat) * 0.5f : 0.0f;
		const float clon = hasBBox ? (bbox.MinLon + bbox.MaxLon) * 0.5f : 0.0f;

		std::vector<std::string> existing;
		for (const auto& e : m_Events.All())
			if (e.CivName == civ.Name) existing.push_back(e.Name);

		const bool zh = (GetLanguage() == Language::Chinese);
		const std::string sys  = EventGenSystemPrompt(zh);
		const std::string user = EventGenUserPrompt(civ.Name, first, last, clat, clon, 10, existing);
		const std::string civName = civ.Name;

		m_LlmAsk->AskAsync(sys, user,
			[this, myToken, civName, first, last, bbox, hasBBox, clat, clon](LlmResult r)
			{
				if (myToken != m_GenToken.load(std::memory_order_relaxed)) return;
				if (!r.Ok) { m_GenState = FetchState::Failed; m_GenMsg = r.Error; return; }

				std::vector<HistoricalEvent> valid;
				const int margin = 60;
				for (const GenEvent& g : ParseGenEvents(r.Text))
				{
					if (g.Name.empty()) continue;
					if (g.Year < first - margin || g.Year > last + margin) continue;  // era check

					float lat = g.Lat, lon = g.Lon;
					const bool coordsOk = g.HasCoords &&
						lat >= -90.0f && lat <= 90.0f && lon >= -180.0f && lon <= 180.0f;
					// Ground to the civ's territory: snap far-off / missing coords
					// to the region centre (from real border data).
					if (hasBBox)
					{
						const float exp = 20.0f;
						const bool inBox = lat >= bbox.MinLat - exp && lat <= bbox.MaxLat + exp &&
						                   lon >= bbox.MinLon - exp && lon <= bbox.MaxLon + exp;
						if (!coordsOk || !inBox) { lat = clat; lon = clon; }
					}
					else if (!coordsOk) { lat = clat; lon = clon; }

					HistoricalEvent e;
					e.Name = g.Name; e.Description = g.Summary; e.CivName = civName;
					e.Year = g.Year;
					e.Location.Latitude = lat; e.Location.Longitude = lon;
					e.FromAi = true; e.Kind = g.Kind;
					valid.push_back(std::move(e));
				}

				const int added = m_Events.Append(valid);
				m_Similarity.Build(m_Events.All());   // keep search/similarity fresh
				WriteAiEventsFile();
				m_GenState = FetchState::Loaded;
				char buf[48];
				std::snprintf(buf, sizeof(buf), "+%d", added);
				m_GenMsg = buf;
			});
	}

	void HistoricalMapLayer::WriteAiEventsFile() const
	{
		auto esc = [](const std::string& s)
		{
			std::string o;
			for (unsigned char c : s)
			{
				if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
				else if (c == '\n') o += "\\n";
				else if (c == '\r') o += "\\r";
				else if (c == '\t') o += "\\t";
				else if (c >= 0x20) o += (char)c;
			}
			return o;
		};

		std::string json = "{\"type\":\"FeatureCollection\",\"features\":[";
		bool first = true;
		for (const auto& e : m_Events.All())
		{
			if (!e.FromAi) continue;
			if (!first) json += ",";
			first = false;
			char coords[64];
			std::snprintf(coords, sizeof(coords), "%.4f,%.4f",
				e.Location.Longitude, e.Location.Latitude);
			char yr[24];
			std::snprintf(yr, sizeof(yr), "%d", e.Year);
			json += "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[";
			json += coords;
			json += "]},\"properties\":{\"name\":\"" + esc(e.Name) + "\",";
			json += "\"description\":\"" + esc(e.Description) + "\",";
			json += "\"civ\":\"" + esc(e.CivName) + "\",";
			json += "\"kind\":\"" + esc(e.Kind) + "\",";
			json += "\"year\":" + std::string(yr) + ",\"ai\":true}}";
		}
		json += "]}";

		const char* path = "assets/data/events_ai.geojson";
		const std::string tmp = std::string(path) + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("Could not write {}", tmp); return; }
			out << json;
		}
		std::error_code ec;
		std::filesystem::rename(tmp, path, ec);
		if (ec) { std::filesystem::remove(path, ec); std::filesystem::rename(tmp, path, ec); }
	}

	void HistoricalMapLayer::RunRemoteSearch(const std::string& query)
	{
		if (!m_SearchHub || query.empty()) return;

		int channels = 0;
		if (m_SearchWeb) channels |= Channel_Web;
		if (m_SearchAi)  channels |= Channel_Ai;
		if (channels == 0) return;

		m_SearchBusy      = true;
		m_SearchStatus.clear();
		m_RemoteHits.clear();
		m_SearchLastQuery = query;

		const bool autoSave = m_SearchAutoSave;
		const bool google   = m_SearchUseGoogle;

		m_SearchHub->QueryAsync(query, channels, google,
			[this, autoSave](SearchResults r)
			{
				m_SearchBusy = false;
				m_RemoteHits = std::move(r.Hits);

				// Surface each channel's failure independently — Wikipedia being
				// down should not read as "the AI failed".
				std::string status;
				if (!r.WebError.empty()) status += r.WebError;
				if (!r.AiError.empty())
				{
					if (!status.empty()) status += "  |  ";
					status += r.AiError;
				}
				m_SearchStatus = status;

				if (m_RemoteHits.empty()) return;

				// M104: any AI row must be grounded before it can be stored — its
				// coordinates are the model's invention until Wikidata confirms
				// them. Web rows carry real coordinates, so they can go straight
				// to disk; we still ground them when we're grounding anyway,
				// because P31 gives a better type than our regex ever will.
				// M109: web rows need grounding BEFORE an auto-save too. The
				// regex classifier is conservative — anything it can't read
				// stays Article, and Article is not persistable, so "Save to
				// disk" was silently saving nothing. Wikidata P31 gives every
				// row its real type (and P625 real coordinates) first.
				bool hasAi = false;
				for (const auto& h : m_RemoteHits) if (h.FromAi()) { hasAi = true; break; }

				if (hasAi || autoSave)
					GroundRemoteHits(autoSave);   // saves inside, once grounded
			});
	}

	// M104: one place that writes remote hits to disk and merges them live.
	void HistoricalMapLayer::SaveRemoteHits()
	{
		// M108: through the dedup / conflict gate — known-consistent records
		// are marked, conflicting ones refused and reported.
		const SaveOutcome o = SaveHitsChecked(m_RemoteHits);
		if (!o.Any()) return;
		if (!m_SearchStatus.empty()) m_SearchStatus += "  |  ";
		m_SearchStatus += SaveOutcomeText(o);
	}

	// M104: the shared processing funnel. Whatever the channel — Wikipedia,
	// Google or the model — the rows get their type, coordinates and date from
	// Wikidata before they are allowed anywhere near the databases.
	void HistoricalMapLayer::GroundRemoteHits(bool thenSave)
	{
		if (!m_Extractor || m_RemoteHits.empty() || m_GroundBusy) return;

		m_GroundBusy = true;
		m_SearchStatus = T("grounding against Wikidata...");

		// Grounding rewrites a hit's title to Wikidata's canonical one, so the
		// pinned copies and the Info-window selection can no longer be found by
		// name afterwards. Snapshot the old titles and remap by INDEX — the
		// grounder preserves order and length.
		std::vector<std::string> oldTitles;
		oldTitles.reserve(m_RemoteHits.size());
		for (const auto& h : m_RemoteHits) oldTitles.push_back(h.Title);

		m_Extractor->GroundAsync(m_RemoteHits,
			[this, thenSave, oldTitles](std::vector<SearchHit> hits)
			{
				m_GroundBusy = false;

				// Remap pinned hits + the current selection onto the new titles.
				for (size_t i = 0; i < hits.size() && i < oldTitles.size(); ++i)
				{
					const std::string& oldT = oldTitles[i];
					const std::string& newT = hits[i].Title;
					for (auto& p : m_PinnedHits)
						if (p.Title == oldT) p = hits[i];
					for (auto& b : m_Basket)
						if (b.Kind == BasketKind::Web && b.Name == oldT) b.Name = newT;
					if (m_SelectedHitName == oldT) m_SelectedHitName = newT;
				}

				m_RemoteHits = std::move(hits);

				int grounded = 0, placeable = 0, dropped = 0;
				for (const auto& h : m_RemoteHits)
				{
					if (h.Grounded)     ++grounded;
					if (h.Persistable()) ++placeable;
					// An AI row that lost its coordinates told us something useful:
					// the model named a place that isn't in Wikidata.
					if (h.FromAi() && !h.HasCoords) ++dropped;
				}

				char msg[224];
				std::snprintf(msg, sizeof(msg),
					T("grounded %d/%zu, %d placeable"),
					grounded, m_RemoteHits.size(), placeable);
				m_SearchStatus = msg;
				if (dropped > 0)
				{
					m_SearchStatus += "  |  " + std::to_string(dropped) +
					                  T(" AI row(s) had no real coordinates - discarded");
				}

				// (pinned hits + basket + selection were remapped above, by index)
				// M105: also honour a Save-to-disk tick that happened while this
				// grounding pass was already in flight.
				if (thenSave || m_SearchAutoSave) SaveRemoteHits();
			});
	}

	void HistoricalMapLayer::PinHit(const SearchHit& h)
	{
		for (auto& p : m_PinnedHits)
			if (p.Title == h.Title) { p = h; return; }   // refresh in place
		m_PinnedHits.push_back(h);
	}

	void HistoricalMapLayer::NavigateToHit(const SearchHit& h)
	{
		// Point every info window at this hit. A remote hit that names a real
		// local entity hands off to the curated record — the on-disk data is
		// richer and hand-checked, so it always wins. Otherwise the hit itself
		// becomes the subject of the Information window.
		PushNav();   // M117: one history entry for the whole hop, wherever it lands
		m_Selected.reset();
		m_SelectedPersonName.clear();
		m_SelectedCityName.clear();
		m_SelectedCountryName.clear();
		m_SelectedHitName.clear();
		m_SelectedEventIndex = -1;
		m_AnalysisSelected   = false;   // M108: clicking a node shows the node

		bool resolvedLocally = false;

		if (h.Kind == HitKind::City && m_Cities.Find(h.Title))
		{
			m_SelectedCityName = h.Title;
			resolvedLocally = true;
		}
		else if (h.Kind == HitKind::Country && m_Countries.Find(h.Title))
		{
			m_SelectedCountryName = h.Title;
			resolvedLocally = true;
		}
		else if (h.Kind == HitKind::Person)
		{
			for (const auto& p : m_People.All())
				if (p.Name == h.Title) { m_SelectedPersonName = p.Name; resolvedLocally = true; break; }
		}
		else if (h.Kind == HitKind::Event || h.Kind == HitKind::Policy)
		{
			const int idx = FindEventIndex(h.Title, h.Year == INT_MIN ? 0 : h.Year);
			if (idx >= 0) { SelectEvent(idx, /*pushHistory=*/false); resolvedLocally = true; }
		}
		else if (h.Kind == HitKind::Region)
		{
			for (const auto& c : m_Regions.All())
				if (c.Name == h.Title) { NavigateTo(c, m_Year, /*pushHistory=*/false); resolvedLocally = true; break; }
		}

		if (!resolvedLocally)
		{
			// Keep a copy: the next query wipes m_RemoteHits out from under us.
			PinHit(h);
			m_SelectedHitName = h.Title;
		}

		if (h.Year != INT_MIN)
			m_Year = glm::clamp(h.Year, m_YearMin, m_YearMax);

		if (h.HasCoords)
		{
			m_LastClickLatLon = LatLon{ h.Lat, h.Lon };
			m_HasLastClick    = true;
			m_PlaceAtClick    = false;
			m_OrbitCamera.SetTargetYaw(h.Lon);
			m_OrbitCamera.SetTargetPitch(glm::clamp(h.Lat, -75.0f, 75.0f));
			m_OrbitCamera.SetTargetDistance(150.0f);
		}
	}

	// ============ M102: provenance badge + per-record edit permission ========
	//
	// Curated records draw nothing here and expose no controls: the app has no
	// code path that can modify assets/data/*.geojson. Ingested records get a
	// coloured stamp and two actions — bless it, or drop it. Both rewrite only
	// the ingest file the record came from.
	// Rebuild the LLM-backed clients after the key changes. All three hold a copy
	// of AiConfig taken at construction, so a new key means new objects. Stop()
	// the old ones first — they may have a request in flight.
	void HistoricalMapLayer::ReloadAiClients()
	{
		if (m_LlmAsk)    m_LlmAsk->Stop();
		if (m_SearchHub) m_SearchHub->Stop();
		if (m_Extractor) m_Extractor->Stop();
		if (m_Analysis)  m_Analysis->Stop();

		AiConfig cfg = LoadAiConfig();
		m_LlmAsk    = Hazel::CreateScope<LlmAskClient>(cfg);
		m_SearchHub = Hazel::CreateScope<SearchHub>(cfg);
		m_Extractor = Hazel::CreateScope<EntityExtractor>(cfg);
		m_Analysis  = Hazel::CreateScope<EventAnalysis>(cfg);
		HZ_INFO("AI clients reloaded (configured: {}).", cfg.Ok());
	}

	// M103: hand the article now open in the Reader to the extractor. Results
	// join the normal remote-hit list, so they inherit Read / Compare / Save and
	// land in the ingest layer as unverified — exactly like a search result.
	void HistoricalMapLayer::ExtractFromReader()
	{
		if (!m_Extractor || m_ReaderState != FetchState::Loaded || m_ReaderResult.Text.empty())
			return;
		if (!m_Extractor->Available())
		{
			m_AiKeyModalBuf[0] = '\0';
			m_ShowAiKeyModal   = true;   // same prompt as the AI search channel
			return;
		}

		m_ExtractBusy = true;
		m_ExtractStatus.clear();
		const bool autoSave = m_SearchAutoSave;

		m_Extractor->ExtractAsync(m_ReaderResult.Title, m_ReaderResult.Text,
			[this, autoSave](ExtractResult r)
			{
				m_ExtractBusy = false;
				if (!r.Ok)
				{
					m_ExtractStatus = r.Error;
					return;
				}

				// Show them where the user already looks for remote results.
				m_RemoteHits = std::move(r.Hits);
				m_SearchLastQuery = r.Article;

				int placeable = 0;
				for (const auto& h : m_RemoteHits) if (h.Persistable()) ++placeable;

				char msg[192];
				std::snprintf(msg, sizeof(msg),
					T("%zu entities from '%s' (%d placeable)"),
					m_RemoteHits.size(), r.Article.c_str(), placeable);
				m_ExtractStatus = msg;

				if (autoSave && placeable > 0)
				{
					const SaveOutcome o = SaveHitsChecked(m_RemoteHits);   // M108
					if (o.Any())
						m_ExtractStatus += "  |  " + SaveOutcomeText(o);
				}
			});
	}

	void HistoricalMapLayer::RunAnalysis(const std::string& topic)
	{
		if (!m_Analysis || topic.empty() || m_AnalysisBusy) return;
		if (!m_Analysis->Available())
		{
			m_AiKeyModalBuf[0] = '\0';
			m_ShowAiKeyModal   = true;   // same prompt as the AI search channel
			return;
		}

		// Snapshot the country locations on the MAIN thread — the worker never
		// touches the live databases.
		std::vector<std::pair<std::string, LatLon>> hints;
		hints.reserve(m_Countries.All().size());
		for (const auto& c : m_Countries.All())
			hints.emplace_back(c.Name, c.Location);

		const uint64_t gen = ++m_AnalysisGen;   // stale callbacks no-op
		m_AnalysisBusy     = true;
		m_AnalysisStatus   = T("fetching the article, then judging involvement...");
		m_ChainQueue.clear();
		m_ChainCountryIdx  = -1;
		m_AnalysisChainSel = -1;

		m_Analysis->AnalyzeAsync(topic, std::move(hints),
			[this, gen](AnalysisResult r)
			{
				if (gen != m_AnalysisGen) return;   // a newer analysis superseded us
				m_AnalysisBusy = false;
				if (!r.Ok)
				{
					m_AnalysisStatus = r.Error;
					return;
				}
				m_AnalysisResult = std::move(r);

				char msg[192];
				std::snprintf(msg, sizeof(msg), T("%zu countries, %zu people, %zu related"),
					m_AnalysisResult.Countries.size(),
					m_AnalysisResult.People.size(),
					m_AnalysisResult.Related.size());
				m_AnalysisStatus = msg;
				// M139: don't force the result window open — the result lands
				// in its bracket entry; the user clicks the message to view it
				// (if the window was already open, it updates in place).

				// Fly to the affair; pull back far enough to see the arcs.
				if (m_AnalysisResult.HasEpicenter)
				{
					m_OrbitCamera.SetTargetYaw(m_AnalysisResult.Epicenter.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(m_AnalysisResult.Epicenter.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(260.0f);
				}
				if (m_AnalysisResult.Year != INT_MIN)
					m_Year = glm::clamp(m_AnalysisResult.Year, m_YearMin, m_YearMax);

				// The loop, first turn: persist the horizontal pass immediately
				// when Save to disk is on.
				if (m_SearchAutoSave || m_DeepDiveFile)
				{
					SaveOutcome o = SaveHitsChecked(m_AnalysisResult.People);   // M108
					const SaveOutcome o2 = SaveHitsChecked(m_AnalysisResult.Related);
					o.Written += o2.Written; o.Existed += o2.Existed; o.Conflicts += o2.Conflicts;
					if (o.Any())
						m_AnalysisStatus += "  |  " + SaveOutcomeText(o);
				}
				SaveAnalyzeBracket();   // M138: remember across restarts
			});
	}

	void HistoricalMapLayer::RunChainFor(int countryIdx)
	{
		if (!m_Analysis || m_AnalysisBusy || !m_AnalysisResult.Ok) return;
		if (countryIdx < 0 || countryIdx >= (int)m_AnalysisResult.Countries.size()) return;
		// Per-country chains are a judgement call — the knowledge graph has no
		// "country X's path into affair Y" edge — so they need the LLM even
		// when the analysis itself came from the data pipeline (M107).
		if (!m_Analysis->Available())
		{
			m_AiKeyModalBuf[0] = '\0';
			m_ShowAiKeyModal   = true;
			m_ChainQueue.clear();
			return;
		}

		const uint64_t gen = m_AnalysisGen;   // chains belong to THIS analysis
		m_AnalysisBusy     = true;
		m_ChainCountryIdx  = countryIdx;
		m_AnalysisStatus   = std::string(T("tracing history: ")) +
		                     m_AnalysisResult.Countries[countryIdx].Name;

		m_Analysis->ChainAsync(m_AnalysisResult.Topic,
			m_AnalysisResult.Countries[countryIdx].Name,
			m_AnalysisResult.Summary,
			[this, gen](ChainResult r)
			{
				if (gen != m_AnalysisGen) return;   // analysis changed under us
				m_AnalysisBusy = false;
				const int idx  = m_ChainCountryIdx;
				m_ChainCountryIdx = -1;
				if (idx < 0 || idx >= (int)m_AnalysisResult.Countries.size()) return;

				AnalysisCountry& c = m_AnalysisResult.Countries[idx];
				c.ChainDone  = true;
				c.ChainError = r.Ok ? std::string() : r.Error;
				if (r.Ok)
				{
					c.Chain = std::move(r.Nodes);
					m_AnalysisChainSel = idx;   // show the fresh chain on the globe

					char msg[160];
					std::snprintf(msg, sizeof(msg), T("%s: %zu chain node(s)"),
						c.Name.c_str(), c.Chain.size());
					m_AnalysisStatus = msg;

					// The loop, second turn: chain nodes are grounded hits too.
					if (m_SearchAutoSave || m_DeepDiveFile)
					{
						std::vector<SearchHit> hits;
						hits.reserve(c.Chain.size());
						for (const auto& n : c.Chain) hits.push_back(n.Hit);
						const SaveOutcome o = SaveHitsChecked(hits);   // M108
						for (size_t i = 0; i < hits.size() && i < c.Chain.size(); ++i)
							c.Chain[i].Hit.Saved = hits[i].Saved;
						if (o.Any())
							m_AnalysisStatus += "  |  " + SaveOutcomeText(o);
					}
				}
				else
				{
					m_AnalysisStatus = r.Error;
				}

				// M139: with "Trace all" queued, save once at the END of the
				// batch instead of after every chain — repeated writes were
				// a per-chain hitch.
				if (m_ChainQueue.empty())
					SaveAnalyzeBracket();   // M138: chains persist too
				PumpChainQueue();   // "Trace all" continues with the next country
			});
	}

	void HistoricalMapLayer::PumpChainQueue()
	{
		while (!m_ChainQueue.empty())
		{
			const int next = m_ChainQueue.front();
			m_ChainQueue.erase(m_ChainQueue.begin());
			if (next < 0 || next >= (int)m_AnalysisResult.Countries.size()) continue;
			if (m_AnalysisResult.Countries[next].ChainDone) continue;
			RunChainFor(next);
			return;   // one at a time; the callback pumps again
		}
	}

	std::string HistoricalMapLayer::SaveOutcomeText(const SaveOutcome& o) const
	{
		std::string s;
		if (o.Written > 0)
			s += std::to_string(o.Written) + T(" saved (unverified)");
		if (o.Existed > 0)
		{
			if (!s.empty()) s += ", ";
			s += std::to_string(o.Existed) + T(" already known");
		}
		if (o.Conflicts > 0)
		{
			if (!s.empty()) s += ", ";
			s += std::to_string(o.Conflicts) + T(" conflict(s) - existing data kept");
		}
		if (o.Pending > 0)
		{
			if (!s.empty()) s += ", ";
			s += std::to_string(o.Pending) + T(" filed for tidy-up");
		}
		return s;
	}

	void HistoricalMapLayer::RunTidyUp()
	{
		if (m_TidyState == FetchState::Loading) return;

		std::vector<SearchHit> pending;
		SearchIngest::LoadPending(pending);
		m_PendingCount = (int)pending.size();
		if (pending.empty())
		{
			m_TidyMsg = T("Nothing pending.");
			return;
		}

		StopTidyUp();
		m_TidyCancel.store(false);
		m_TidyState = FetchState::Loading;
		m_TidyMsg   = T("tidying...");

		m_TidyThread = std::thread([this, pending]() mutable
		{
			// 1. The funnel first — Wikidata supplies type / coords / year.
			GroundHits(pending, &m_TidyHttp);
			if (m_TidyCancel.load()) return;

			// 2. AI classification fallback for what the ontology couldn't
			//    type. A fresh client from the on-disk config — isolated
			//    from Settings-page reloads on the main thread.
			const AiConfig cfg = LoadAiConfig();
			if (cfg.Ok())
			{
				LlmAskClient llm(cfg);
				for (auto& h : pending)
				{
					if (m_TidyCancel.load()) return;
					if (CategoryOfHit(h) != ElementCategory::Unclassified)
						continue;
					const std::string sys =
						"Classify a historical entity into exactly one "
						"category. Answer with ONE word only: civilization, "
						"city, person, organization, event, or other.";
					std::string user = "Entity: " + h.Title;
					if (!h.Snippet.empty())
						user += "\nContext: " + h.Snippet.substr(0, 300);
					const LlmResult r = llm.Complete(sys, user, &m_TidyHttp);
					if (!r.Ok) continue;
					std::string a;
					for (char c : r.Text) a += (char)std::tolower((unsigned char)c);
					// Test "organization" first so it isn't swallowed as a
					// substring by the shorter labels.
					if      (a.find("organi") != std::string::npos) h.Kind = HitKind::Organization;
					else if (a.find("city")   != std::string::npos) h.Kind = HitKind::City;
					else if (a.find("person") != std::string::npos) h.Kind = HitKind::Person;
					else if (a.find("event")  != std::string::npos) h.Kind = HitKind::Event;
					else if (a.find("civil")  != std::string::npos) h.Kind = HitKind::Region;
				}
			}
			if (m_TidyCancel.load()) return;

			// 3. Apply on the MAIN thread: promote what became persistable,
			//    keep the rest pending (with whatever they gained — a better
			//    kind, a coordinate — so the next pass starts further along).
			Hazel::Application::Get().SubmitToMainThread(
				[this, pending = std::move(pending)]() mutable
			{
				std::vector<SearchHit> promote, keep;
				for (auto& h : pending)
					(h.Persistable() ? promote : keep).push_back(h);

				SaveOutcome o;
				if (!promote.empty())
					o = SaveHitsChecked(promote);
				// Whatever got marked Saved (written now, or already known)
				// leaves the queue; refused conflicts stay pending.
				for (const auto& h : promote)
					if (!h.Saved) keep.push_back(h);

				SearchIngest::WritePending(keep);
				m_PendingCount = (int)keep.size();

				char msg[192];
				std::snprintf(msg, sizeof(msg),
					T("tidy: %d promoted, %d already known, %d still pending"),
					o.Written, o.Existed, (int)keep.size());
				m_TidyMsg   = msg;
				m_TidyState = FetchState::Loaded;
			});
		});
	}

	void HistoricalMapLayer::StopTidyUp()
	{
		m_TidyCancel.store(true);
		HttpAbort(&m_TidyHttp);
		if (m_TidyThread.joinable()) m_TidyThread.join();
	}

	void HistoricalMapLayer::RunAnalysisDispatch(const std::string& topic, bool autoFile)
	{
		if (topic.empty()) return;
		// M142: a deep dive auto-saves its finds and surfaces the answer window.
		m_DeepDiveFile = autoFile;
		if (autoFile) m_ShowAnalysisWin = true;
		// M109: remember the topic — the tab displays it even after the
		// search box moves on to another query.
		std::snprintf(m_AnalysisTopicBuf, sizeof(m_AnalysisTopicBuf), "%s", topic.c_str());
		// M139: the DEFAULT surface is the BRACKET — the click files the
		// topic there as a "message"; the result window opens when the user
		// clicks that message (or was already open — then it updates live).
		m_ShowAnalyzeBracket = true;

		// M136: like "+ Simiducer", but the Analyze click IS the add — file
		// the topic in the bracket (deduped) and make it the selected entry.
		// The previous entry keeps its finished result first.
		StashCurrentAnalysis();
		int idx = -1;
		for (int i = 0; i < (int)m_AnalyzeBracket.size(); ++i)
			if (m_AnalyzeBracket[i].Topic == topic) { idx = i; break; }
		if (idx < 0)
		{
			m_AnalyzeBracket.push_back({ topic, {} });
			idx = (int)m_AnalyzeBracket.size() - 1;
		}
		m_AnalyzeSel = idx;

		// The rich narrative only exists on the AI path; a deep dive forces it
		// when a key is configured, otherwise the data pipeline is the fallback.
		const bool preferAi = autoFile && m_Analysis && m_Analysis->Available();
		if (m_AnalysisSource == 1 || preferAi) RunAnalysis(topic);
		else                                   RunWebAnalysis(topic);
	}

	// M136: keep the current result before the surface moves to another
	// bracket entry (a new Analyze click, or a click in the bracket list).
	void HistoricalMapLayer::StashCurrentAnalysis()
	{
		if (m_AnalyzeSel >= 0 && m_AnalyzeSel < (int)m_AnalyzeBracket.size() &&
		    m_AnalysisResult.Ok)
			m_AnalyzeBracket[m_AnalyzeSel].Result = m_AnalysisResult;
	}

	// M138: the bracket's memory — everything collected (topics AND finished
	// results) round-trips through assets/data/analysis_history.yaml, so a
	// restart brings the whole history back, instantly viewable, offline.
	void HistoricalMapLayer::SaveAnalyzeBracket()
	{
		StashCurrentAnalysis();   // the on-screen result belongs to its entry

		// Snapshot on the UI thread (a plain copy)…
		std::vector<AnalysisHistoryEntry> entries;
		entries.reserve(m_AnalyzeBracket.size());
		for (const auto& it : m_AnalyzeBracket)
			entries.push_back({ it.Topic, it.Result });

		// …then serialize + write on a worker (M139): the YAML emit and the
		// disk IO were hitching the frame when the history grew. One writer
		// at a time; the previous write is small and joins near-instantly.
		if (m_HistThread.joinable()) m_HistThread.join();
		m_HistThread = std::thread([entries = std::move(entries)]()
		{
			SaveAnalysisHistory(kAnalysisHistoryPath, entries);
		});
	}

	void HistoricalMapLayer::LoadAnalyzeBracket()
	{
		std::vector<AnalysisHistoryEntry> entries;
		if (!LoadAnalysisHistory(kAnalysisHistoryPath, entries))
			return;
		m_AnalyzeBracket.clear();
		m_AnalyzeBracket.reserve(entries.size());
		for (auto& en : entries)
			m_AnalyzeBracket.push_back({ std::move(en.Topic), std::move(en.Result) });
		m_AnalyzeSel = -1;   // nothing on screen yet — click to restore
		HZ_INFO("Analyze bracket restored: {} entries", m_AnalyzeBracket.size());
	}

	// M127: the "left vs right" pass. The AI splits the affair into two
	// opposing sides along the USER'S INTENT (typed in the Perspectives
	// window: who benefits? who supports? who caused it?), cites one
	// Wikipedia-grounded entity per piece of evidence, and the globe draws
	// each piece in its side's colour.
	void HistoricalMapLayer::RunPerspectives(const std::string& topic)
	{
		if (!m_Analysis || topic.empty() || m_PerspBusy) return;
		if (!m_Analysis->Available())
		{
			m_AiKeyModalBuf[0] = '\0';
			m_ShowAiKeyModal   = true;   // needs an LLM (cloud key or local model)
			return;
		}
		m_PerspBusy   = true;
		m_ShowPersp   = true;
		m_PerspTopic  = topic;
		m_PerspStatus = std::string(T("Judging both sides of: ")) + topic;

		m_Analysis->PerspectivesAsync(topic, m_PerspIntentBuf,
			[this](PerspectivesResult r)
			{
				m_PerspBusy = false;
				if (!r.Ok)
				{
					m_PerspStatus = r.Error;
					return;
				}
				m_PerspStatus.clear();
				m_Persp = std::move(r);

				// M105 contract: with auto-save on, every grounded evidence
				// node lands in the ingest layer like any search result.
				if (m_SearchAutoSave || m_DeepDiveFile)
				{
					std::vector<SearchHit> hs;
					hs.reserve(m_Persp.Evidence.size());
					for (const auto& e : m_Persp.Evidence) hs.push_back(e.Hit);
					SaveHitsChecked(hs);
					for (size_t i = 0; i < hs.size() && i < m_Persp.Evidence.size(); ++i)
						m_Persp.Evidence[i].Hit.Saved = hs[i].Saved;
				}
			});
	}

	void HistoricalMapLayer::RunWebAnalysis(const std::string& topic)
	{
		if (!m_WebGraph || topic.empty() || m_AnalysisBusy) return;
		// m_WebGraph is ONE worker. Starting an analysis would silently cancel
		// a Reader annotation in flight and strand its busy flag — clear that
		// state explicitly instead.
		if (m_AnnotateBusy)
		{
			m_AnnotateBusy = false;
			m_AnnotateStatus.clear();
		}

		// Main-thread snapshot of country locations (same rule as RunAnalysis).
		std::vector<std::pair<std::string, LatLon>> hints;
		hints.reserve(m_Countries.All().size());
		for (const auto& c : m_Countries.All())
			hints.emplace_back(c.Name, c.Location);

		const uint64_t gen = ++m_AnalysisGen;
		m_AnalysisBusy     = true;
		m_AnalysisStatus   = T("reading the article's links + Wikidata claims...");
		m_ChainQueue.clear();
		m_ChainCountryIdx  = -1;
		m_AnalysisChainSel = -1;

		m_WebGraph->AnalyzeAsync(topic, std::move(hints),
			[this, gen](AnalysisResult r)
			{
				if (gen != m_AnalysisGen) return;
				m_AnalysisBusy = false;
				if (!r.Ok)
				{
					m_AnalysisStatus = r.Error;
					return;
				}
				m_AnalysisResult = std::move(r);

				char msg[224];
				std::snprintf(msg, sizeof(msg),
					T("%zu countries, %zu people, %zu related (data only, no AI)"),
					m_AnalysisResult.Countries.size(),
					m_AnalysisResult.People.size(),
					m_AnalysisResult.Related.size());
				m_AnalysisStatus = msg;
				// M139: don't force the result window open — the result lands
				// in its bracket entry; the user clicks the message to view it
				// (if the window was already open, it updates in place).

				if (m_AnalysisResult.HasEpicenter)
				{
					m_OrbitCamera.SetTargetYaw(m_AnalysisResult.Epicenter.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(m_AnalysisResult.Epicenter.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(260.0f);
				}
				if (m_AnalysisResult.Year != INT_MIN)
					m_Year = glm::clamp(m_AnalysisResult.Year, m_YearMin, m_YearMax);

				// The knowledge graph gave us a causal chain? Show it at once —
				// it is the headline feature of the data pipeline.
				if (!m_AnalysisResult.TopicChain.empty() ||
				    !m_AnalysisResult.TopicEffects.empty())
					m_AnalysisChainSel = -2;

				// Everything is already grounded, so the loop closes here too.
				if (m_SearchAutoSave || m_DeepDiveFile)
				{
					SaveOutcome o = SaveHitsChecked(m_AnalysisResult.People);   // M108
					const SaveOutcome o2 = SaveHitsChecked(m_AnalysisResult.Related);
					o.Written += o2.Written; o.Existed += o2.Existed; o.Conflicts += o2.Conflicts;
					std::vector<SearchHit> chainHits;
					for (const auto& c : m_AnalysisResult.TopicChain)   chainHits.push_back(c.Hit);
					for (const auto& c : m_AnalysisResult.TopicEffects) chainHits.push_back(c.Hit);
					if (!chainHits.empty())
					{
						const SaveOutcome o3 = SaveHitsChecked(chainHits);
						o.Written += o3.Written; o.Existed += o3.Existed; o.Conflicts += o3.Conflicts;
						size_t k = 0;
						for (auto& c : m_AnalysisResult.TopicChain)   c.Hit.Saved = chainHits[k++].Saved;
						for (auto& c : m_AnalysisResult.TopicEffects) c.Hit.Saved = chainHits[k++].Saved;
					}
					if (o.Any())
						m_AnalysisStatus += "  |  " + SaveOutcomeText(o);
				}
				SaveAnalyzeBracket();   // M138: remember across restarts
			});
	}

	// M108: make the analysis the ACTIVE SELECTION — the Information window
	// shows it, exactly like a clicked civilization or web hit.
	void HistoricalMapLayer::SelectAnalysis(bool pushHistory)
	{
		if (!m_AnalysisResult.Ok) return;
		// M134: the analysis lives in its own window now — it no longer
		// clears peers or claims the Information surface. (m_AnalysisSelected
		// stays as a dormant member; every historical clear site is a no-op.)
		(void)pushHistory;
		m_ShowAnalysisWin = true;
	}

	void HistoricalMapLayer::ClearReaderEntities()
	{
		m_ReaderEntities.clear();
		m_ReaderEntityIndex.clear();
		m_AnnotatedTitle.clear();
		m_AnnotateStatus.clear();
	}

	void HistoricalMapLayer::BuildReaderEntityIndex(const AnalysisResult& r)
	{
		m_ReaderEntities.clear();
		m_ReaderEntityIndex.clear();

		auto tokenize = [](const std::string& s)
		{
			std::vector<std::string> out;
			std::string cur;
			for (unsigned char c : s)
			{
				if (std::isalnum(c)) cur += (char)std::tolower(c);
				else if ((c & 0x80) != 0) cur += (char)c;   // keep CJK bytes
				else if (!cur.empty()) { out.push_back(cur); cur.clear(); }
			}
			if (!cur.empty()) out.push_back(cur);
			return out;
		};
		auto add = [&](const SearchHit& h)
		{
			if (h.Title.empty()) return;
			ReaderEntity e;
			e.Hit    = h;
			e.Tokens = tokenize(h.Title);
			if (e.Tokens.empty()) return;
			m_ReaderEntities.push_back(std::move(e));
		};

		for (const auto& h : r.People)  add(h);
		for (const auto& h : r.Related) add(h);
		for (const auto& n : r.TopicChain)   add(n.Hit);
		for (const auto& n : r.TopicEffects) add(n.Hit);
		for (const auto& c : r.Countries)
		{
			SearchHit h;
			h.Channel  = Channel_Web;
			h.Provider = "wikipedia+wikidata";
			h.Grounded = true;
			h.Kind     = HitKind::Country;
			h.Title    = c.Name;
			h.Snippet  = c.Role;
			if (c.HasLocation) { h.Lat = c.Location.Latitude; h.Lon = c.Location.Longitude; h.HasCoords = true; }
			add(h);
		}

		// Index by first token; longer phrases first so the greedy match in
		// DrawLinkedText prefers "United States trade war" over "United States".
		for (int i = 0; i < (int)m_ReaderEntities.size(); ++i)
			m_ReaderEntityIndex[m_ReaderEntities[i].Tokens.front()].push_back(i);
		for (auto& [tok, v] : m_ReaderEntityIndex)
			std::sort(v.begin(), v.end(), [&](int a, int b)
				{ return m_ReaderEntities[a].Tokens.size() > m_ReaderEntities[b].Tokens.size(); });

		m_AnnotatedTitle = r.Topic;
	}

	void HistoricalMapLayer::AnnotateReader()
	{
		if (!m_WebGraph || m_AnnotateBusy || m_AnalysisBusy) return;
		if (m_ReaderState != FetchState::Loaded || m_ReaderResult.Title.empty()) return;

		std::vector<std::pair<std::string, LatLon>> hints;
		hints.reserve(m_Countries.All().size());
		for (const auto& c : m_Countries.All())
			hints.emplace_back(c.Name, c.Location);

		m_AnnotateBusy   = true;
		m_AnnotateStatus = T("annotating from Wikipedia links + Wikidata...");
		const std::string wanted = m_ReaderResult.Title;

		m_WebGraph->AnalyzeAsync(wanted, std::move(hints),
			[this, wanted](AnalysisResult r)
			{
				m_AnnotateBusy = false;
				if (!r.Ok)
				{
					m_AnnotateStatus = r.Error;
					return;
				}
				// The user may have navigated on; annotating the wrong body
				// would colour phrases that don't exist in the visible text.
				if (m_ReaderResult.Title != wanted &&
				    m_ReaderResult.Title != r.Topic)
				{
					m_AnnotateStatus.clear();
					return;
				}
				BuildReaderEntityIndex(r);
				// Key the "already annotated" check on the title the READER
				// shows — r.Topic may be the canonical/redirected title.
				m_AnnotatedTitle = m_ReaderResult.Title;
				char msg[128];
				std::snprintf(msg, sizeof(msg), T("%zu entities recognized - click any coloured phrase"),
					m_ReaderEntities.size());
				m_AnnotateStatus = msg;
			});
	}

	void HistoricalMapLayer::ApplyPendingRemove()
	{
		if (!m_PendingRemove.Active) return;
		const IngestFile  file = m_PendingRemove.File;
		const std::string name = m_PendingRemove.Name;
		m_PendingRemove = {};

		if (!SearchIngest::Remove(file, name)) return;
		switch (file)
		{
			case IngestFile::Cities:  m_Cities.RemoveByName(name); m_SelectedCityName.clear();   break;
			case IngestFile::Events:  m_Events.RemoveByName(name); m_SelectedEventIndex = -1;    break;
			case IngestFile::Persons: m_People.RemoveByName(name); m_SelectedPersonName.clear(); break;
		}
		m_IngestCount = SearchIngest::Count();
	}

	void HistoricalMapLayer::GeneratePersonsFor(const Civilization& civ)
	{
		if (!m_LlmAsk || !m_LlmAsk->Configured()) return;

		m_GenPState = FetchState::Loading;
		m_GenPMsg.clear();
		m_GenPCiv = civ.Name;
		const uint64_t myToken = m_GenPToken.fetch_add(1, std::memory_order_relaxed) + 1;

		const int first = civ.FirstYear();
		const int last  = civ.LastYear();
		const int mid   = (first + last) / 2;
		const RegionSnapshot* snap = civ.SnapshotAt(mid);
		if (!snap && !civ.Snapshots.empty()) snap = &civ.Snapshots.front();
		const bool hasBBox = (snap != nullptr);
		BoundingBox bbox = hasBBox ? snap->BBox : BoundingBox{};
		const float clat = hasBBox ? (bbox.MinLat + bbox.MaxLat) * 0.5f : 0.0f;
		const float clon = hasBBox ? (bbox.MinLon + bbox.MaxLon) * 0.5f : 0.0f;

		std::vector<std::string> existing;
		for (const auto& p : m_People.All())
			if (p.CivName == civ.Name) existing.push_back(p.Name);

		const bool zh = (GetLanguage() == Language::Chinese);
		const std::string sys  = PersonGenSystemPrompt(zh);
		const std::string user = PersonGenUserPrompt(civ.Name, first, last, clat, clon, 8, existing);
		const std::string civName = civ.Name;

		m_LlmAsk->AskAsync(sys, user,
			[this, myToken, civName, first, last, bbox, hasBBox, clat, clon](LlmResult r)
			{
				if (myToken != m_GenPToken.load(std::memory_order_relaxed)) return;
				if (!r.Ok) { m_GenPState = FetchState::Failed; m_GenPMsg = r.Error; return; }

				std::vector<HistoricalPerson> valid;
				const int margin = 80;
				for (const GenPerson& g : ParseGenPersons(r.Text))
				{
					if (g.Name.empty()) continue;
					if (g.BirthYear < first - margin || g.BirthYear > last + margin) continue;

					float lat = g.Lat, lon = g.Lon;
					const bool coordsOk = g.HasCoords &&
						lat >= -90.0f && lat <= 90.0f && lon >= -180.0f && lon <= 180.0f;
					if (hasBBox)
					{
						const float exp = 20.0f;
						const bool inBox = lat >= bbox.MinLat - exp && lat <= bbox.MaxLat + exp &&
						                   lon >= bbox.MinLon - exp && lon <= bbox.MaxLon + exp;
						if (!coordsOk || !inBox) { lat = clat; lon = clon; }
					}
					else if (!coordsOk) { lat = clat; lon = clon; }

					HistoricalPerson p;
					p.Name = g.Name; p.AlternateName = g.AltName; p.CivName = civName;
					p.BirthYear = g.BirthYear; p.DeathYear = g.DeathYear;
					p.BirthPlace.Latitude = lat; p.BirthPlace.Longitude = lon;
					p.DeathPlace = p.BirthPlace;
					p.Description = g.Role.empty() ? g.Summary : (g.Role + ". " + g.Summary);
					p.FromAi = true;
					valid.push_back(std::move(p));
				}

				const int added = m_People.Append(valid);
				WriteAiPersonsFile();
				m_GenPState = FetchState::Loaded;
				char buf[48];
				std::snprintf(buf, sizeof(buf), "+%d", added);
				m_GenPMsg = buf;
			});
	}

	void HistoricalMapLayer::WriteAiPersonsFile() const
	{
		auto esc = [](const std::string& s)
		{
			std::string o;
			for (unsigned char c : s)
			{
				if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
				else if (c == '\n') o += "\\n";
				else if (c == '\r') o += "\\r";
				else if (c == '\t') o += "\\t";
				else if (c >= 0x20) o += (char)c;
			}
			return o;
		};

		std::string json = "{\"type\":\"FeatureCollection\",\"features\":[";
		bool first = true;
		for (const auto& p : m_People.All())
		{
			if (!p.FromAi) continue;
			if (!first) json += ",";
			first = false;
			char bc[64], dc[64];
			std::snprintf(bc, sizeof(bc), "%.4f,%.4f", p.BirthPlace.Longitude, p.BirthPlace.Latitude);
			std::snprintf(dc, sizeof(dc), "%.4f,%.4f", p.DeathPlace.Longitude, p.DeathPlace.Latitude);
			char by[24], dy[24];
			std::snprintf(by, sizeof(by), "%d", p.BirthYear);
			std::snprintf(dy, sizeof(dy), "%d", p.DeathYear);
			json += "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[";
			json += bc;
			json += "]},\"properties\":{\"name\":\"" + esc(p.Name) + "\",";
			json += "\"altName\":\"" + esc(p.AlternateName) + "\",";
			json += "\"birthYear\":" + std::string(by) + ",";
			json += "\"deathYear\":" + std::string(dy) + ",";
			json += "\"civ\":\"" + esc(p.CivName) + "\",";
			json += "\"description\":\"" + esc(p.Description) + "\",";
			json += "\"deathPlace\":[" + std::string(dc) + "],\"ai\":true}}";
		}
		json += "]}";

		const char* path = "assets/data/persons_ai.geojson";
		const std::string tmp = std::string(path) + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("Could not write {}", tmp); return; }
			out << json;
		}
		std::error_code ec;
		std::filesystem::rename(tmp, path, ec);
		if (ec) { std::filesystem::remove(path, ec); std::filesystem::rename(tmp, path, ec); }
	}

	void HistoricalMapLayer::FetchCurrentEvents()
	{
		if (!m_LlmAsk || !m_LlmAsk->Configured()) return;
		StopCurrentEvents();               // reap any previous run
		m_CurEvCancel.store(false);
		m_CurEvState = FetchState::Loading;
		m_CurEvMsg.clear();
		const uint64_t myToken = m_CurEvToken.fetch_add(1, std::memory_order_relaxed) + 1;
		const bool zh = (GetLanguage() == Language::Chinese);
		LlmAskClient* llm = m_LlmAsk.get();   // stable: StopCurrentEvents joins before recreate

		m_CurEvThread = std::thread([this, myToken, zh, llm]()
		{
			// 1. Fetch the last few days of the Wikipedia Current Events portal.
			const std::string path = BuildCurrentEventsPath(7);
			HttpResponse resp;
			HttpsGet(L"en.wikipedia.org",
				std::wstring(path.begin(), path.end()), resp, &m_CurEvHttp);
			if (m_CurEvCancel.load()) return;

			std::string err;
			std::vector<GenEvent> gens;
			const int year = CurrentUtcYear();

			if (resp.Status != 200 || resp.Body.empty())
				err = "Could not reach Wikipedia.";
			else
			{
				std::string text = ConcatExtracts(resp.Body);
				if (text.size() > 12000) text.resize(12000);   // keep the prompt bounded
				if (text.empty()) err = "No current-events text found.";
				else
				{
					// 2. Structure via the LLM, grounded ONLY on the fetched text.
					LlmResult r = llm->Complete(CurrentEventsSystemPrompt(zh),
						CurrentEventsUserPrompt(text, year), &m_CurEvHttp);
					if (m_CurEvCancel.load()) return;
					if (r.Ok) gens = ParseGenEvents(r.Text);
					else      err = r.Error;
				}
			}

			// 3. Apply on the main thread.
			Hazel::Application::Get().SubmitToMainThread(
				[this, myToken, gens = std::move(gens), err, year]() mutable
				{
					if (myToken != m_CurEvToken.load(std::memory_order_relaxed)) return;
					if (gens.empty())
					{
						m_CurEvState = FetchState::Failed;
						m_CurEvMsg = err.empty() ? "No events." : err;
						return;
					}
					m_Events.RemoveCurrent();   // replace the live set, don't accumulate
					std::vector<HistoricalEvent> ev;
					for (const GenEvent& g : gens)
					{
						if (g.Name.empty()) continue;
						const bool coordsOk = g.HasCoords &&
							g.Lat >= -90.0f && g.Lat <= 90.0f &&
							g.Lon >= -180.0f && g.Lon <= 180.0f;
						if (!coordsOk) continue;   // current events need a real location
						HistoricalEvent e;
						e.Name = g.Name; e.Description = g.Summary;
						e.Year = g.Year ? g.Year : year;
						e.Location.Latitude = g.Lat; e.Location.Longitude = g.Lon;
						e.FromAi = true; e.Current = true; e.Kind = g.Kind;
						ev.push_back(std::move(e));
					}
					const int n = m_Events.Append(ev);
					if (year > m_YearMax) m_YearMax = year;   // extend the timeline
					m_Year = year;                            // jump to now so they show
					m_Similarity.Build(m_Events.All());
					WriteCurrentEventsFile();
					m_CurEvState = FetchState::Loaded;
					char buf[48]; std::snprintf(buf, sizeof(buf), "+%d", n);
					m_CurEvMsg = buf;
				});
		});
	}

	void HistoricalMapLayer::StopCurrentEvents()
	{
		m_CurEvCancel.store(true);
		HttpAbort(&m_CurEvHttp);
		if (m_CurEvThread.joinable())
			m_CurEvThread.join();
	}

	void HistoricalMapLayer::WriteCurrentEventsFile() const
	{
		auto esc = [](const std::string& s)
		{
			std::string o;
			for (unsigned char c : s)
			{
				if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
				else if (c == '\n') o += "\\n";
				else if (c == '\r') o += "\\r";
				else if (c == '\t') o += "\\t";
				else if (c >= 0x20) o += (char)c;
			}
			return o;
		};

		std::string json = "{\"type\":\"FeatureCollection\",\"features\":[";
		bool first = true;
		for (const auto& e : m_Events.All())
		{
			if (!e.Current) continue;
			if (!first) json += ",";
			first = false;
			char coords[64]; std::snprintf(coords, sizeof(coords), "%.4f,%.4f",
				e.Location.Longitude, e.Location.Latitude);
			char yr[24]; std::snprintf(yr, sizeof(yr), "%d", e.Year);
			json += "{\"type\":\"Feature\",\"geometry\":{\"type\":\"Point\",\"coordinates\":[";
			json += coords;
			json += "]},\"properties\":{\"name\":\"" + esc(e.Name) + "\",";
			json += "\"description\":\"" + esc(e.Description) + "\",";
			json += "\"kind\":\"" + esc(e.Kind) + "\",";
			json += "\"year\":" + std::string(yr) + ",\"ai\":true,\"current\":true}}";
		}
		json += "]}";

		const char* path = "assets/data/events_current.geojson";
		const std::string tmp = std::string(path) + ".tmp";
		{
			std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("Could not write {}", tmp); return; }
			out << json;
		}
		std::error_code ec;
		std::filesystem::rename(tmp, path, ec);
		if (ec) { std::filesystem::remove(path, ec); std::filesystem::rename(tmp, path, ec); }
	}

	void HistoricalMapLayer::GenerateCountryFacts(const Country& c)
	{
		if (!m_LlmAsk || !m_LlmAsk->Configured()) return;

		m_FactsState   = FetchState::Loading;
		m_FactsCountry = c.Name;
		const uint64_t myToken = m_FactsToken.fetch_add(1, std::memory_order_relaxed) + 1;

		// Ground the request on the static baseline so the model complements
		// rather than repeats it.
		std::string known;
		known += "Capital: " + c.Capital + "\n";
		known += "Region: " + c.Region + "\n";
		known += "Population: " + std::to_string(c.Population) + "\n";
		known += "Area km2: " + std::to_string(c.AreaKm2) + "\n";
		known += "Government: " + c.Government + "\n";
		known += "Currency: " + c.Currency + "\n";
		if (!c.Languages.empty())
		{
			known += "Languages: ";
			for (size_t i = 0; i < c.Languages.size(); ++i)
			{ if (i) known += ", "; known += c.Languages[i]; }
			known += "\n";
		}

		const bool zh = (GetLanguage() == Language::Chinese);
		const std::string sys  = CountryFactsSystemPrompt(zh);
		const std::string user = CountryFactsUserPrompt(c.Name, known);
		const std::string name = c.Name;

		m_LlmAsk->AskAsync(sys, user,
			[this, myToken, name](LlmResult r)
			{
				if (myToken != m_FactsToken.load(std::memory_order_relaxed))
					return;   // superseded by a newer request
				if (r.Ok)
				{
					auto facts = ParseCountryFacts(r.Text);
					if (!facts.empty())
						m_CountryFactsCache[name] = std::move(facts);
					m_FactsState = FetchState::Loaded;
				}
				else
				{
					m_FactsState = FetchState::Failed;
				}
			});
	}

	void HistoricalMapLayer::StartEnrichment(bool force)
	{
		// Apply anything already on disk first (idempotent: only fills empty
		// fields, never overwrites a curated entry or a duplicate translation).
		WorldEnrichment::ApplyCacheFile(m_Regions);

		// Respect the user's auto-update choice: when off, we still show cached
		// data but don't touch the network (avoids HTTP 429). The "Update now"
		// button passes force=true to override.
		if (!force && !m_AutoEnrich) return;

		if (m_Enrichment.IsRunning()) return;

		std::vector<std::string> needing = m_Regions.NamesNeedingEnrichment();
		if (needing.empty()) return;                 // nothing to do (offline/curated-only)
		std::vector<std::string> known = m_Regions.AllNames();

		HZ_INFO("Enrichment: {} polity/ies need descriptions - starting worker.",
			needing.size());

		m_Enrichment.Start(std::move(needing), std::move(known),
			[this](const EnrichmentEntry& e)
			{
				// Main thread: populate the database + register 中文 strings so
				// the existing LD() lookups serve them with no display changes.
				m_Regions.ApplyEnrichment(e.Name, e.Summary, e.Wikipedia, e.Mentions);
				DataLocalization::AddRuntime(e.Name, e.NameZh);
				DataLocalization::AddRuntime(e.Summary, e.SummaryZh);

				// m_Selected holds a COPY of the civ; if it's the one on screen
				// and still blank, refresh it so the Information window fills in
				// live (and cancel any redundant on-click fetch in flight).
				if (m_Selected.has_value() && m_Selected->Civ.Name == e.Name &&
				    m_Selected->Civ.Summary.empty())
				{
					m_Selected->Civ.Summary      = e.Summary;
					m_Selected->Civ.WikipediaUrl = e.Wikipedia;
					m_Selected->Civ.Mentions     = e.Mentions;
					CancelFetch();
				}
			});
	}

	void HistoricalMapLayer::NavigateTo(const Civilization& civ, int year, bool pushHistory)
	{
		// M117: push the *current* selection - whatever kind it is - onto the
		// back stack before changing it.
		if (pushHistory)
			PushNav();

		// M117: a civilization selection refreshes every peer window, exactly
		// like SelectEvent does (M116) - no stale person/hit/analysis lingers.
		// (The event index survives on purpose: the Event window may stay open
		// next to the civilization that owns it.)
		m_SelectedPersonName.clear();
		m_SelectedHitName.clear();
		m_AnalysisSelected = false;

		m_Year = year;
		if (const auto* s = civ.SnapshotAt(year))
		{
			m_Selected = LookupResult{ civ, *s };
		}
		else
		{
			// Snapshot doesn't cover this year — fall back to the civ's earliest snapshot.
			if (!civ.Snapshots.empty())
			{
				m_Year = civ.Snapshots.front().StartYear;
				m_Selected = LookupResult{ civ, civ.Snapshots.front() };
			}
			else
			{
				m_Selected.reset();
			}
		}
		m_HasLastClick = false;
		CancelFetch();
		CancelAIBriefing();

		// Smooth fly-to + zoom-in: set the orbit camera to look at the
		// snapshot's centroid, and pull the distance in close.
		if (m_GlobeMode && m_Selected.has_value())
		{
			const auto& bb = m_Selected->Snapshot.BBox;
			const float cLat = (bb.MinLat + bb.MaxLat) * 0.5f;
			const float cLon = (bb.MinLon + bb.MaxLon) * 0.5f;
			// To put a (lat, lon) point at the camera's reticle, the camera's
			// yaw must point toward that longitude, and its pitch must equal
			// the negative of the latitude (so positive lat = camera looks
			// down at that point from above).
			m_OrbitCamera.SetTargetYaw(cLon);
			m_OrbitCamera.SetTargetPitch(glm::clamp(cLat, -75.0f, 75.0f));
			m_OrbitCamera.SetTargetDistance(130.0f);  // close-up
			m_IdleSeconds = 0.0f;
		}
	}

	void HistoricalMapLayer::ReaderBack()
	{
		if (m_ReaderHistory.empty()) return;
		const std::string q = m_ReaderHistory.back();
		m_ReaderHistory.pop_back();
		OpenReader(q, /*pushHistory=*/false);
	}

	void HistoricalMapLayer::AddNoteFromSelection(const std::string& phrase)
	{
		if (phrase.empty()) return;
		std::string title = phrase.size() > 60 ? phrase.substr(0, 60) + "..." : phrase;
		m_NoteSel = m_NotesStore.Add(title, m_Year, phrase);
		m_NotesStore.All()[m_NoteSel].Text = phrase;
		m_NoteLoadedSel = -1;   // reload edit buffers
		m_ShowNotes = true;
		m_NotesStore.Save(kNotesPath);
	}

	void HistoricalMapLayer::OpenReader(const std::string& query, bool pushHistory)
	{
		// Reading something new while the Reader is open? Remember where we
		// were, so ESC / Back can retrace the trail (M58).
		if (pushHistory && m_ShowReader && !m_ReaderQuery.empty() &&
		    m_ReaderQuery != query)
		{
			m_ReaderHistory.push_back(m_ReaderQuery);
			if (m_ReaderHistory.size() > 32)
				m_ReaderHistory.erase(m_ReaderHistory.begin());
		}

		const uint64_t myToken = m_ReaderToken.fetch_add(1, std::memory_order_relaxed) + 1;
		m_ShowReader   = true;
		m_ReaderQuery  = query;
		m_ReaderResult = {};
		m_ReaderState  = FetchState::Loading;
		ClearReaderEntities();   // M107: annotation belongs to the OLD article

		m_Wiki->FetchArticleAsync(query,
			[this, myToken](WikipediaArticle a)
			{
				if (myToken != m_ReaderToken.load(std::memory_order_relaxed)) return;
				m_ReaderResult = std::move(a);
				m_ReaderState  = m_ReaderResult.Ok ? FetchState::Loaded : FetchState::Failed;
			});
	}

	std::vector<const HistoricalPerson*> HistoricalMapLayer::PersonsMentionedIn(const std::string& text) const
	{
		std::vector<const HistoricalPerson*> out;
		if (text.empty()) return out;

		for (const auto& pr : m_People.All())
		{
			bool hit = false;

			// 1. Full display name ("Qin Shi Huang").
			if (!pr.Name.empty() && text.find(pr.Name) != std::string::npos)
				hit = true;

			// 2. Native-script name — the part of AlternateName before " ("
			//    (e.g. "秦始皇" out of "秦始皇 (Ying Zheng)"). Byte-substring
			//    search is safe on UTF-8.
			if (!hit && !pr.AlternateName.empty())
			{
				std::string native = pr.AlternateName;
				const size_t paren = native.find(" (");
				if (paren != std::string::npos) native.resize(paren);
				if (!native.empty() && text.find(native) != std::string::npos)
					hit = true;
			}

			// 3. Distinctive single tokens of the Latin name, length >= 5
			//    ("Caesar", "Alexander", "Ashoka"). Short/common words skipped.
			if (!hit)
			{
				std::string token;
				auto check = [&]()
				{
					if (!hit && token.size() >= 5 && text.find(token) != std::string::npos)
						hit = true;
					token.clear();
				};
				for (char c : pr.Name)
				{
					if (std::isalpha((unsigned char)c)) token += c;
					else check();
				}
				check();
			}

			if (hit) out.push_back(&pr);
		}
		return out;
	}

	void HistoricalMapLayer::DrawEntityTimeline(const char* id, int y0, int y1,
		const std::vector<std::pair<int, std::string>>& ticks)
	{
		if (y1 <= y0) return;
		const float width = ImGui::GetContentRegionAvail().x;
		if (width < 80.0f) return;
		const float height = 26.0f;

		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const ImVec2 p1 = ImVec2(p0.x + width, p0.y + height);

		ImGui::InvisibleButton(id, ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		const bool active  = ImGui::IsItemActive();

		const float span = (float)(y1 - y0);
		auto yearToX = [&](float y) { return p0.x + (y - (float)y0) / span * width; };
		auto xToYear = [&](float x)
		{
			const float t = glm::clamp((x - p0.x) / width, 0.0f, 1.0f);
			return y0 + (int)(t * span + 0.5f);
		};

		// Track + progress fill up to the current year.
		dl->AddRectFilled(p0, p1, IM_COL32(20, 26, 38, 255), 4.0f);
		const int clamped = glm::clamp(m_Year, y0, y1);
		dl->AddRectFilled(p0, ImVec2(yearToX((float)clamped), p1.y),
			IM_COL32(28, 96, 138, 200), 4.0f);
		dl->AddRect(p0, p1, IM_COL32(70, 110, 150, 255), 4.0f);

		// Ticks.
		for (const auto& [year, label] : ticks)
		{
			if (year < y0 || year > y1) continue;
			const float x = yearToX((float)year);
			dl->AddLine(ImVec2(x, p0.y + 4.0f), ImVec2(x, p1.y - 4.0f),
				IM_COL32(255, 214, 120, 220), 1.5f);
		}

		// Current-year marker (only when inside the range).
		if (m_Year >= y0 && m_Year <= y1)
		{
			const float cx = yearToX((float)m_Year);
			dl->AddLine(ImVec2(cx, p0.y), ImVec2(cx, p1.y),
				IM_COL32(255, 255, 255, 235), 2.0f);
		}

		// Range labels.
		dl->AddText(ImVec2(p0.x + 4.0f, p0.y + 5.0f),
			IM_COL32(170, 190, 210, 170), FormatYear(y0).c_str());
		{
			const std::string endLbl = FormatYear(y1);
			const float w = ImGui::CalcTextSize(endLbl.c_str()).x;
			dl->AddText(ImVec2(p1.x - w - 4.0f, p0.y + 5.0f),
				IM_COL32(170, 190, 210, 170), endLbl.c_str());
		}

		// Scrub inside the entity's lifetime.
		if (active)
		{
			m_Year = xToYear(ImGui::GetIO().MousePos.x);
			m_FractionalYear = 0.0f;
		}

		// Hover: name the nearest tick.
		if (hovered && !active && !ticks.empty())
		{
			const int hy = xToYear(ImGui::GetIO().MousePos.x);
			const std::pair<int, std::string>* best = nullptr;
			int bestD = (int)(span * 0.04f) + 2;
			for (const auto& t : ticks)
			{
				const int d = std::abs(t.first - hy);
				if (d < bestD) { bestD = d; best = &t; }
			}
			if (best)
				ImGui::SetTooltip("%s  %s", FormatYear(best->first).c_str(), best->second.c_str());
			else
				ImGui::SetTooltip("%s", FormatYear(hy).c_str());
		}
	}

	void HistoricalMapLayer::DrawRelationNetwork()
	{
		ImGui::BeginChild("##relnet", ImVec2(0.0f, 0.0f), false,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 p0    = ImGui::GetCursorScreenPos();
		const ImVec2 avail = ImGui::GetContentRegionAvail();
		if (avail.x < 140.0f || avail.y < 140.0f) { ImGui::EndChild(); return; }
		const ImVec2 center(p0.x + avail.x * 0.5f, p0.y + avail.y * 0.5f);
		const float  R = std::min(avail.x, avail.y) * 0.5f - 26.0f;

		const bool wantCivs   = true;                                  // anchors in every focus
		const bool wantPeople = (m_RelFocus == 1 || m_RelFocus == 3);
		const bool wantEvents = (m_RelFocus == 2 || m_RelFocus == 3);

		// ---- Collect nodes for the current timeline scope ----
		struct RNode { int Type; int Ref; std::string Label; glm::vec3 Col; ImVec2 Pos; };
		std::vector<RNode> nodes;

		std::vector<const Civilization*> civs;
		for (const auto& a : m_Regions.ActiveAt(m_Year)) civs.push_back(a.Civ);

		std::vector<const HistoricalPerson*> ppl;
		if (wantPeople)
			for (const auto& pr : m_People.All())
			{
				if (!pr.AliveAt(m_Year)) continue;
				ppl.push_back(&pr);
				if (ppl.size() >= 18) break;
			}

		std::vector<int> evs;
		const auto& all = m_Events.All();
		if (wantEvents)
			for (int i = 0; i < (int)all.size(); ++i)
			{
				if (std::abs(all[i].Year - m_Year) > m_ChronicleTol) continue;
				evs.push_back(i);
				if (evs.size() >= 24) break;
			}

		auto ringPos = [&](float radius, int i, int count, float phase)
		{
			const float ang = phase + 6.2832f * (float)i / (float)std::max(count, 1);
			return ImVec2(center.x + radius * std::cos(ang),
			              center.y + radius * std::sin(ang) * 0.85f);
		};

		// Ring radii adapt to which types are present.
		const float rCiv = (wantPeople || wantEvents) ? R * 0.45f : R * 0.85f;
		const float rPpl = wantEvents ? R * 0.72f : R * 0.9f;
		const float rEvt = R * 0.95f;

		std::vector<int> civNode(civs.size(), -1), pplNode(ppl.size(), -1);
		std::vector<std::pair<int,int>> evtNode;   // (event index, node index)
		if (wantCivs)
			for (size_t i = 0; i < civs.size(); ++i)
			{
				civNode[i] = (int)nodes.size();
				nodes.push_back({ 0, (int)i, LD(civs[i]->Name),
					ColorForCiv(civs[i]->Name),
					ringPos(rCiv, (int)i, (int)civs.size(), -1.57f) });
			}
		for (size_t i = 0; i < ppl.size(); ++i)
		{
			pplNode[i] = (int)nodes.size();
			nodes.push_back({ 1, (int)i, ppl[i]->Name,
				glm::vec3(0.72f, 0.5f, 0.95f),
				ringPos(rPpl, (int)i, (int)ppl.size(), -1.2f) });
		}
		for (size_t i = 0; i < evs.size(); ++i)
		{
			evtNode.push_back({ evs[i], (int)nodes.size() });
			nodes.push_back({ 2, evs[i], LD(all[evs[i]].Name),
				glm::vec3(1.0f, 0.8f, 0.4f),
				ringPos(rEvt, (int)i, (int)evs.size(), -0.9f) });
		}

		auto findCivNode = [&](const std::string& name) -> int
		{
			for (size_t i = 0; i < civs.size(); ++i)
				if (civs[i]->Name == name) return civNode[i];
			return -1;
		};
		auto findEvtNode = [&](int eventIndex) -> int
		{
			for (const auto& [ei, ni] : evtNode)
				if (ei == eventIndex) return ni;
			return -1;
		};

		// ---- Edges: how the scope connects ----
		struct REdge { int A, B; ImU32 Col; };
		std::vector<REdge> edges;
		for (size_t i = 0; i < civs.size(); ++i)                    // civ mentions civ
			for (const auto& m : civs[i]->Mentions)
			{
				const int other = findCivNode(m);
				if (other >= 0 && other != civNode[i])
					edges.push_back({ civNode[i], other, IM_COL32(80, 200, 255, 255) });
			}
		for (size_t i = 0; i < ppl.size(); ++i)                     // person -> civ
		{
			const int cn = findCivNode(ppl[i]->CivName);
			if (cn >= 0) edges.push_back({ pplNode[i], cn, IM_COL32(190, 130, 255, 255) });
		}
		for (const auto& [ei, ni] : evtNode)                        // event -> civ
		{
			const int cn = findCivNode(all[ei].CivName);
			if (cn >= 0) edges.push_back({ ni, cn, IM_COL32(255, 200, 90, 255) });
		}
		for (const auto& [ei, ni] : evtNode)                        // event ~ event
			for (const auto& s : m_Similarity.TopSimilar(ei, 2))
			{
				const int on = findEvtNode(s.EventIndex);
				if (on >= 0 && on > ni)
					edges.push_back({ ni, on, IM_COL32(120, 230, 150, 255) });
			}
		if (wantPeople && wantEvents)                               // person @ event
			for (const auto& [ei, ni] : evtNode)
				for (const HistoricalPerson* pr :
				     PersonsMentionedIn(all[ei].Name + " " + all[ei].Description))
					for (size_t i = 0; i < ppl.size(); ++i)
						if (ppl[i] == pr)
							edges.push_back({ ni, pplNode[i], IM_COL32(255, 140, 200, 255) });

		// ---- Hover ----
		int hover = -1;
		const ImVec2 mp = ImGui::GetIO().MousePos;
		for (size_t i = 0; i < nodes.size(); ++i)
		{
			const float dx = mp.x - nodes[i].Pos.x, dy = mp.y - nodes[i].Pos.y;
			if (dx * dx + dy * dy < 100.0f) { hover = (int)i; break; }
		}

		// ---- Draw: edges below, nodes above ----
		for (const auto& e : edges)
		{
			const bool hot = (hover == e.A || hover == e.B);
			const ImU32 col = (e.Col & 0x00FFFFFF) | ((hot ? 235u : 60u) << 24);
			dl->AddLine(nodes[e.A].Pos, nodes[e.B].Pos, col, hot ? 2.2f : 1.0f);
		}
		for (size_t i = 0; i < nodes.size(); ++i)
		{
			const RNode& nd = nodes[i];
			const bool hot = ((int)i == hover);
			const float rad = hot ? 8.0f : (nd.Type == 0 ? 7.0f : 5.0f);
			dl->AddCircleFilled(nd.Pos, rad,
				IM_COL32((int)(nd.Col.r * 255), (int)(nd.Col.g * 255),
				         (int)(nd.Col.b * 255), hot ? 255 : 215));
			if (nd.Type == 0)
				dl->AddCircle(nd.Pos, rad + 2.5f, IM_COL32(255, 255, 255, hot ? 200 : 90));
			// Labels: civs always; others when hovered or the graph is small.
			if (nd.Type == 0 || hot || nodes.size() <= 16)
				dl->AddText(ImVec2(nd.Pos.x + rad + 3.0f, nd.Pos.y - 7.0f),
					IM_COL32(220, 232, 245, hot ? 255 : 165), nd.Label.c_str());
		}

		// Tooltip + click-through navigation.
		if (hover >= 0)
		{
			const RNode& nd = nodes[hover];
			if (nd.Type == 0)
				ImGui::SetTooltip("%s\n%s", nd.Label.c_str(),
					FormatYearRange(civs[nd.Ref]->FirstYear(), civs[nd.Ref]->LastYear()).c_str());
			else if (nd.Type == 1)
				ImGui::SetTooltip("%s\n%s - %s", nd.Label.c_str(),
					FormatYear(ppl[nd.Ref]->BirthYear).c_str(),
					FormatYear(ppl[nd.Ref]->DeathYear).c_str());
			else
				ImGui::SetTooltip("%s\n%s", nd.Label.c_str(),
					FormatYear(all[nd.Ref].Year).c_str());

			if (ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered())
			{
				if      (nd.Type == 0) NavigateTo(*civs[nd.Ref], m_Year);
				else if (nd.Type == 1) { PushNav(); m_SelectedPersonName = ppl[nd.Ref]->Name; }   // M117
				else                   SelectEvent(nd.Ref);
			}
		}

		// Legend.
		dl->AddText(ImVec2(p0.x + 4.0f, p0.y + avail.y - 18.0f),
			IM_COL32(150, 170, 195, 170), T("Lines: mentions / person / event / similar"));

		ImGui::EndChild();
	}

	int HistoricalMapLayer::FindEventIndex(const std::string& name, int year) const
	{
		const auto& all = m_Events.All();
		for (int i = 0; i < (int)all.size(); ++i)
			if (all[i].Year == year && all[i].Name == name)
				return i;
		return -1;
	}

	void HistoricalMapLayer::SelectEvent(int eventIndex, bool pushHistory)
	{
		const auto& all = m_Events.All();
		if (eventIndex < 0 || eventIndex >= (int)all.size()) return;
		const HistoricalEvent& e = all[eventIndex];

		if (pushHistory)
			PushNav();   // M117: <- Back returns to what was selected before

		// M116: selecting an event refreshes EVERY window. Stale peers — the
		// previous person, city, country, web hit, or civilization — must all
		// yield, or the Information window keeps describing the last thing.
		// The owning civ (if any) is re-selected below, from THIS event.
		m_Selected.reset();
		m_SelectedPersonName.clear();
		m_SelectedCityName.clear();
		m_SelectedCountryName.clear();
		m_SelectedHitName.clear();
		CancelFetch();
		CancelAIBriefing();

		m_SelectedEventIndex = eventIndex;
		m_AnalysisSelected   = false;   // M108: the event takes the window
		m_Year = glm::clamp(e.Year, m_YearMin, m_YearMax);
		m_LastClickLatLon = e.Location;
		m_HasLastClick = true;

		// Fly the globe camera to the event.
		m_OrbitCamera.SetTargetYaw(e.Location.Longitude);
		m_OrbitCamera.SetTargetPitch(glm::clamp(e.Location.Latitude, -75.0f, 75.0f));
		m_OrbitCamera.SetTargetDistance(140.0f);
		m_IdleSeconds = 0.0f;

		// Also select the owning civ when it's active at the event's year.
		if (!e.CivName.empty())
			for (const auto& c : m_Regions.All())
				if (c.Name == e.CivName)
				{
					if (const auto* s = c.SnapshotAt(m_Year))
						m_Selected = LookupResult{ c, *s };
					break;
				}
	}

	void HistoricalMapLayer::RefreshElementRelations()
	{
		const NavEntry cur = CaptureNav();
		std::string key;
		if (cur.Kind == NavEntry::Target::Event ||
		    cur.Kind == NavEntry::Target::Person ||
		    cur.Kind == NavEntry::Target::City ||
		    cur.Kind == NavEntry::Target::Civ)
			key = std::to_string((int)cur.Kind) + "\x1f" + cur.Name;
		if (key == m_RelKey) return;
		m_RelKey = key;
		m_RelHorizontal.clear();
		m_RelBefore.clear();
		m_RelAfter.clear();
		m_RelFocusHasLoc = false;
		if (key.empty()) return;

		// --- Resolve the focus element: category, life window, location. ---
		int    y0 = m_Year, y1 = m_Year;
		LatLon loc{ 0.0f, 0.0f };
		bool   hasLoc = false;
		std::string focusName = cur.Name;
		std::string civName;      // the civilization the focus belongs to
		int    focusEvent = -1;

		if (cur.Kind == NavEntry::Target::Event)
		{
			int idx = cur.EventIndex;
			if (idx < 0 || idx >= (int)m_Events.All().size())
				idx = FindEventIndex(cur.Name, m_Year);
			if (idx < 0) { m_RelKey.clear(); return; }
			const auto& e = m_Events.All()[idx];
			y0 = y1 = e.Year;
			loc = e.Location; hasLoc = true;
			civName    = e.CivName;
			focusEvent = idx;
		}
		else if (cur.Kind == NavEntry::Target::Person)
		{
			const HistoricalPerson* pp = nullptr;
			for (const auto& q : m_People.All())
				if (q.Name == cur.Name) { pp = &q; break; }
			if (!pp) { m_RelKey.clear(); return; }
			y0 = pp->BirthYear;
			y1 = pp->DeathYear != 0 ? pp->DeathYear : pp->BirthYear + 70;
			if (pp->BirthPlace.Latitude != 0.0f || pp->BirthPlace.Longitude != 0.0f)
			{
				loc = pp->BirthPlace; hasLoc = true;
			}
			civName = pp->CivName;
		}
		else if (cur.Kind == NavEntry::Target::City)
		{
			const City* cc = nullptr;
			for (const auto& q : m_Cities.All())
				if (q.Name == cur.Name) { cc = &q; break; }
			if (!cc) { m_RelKey.clear(); return; }
			y0 = cc->FoundedYear != 0 ? cc->FoundedYear : m_Year;
			y1 = m_YearMax;
			loc = cc->Location; hasLoc = true;
		}
		else   // Civ
		{
			const Civilization* cv = nullptr;
			for (const auto& q : m_Regions.All())
				if (q.Name == cur.Name) { cv = &q; break; }
			if (!cv) { m_RelKey.clear(); return; }
			y0 = cv->FirstYear(); y1 = cv->LastYear();
			if (!cv->Snapshots.empty())
			{
				const auto& bb = cv->Snapshots.front().BBox;
				loc = { (bb.MinLat + bb.MaxLat) * 0.5f,
				        (bb.MinLon + bb.MaxLon) * 0.5f };
				hasLoc = true;
			}
			civName = cv->Name;
		}

		m_RelFocusLoc    = loc;
		m_RelFocusHasLoc = hasLoc;
		const int T2 = std::max(60, m_ChronicleTol);   // the era half-width

		// --- Horizontal: same-era neighbours, per category, weighted. ---
		std::vector<ElemRef> civs, cities, people, events;

		for (const auto& c : m_Regions.All())
		{
			if (c.Name == focusName) continue;
			if (c.FirstYear() > y1 + T2 || c.LastYear() < y0 - T2) continue;
			ElemRef r;
			r.Cat  = ElementCategory::Civilization;
			r.Name = c.Name;
			r.Year = c.FirstYear();
			if (!c.Snapshots.empty())
			{
				const auto& bb = c.Snapshots.front().BBox;
				r.Loc = { (bb.MinLat + bb.MaxLat) * 0.5f,
				          (bb.MinLon + bb.MaxLon) * 0.5f };
				r.HasLoc = true;
			}
			r.Weight = 0.4f;
			if (!civName.empty() && c.Name == civName) r.Weight += 0.4f;
			if (hasLoc && r.HasLoc)
				r.Weight += 0.3f * std::max(0.0f, 1.0f - ElemDistKm(loc, r.Loc) / 3000.0f);
			civs.push_back(std::move(r));
		}
		if (hasLoc)
			for (const auto& c : m_Cities.All())
			{
				if (c.Name == focusName) continue;
				if (c.FoundedYear != 0 && c.FoundedYear > y1 + T2) continue;
				const float d = ElemDistKm(loc, c.Location);
				if (d > 1500.0f) continue;
				ElemRef r;
				r.Cat = ElementCategory::City;
				r.Name = c.Name; r.Year = c.FoundedYear != 0 ? c.FoundedYear : INT_MIN;
				r.Loc = c.Location; r.HasLoc = true;
				r.Weight = 1.0f - d / 1500.0f;
				cities.push_back(std::move(r));
			}
		for (const auto& q : m_People.All())
		{
			if (q.Name == focusName) continue;
			if (q.BirthYear == 0 && q.DeathYear == 0) continue;
			const int pb = q.BirthYear;
			const int pd = q.DeathYear != 0 ? q.DeathYear : q.BirthYear + 70;
			if (pb > y1 + T2 || pd < y0 - T2) continue;
			ElemRef r;
			r.Cat = ElementCategory::Person;
			r.Name = q.Name; r.Year = q.BirthYear;
			if (q.BirthPlace.Latitude != 0.0f || q.BirthPlace.Longitude != 0.0f)
			{
				r.Loc = q.BirthPlace; r.HasLoc = true;
			}
			r.Weight = 0.3f;
			if (!civName.empty() && q.CivName == civName) r.Weight += 0.4f;
			if (hasLoc && r.HasLoc)
				r.Weight += 0.3f * std::max(0.0f, 1.0f - ElemDistKm(loc, r.Loc) / 3000.0f);
			people.push_back(std::move(r));
		}
		{
			const auto& all = m_Events.All();
			for (int i = 0; i < (int)all.size(); ++i)
			{
				if (i == focusEvent) continue;
				const auto& e = all[i];
				const int dy = e.Year < y0 ? y0 - e.Year
				             : e.Year > y1 ? e.Year - y1 : 0;
				if (dy > T2) continue;
				ElemRef r;
				r.Cat = ElementCategory::Event;
				r.Name = e.Name; r.Year = e.Year;
				r.Loc = e.Location; r.HasLoc = true;
				r.EventIndex = i;
				r.Weight = 0.5f * (1.0f - (float)dy / (float)T2);
				if (!civName.empty() && e.CivName == civName) r.Weight += 0.2f;
				if (hasLoc)
					r.Weight += 0.3f * std::max(0.0f, 1.0f - ElemDistKm(loc, e.Location) / 2500.0f);
				events.push_back(std::move(r));
			}
			// The similarity engine boosts kindred events (focus = an event).
			if (focusEvent >= 0 && !m_Similarity.Empty())
				for (const auto& mt : m_Similarity.TopSimilar(focusEvent, 5))
				{
					bool found = false;
					for (auto& r : events)
						if (r.EventIndex == mt.EventIndex)
						{ r.Weight += 0.6f * mt.Score; found = true; break; }
					if (!found && mt.EventIndex >= 0 &&
					    mt.EventIndex < (int)all.size())
					{
						const auto& e = all[mt.EventIndex];
						ElemRef r;
						r.Cat = ElementCategory::Event;
						r.Name = e.Name; r.Year = e.Year;
						r.Loc = e.Location; r.HasLoc = true;
						r.EventIndex = mt.EventIndex;
						r.Weight = 0.6f * mt.Score;
						events.push_back(std::move(r));
					}
				}
		}

		auto take = [&](std::vector<ElemRef>& v, size_t cap)
		{
			std::sort(v.begin(), v.end(),
				[](const ElemRef& a, const ElemRef& b) { return a.Weight > b.Weight; });
			if (v.size() > cap) v.resize(cap);
			for (auto& r : v) m_RelHorizontal.push_back(std::move(r));
		};
		take(civs, 3); take(cities, 4); take(people, 4); take(events, 5);

		// --- Vertical: the element's own timeline, before / after. ---
		std::vector<int> chain;
		{
			const auto& all = m_Events.All();
			for (int i = 0; i < (int)all.size(); ++i)
			{
				if (i == focusEvent) continue;
				const auto& e = all[i];
				const bool sameCiv = !civName.empty() && e.CivName == civName;
				const bool nearBy  = hasLoc && ElemDistKm(loc, e.Location) < 800.0f;
				if (sameCiv || nearBy) chain.push_back(i);
			}
			std::sort(chain.begin(), chain.end(),
				[&](int a, int b) { return all[a].Year < all[b].Year; });
			auto mk = [&](int i)
			{
				ElemRef r;
				r.Cat = ElementCategory::Event;
				r.Name = all[i].Name; r.Year = all[i].Year;
				r.Loc = all[i].Location; r.HasLoc = true;
				r.EventIndex = i;
				return r;
			};
			std::vector<int> before, after;
			for (int i : chain)
			{
				if (all[i].Year < y0)      before.push_back(i);
				else if (all[i].Year > y1) after.push_back(i);
			}
			const size_t nb = std::min<size_t>(before.size(), 4);
			for (size_t k = before.size() - nb; k < before.size(); ++k)
				m_RelBefore.push_back(mk(before[k]));
			for (size_t k = 0; k < after.size() && k < 4; ++k)
				m_RelAfter.push_back(mk(after[k]));
		}
	}

	void HistoricalMapLayer::NavigateToElem(const ElemRef& e)
	{
		switch (e.Cat)
		{
			case ElementCategory::Event:
			{
				int idx = e.EventIndex;
				if (idx < 0 || idx >= (int)m_Events.All().size())
					idx = FindEventIndex(e.Name, e.Year == INT_MIN ? 0 : e.Year);
				if (idx >= 0) SelectEvent(idx);
				break;
			}
			case ElementCategory::Person:
				PushNav();
				m_SelectedPersonName = e.Name;
				break;
			case ElementCategory::City:
				PushNav();
				m_SelectedCityName = e.Name;
				if (e.HasLoc)
				{
					m_OrbitCamera.SetTargetYaw(e.Loc.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(e.Loc.Latitude, -75.0f, 75.0f));
				}
				break;
			case ElementCategory::Civilization:
				for (const auto& c : m_Regions.All())
					if (c.Name == e.Name) { NavigateTo(c, m_Year); return; }
				break;
			default: break;
		}
	}

	void HistoricalMapLayer::DrawElementRelations()
	{
		RefreshElementRelations();
		if (m_RelKey.empty()) return;
		if (m_RelHorizontal.empty() && m_RelBefore.empty() && m_RelAfter.empty())
			return;

		ImGui::Separator();
		ImGui::Text("%s", T("Relations"));
		ImGui::SameLine();
		ImGui::Checkbox(T("Show on globe##rel"), &m_ShowRelViz);

		static const ImVec4 kCatCol[5] = {
			{ 0.95f, 0.78f, 0.30f, 1.0f },   // civilization — gold
			{ 0.35f, 0.90f, 0.80f, 1.0f },   // city — teal
			{ 0.35f, 0.60f, 0.95f, 1.0f },   // person — blue
			{ 0.95f, 0.55f, 0.25f, 1.0f },   // event — amber
			{ 0.70f, 0.70f, 0.70f, 1.0f },   // unclassified — grey
		};
		auto row = [&](const ElemRef& e, const char* idPrefix, int i, const char* glyph)
		{
			ImGui::PushID(idPrefix);
			ImGui::PushID(i);
			ImGui::ColorButton("##c", kCatCol[(int)e.Cat % 5],
				ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
				ImVec2(8, 8));
			ImGui::SameLine();
			std::string lbl;
			if (glyph) { lbl += glyph; lbl += " "; }
			if (e.Year != INT_MIN) lbl += FormatYear(e.Year) + "  ";
			lbl += LD(e.Name);
			lbl += "##r";
			if (ImGui::Selectable(lbl.c_str()))
				NavigateToElem(e);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", ElementCategoryName(e.Cat));
			ImGui::PopID();
			ImGui::PopID();
		};

		if (!m_RelHorizontal.empty())
		{
			ImGui::TextDisabled("%s", T("Same era (horizontal):"));
			for (int i = 0; i < (int)m_RelHorizontal.size(); ++i)
				row(m_RelHorizontal[i], "relh", i, nullptr);
		}
		if (!m_RelBefore.empty() || !m_RelAfter.empty())
		{
			ImGui::TextDisabled("%s", T("Timeline (vertical):"));
			for (int i = 0; i < (int)m_RelBefore.size(); ++i)
				row(m_RelBefore[i], "relb", i, "^");
			ImGui::TextDisabled("%s", T("- (this) -"));
			for (int i = 0; i < (int)m_RelAfter.size(); ++i)
				row(m_RelAfter[i], "rela", i, "v");
		}
	}

	void HistoricalMapLayer::PushNav()
	{
		const NavEntry e = CaptureNav();
		if (e.Kind == NavEntry::Target::None) return;
		if (!m_NavHistory.empty())
		{
			const NavEntry& b = m_NavHistory.back();
			if (b.Kind == e.Kind && b.Name == e.Name && b.EventIndex == e.EventIndex)
				return;   // double-clicks etc. must not stack duplicates
		}
		m_NavHistory.push_back(e);
		if (m_NavHistory.size() > 64)
			m_NavHistory.erase(m_NavHistory.begin());   // keep the stack bounded
	}

	void HistoricalMapLayer::NavigateBack()
	{
		if (m_NavHistory.empty()) return;
		const NavEntry e = m_NavHistory.back();
		m_NavHistory.pop_back();

		// M117: every restore path passes pushHistory=false - Back must
		// consume history, never grow it.
		switch (e.Kind)
		{
			case NavEntry::Target::Civ:
				for (const auto& c : m_Regions.All())
					if (c.Name == e.Name)
					{
						NavigateTo(c, e.Year, /*pushHistory=*/false);
						return;
					}
				return;

			case NavEntry::Target::Person:
				m_Selected.reset();
				m_SelectedCityName.clear();
				m_SelectedCountryName.clear();
				m_SelectedHitName.clear();
				m_SelectedEventIndex = -1;
				m_AnalysisSelected   = false;
				m_SelectedPersonName = e.Name;
				m_Year = glm::clamp(e.Year, m_YearMin, m_YearMax);
				CancelFetch();
				CancelAIBriefing();
				return;

			case NavEntry::Target::Event:
			{
				int idx = e.EventIndex;
				const auto& all = m_Events.All();
				if (idx < 0 || idx >= (int)all.size() || all[idx].Name != e.Name)
					idx = FindEventIndex(e.Name, e.Year);   // the DB may have grown
				if (idx >= 0)
					SelectEvent(idx, /*pushHistory=*/false);
				return;
			}

			case NavEntry::Target::City:
			case NavEntry::Target::Country:
				m_Selected.reset();
				m_SelectedPersonName.clear();
				m_SelectedHitName.clear();
				m_SelectedEventIndex = -1;
				m_AnalysisSelected   = false;
				if (e.Kind == NavEntry::Target::Country)
				{
					m_SelectedCountryName = e.Name;
					m_SelectedCityName    = e.Aux;
				}
				else
				{
					m_SelectedCountryName.clear();
					m_SelectedCityName = e.Name;
				}
				m_Year = glm::clamp(e.Year, m_YearMin, m_YearMax);
				CancelFetch();
				CancelAIBriefing();
				return;

			case NavEntry::Target::Hit:
				if (FindPinnedHit(e.Name))
				{
					m_Selected.reset();
					m_SelectedPersonName.clear();
					m_SelectedCityName.clear();
					m_SelectedCountryName.clear();
					m_SelectedEventIndex = -1;
					m_AnalysisSelected   = false;
					m_SelectedHitName = e.Name;
					m_Year = glm::clamp(e.Year, m_YearMin, m_YearMax);
				}
				return;

			case NavEntry::Target::Analysis:
				if (m_AnalysisResult.Ok)
					SelectAnalysis(/*pushHistory=*/false);
				return;

			default:
				return;
		}
	}

} // namespace HistoricalMap
