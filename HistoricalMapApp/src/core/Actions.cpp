// Actions.cpp — HistoricalMapLayer 的逻辑/动作方法(fetch/AI/分析/生成/导航/关系网 等)
// 从 god-file 搬出(解耦 阶段一);仍是 HistoricalMapLayer:: 方法。生命周期留在 HistoricalMapLayer.cpp。

#include "HistoricalMapLayer.h"
#include "SearchIngest.h"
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
#include "../story/StoryGen.h"   // M175: story beats prompt + parser
#include "YearFormat.h"
#include "SessionState.h"
#include "Localization.h"
#include "DataLocalization.h"
#include "LoadingScreen.h"
#include "CurrentEvents.h"
#include "AiEventGen.h"   // GenEvent / ParseGenEvents (used by FetchCurrentEvents)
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

	// M104: one place that writes remote hits to disk and merges them live.
	// M104: the shared processing funnel. Whatever the channel — Wikipedia,
	// Google or the model — the rows get their type, coordinates and date from
	// Wikidata before they are allowed anywhere near the databases.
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
		m_InfoFocus          = InfoFocus::Auto;   // M154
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

		AiConfig cfg = LoadAiConfig();
		m_LlmAsk    = Hazel::CreateScope<LlmAskClient>(cfg);
		HZ_INFO("AI clients reloaded (configured: {}).", cfg.Ok());
	}

	// M103: hand the article now open in the Reader to the extractor. Results
	// join the normal remote-hit list, so they inherit Read / Compare / Save and
	// land in the ingest layer as unverified — exactly like a search result.
	// M136: keep the current result before the surface moves to another
	// bracket entry (a new Analyze click, or a click in the bracket list).
	// M138: the bracket's memory — everything collected (topics AND finished
	// results) round-trips through assets/data/analysis_history.yaml, so a
	// restart brings the whole history back, instantly viewable, offline.
	// M127: the "left vs right" pass. The AI splits the affair into two
	// opposing sides along the USER'S INTENT (typed in the Perspectives
	// window: who benefits? who supports? who caused it?), cites one
	// Wikipedia-grounded entity per piece of evidence, and the globe draws
	// each piece in its side's colour.
	// M108: make the analysis the ACTIVE SELECTION — the Information window
	// shows it, exactly like a clicked civilization or web hit.
	void HistoricalMapLayer::ClearReaderEntities()
	{
		m_ReaderEntities.clear();
		m_ReaderEntityIndex.clear();
		m_AnnotatedTitle.clear();
		m_AnnotateStatus.clear();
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

	// M155: parse regions_world.geojson (3.1MB, ~13s under yaml-cpp) on a WORKER
	// thread into a temp DB - it touches only the file, so no shared state. The
	// merge into the live DB happens on the main thread in PumpRegionWorld.
	void HistoricalMapLayer::BeginRegionWorldAsync()
	{
		if (m_RegionWorldStarted) return;
		m_RegionWorldStarted = true;
		std::error_code ec;
		if (!std::filesystem::exists("assets/data/regions_world.geojson", ec))
		{
			// No world layer yet (run tools/fetch_basemaps.py). Skip straight to
			// enrichment so the curated civs still get their descriptions.
			m_RegionWorldReady.store(true);
			return;
		}
		m_RegionWorldThread = std::thread([this]
		{
			RegionLoader::LoadGeoJsonFile("assets/data/regions_world.geojson",
				m_RegionWorldTmp, /*merge=*/false);
			m_RegionWorldReady.store(true);   // temp DB published before the flag
		});
	}

	void HistoricalMapLayer::PumpRegionWorld()
	{
		if (!m_RegionWorldStarted || m_RegionWorldMerged) return;
		if (!m_RegionWorldReady.load()) return;
		if (m_RegionWorldThread.joinable()) m_RegionWorldThread.join();
		m_RegionWorldMerged = true;

		std::vector<Civilization> civs = m_RegionWorldTmp.Extract();
		if (!civs.empty())
		{
			m_Regions.Merge(std::move(civs));   // O(n) dedup, main thread
			HZ_INFO("World country layer merged (async): {} total polities.",
				m_Regions.All().size());
		}
		// All polities are in now - apply the enrichment cache (descriptions).
		BeginEnrichmentCacheAsync();
	}

	// M161: parse the ingest layer OFF the main thread (search + concept-lens
	// records grow without bound; yaml-cpp is slow, so a big library would
	// freeze the loading screen). The parse touches only files + temp DBs; the
	// merge into the live DBs happens on the main thread in PumpIngest.
	void HistoricalMapLayer::BeginIngestAsync()
	{
		if (m_IngestStarted) return;
		m_IngestStarted = true;
		if (m_IngestCount <= 0) { m_IngestReady.store(true); return; }
		m_IngestThread = std::thread([this]
		{
			SearchIngest::ParseAll(m_IngestCitiesTmp, m_IngestEventsTmp, m_IngestPeopleTmp);
			m_IngestReady.store(true);   // temp DBs published before the flag
		});
	}

	void HistoricalMapLayer::PumpIngest()
	{
		if (!m_IngestStarted || m_IngestMerged) return;
		if (!m_IngestReady.load()) return;
		if (m_IngestThread.joinable()) m_IngestThread.join();
		m_IngestMerged = true;

		// Curated data is already loaded, so Add/Append (which skip existing
		// names) let curated win any collision - same order as the old sync load.
		int total = 0;
		const size_t cBefore = m_Cities.All().size();
		m_Cities.Add(m_IngestCitiesTmp.All());
		total += (int)(m_Cities.All().size() - cBefore);
		total += m_Events.Append(m_IngestEventsTmp.All());
		total += m_People.Append(m_IngestPeopleTmp.All());
		if (total > 0)
			HZ_INFO("SearchIngest merged (async): {} record(s).", total);
	}

	// M155: parse the enrichment cache OFF the main thread (it is the biggest
	// file in the app, 3.75MB, and was freezing the loading screen). The parse
	// touches only the file; results are applied on the main thread by
	// PumpEnrichmentCache in bounded chunks.
	void HistoricalMapLayer::BeginEnrichmentCacheAsync()
	{
		if (m_EnrichCacheStarted) return;
		m_EnrichCacheStarted = true;
		m_EnrichCacheThread = std::thread([this]
		{
			auto v = WorldEnrichment::ParseCache();   // heavy parse, file-only
			m_EnrichCache = std::move(v);             // published before the flag
			m_EnrichCacheReady.store(true);
		});
	}

	void HistoricalMapLayer::PumpEnrichmentCache()
	{
		if (!m_EnrichCacheStarted || m_EnrichCacheDone) return;
		if (!m_EnrichCacheReady.load()) return;   // still parsing on the worker

		// Apply a bounded chunk on the MAIN thread each frame (ApplyEnrichment
		// mutates the region DB + localization, which the UI reads - so it must
		// stay single-threaded; chunking keeps any single frame cheap).
		const size_t kChunk = 400;
		const size_t end = std::min(m_EnrichCache.size(), m_EnrichCacheAt + kChunk);
		for (; m_EnrichCacheAt < end; ++m_EnrichCacheAt)
		{
			const auto& e = m_EnrichCache[m_EnrichCacheAt];
			if (m_Regions.ApplyEnrichment(e.Name, e.Summary, e.Wikipedia, e.Mentions))
			{
				DataLocalization::AddRuntime(e.Name, e.NameZh);
				DataLocalization::AddRuntime(e.Summary, e.SummaryZh);
			}
		}
		if (m_EnrichCacheAt >= m_EnrichCache.size())
		{
			m_EnrichCacheDone = true;
			if (m_EnrichCacheThread.joinable()) m_EnrichCacheThread.join();
			m_EnrichCache.clear();
			m_EnrichCache.shrink_to_fit();
			// Cached descriptions are in; now start the network worker for
			// whatever is STILL missing - without re-parsing the cache.
			StartEnrichment(/*force=*/false, /*applyCache=*/false);
		}
	}

	void HistoricalMapLayer::StartEnrichment(bool force, bool applyCache)
	{
		// Apply anything already on disk first (idempotent: only fills empty
		// fields, never overwrites a curated entry or a duplicate translation).
		// M155: skip when the caller already applied the cache asynchronously.
		if (applyCache)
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
		m_SelectedEventIndex = -1;          // M154: no lingering event
		m_AnalysisSelected = false;
		m_InfoFocus = InfoFocus::Civ;       // M154: the civilization owns Info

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

		m_Wiki->FetchArticleAsync(LD(query),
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

		m_SelectedEventIndex = eventIndex;
		m_AnalysisSelected   = false;   // M108: the event takes the window
		m_InfoFocus          = InfoFocus::Event;   // M154: the event owns Info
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

	// M143: the AI deep answer. Gathers the clicked element's key related
	// elements from the knowledge base (the same relations the Control view
	// uses) and asks the LLM to WEAVE THEM into one grounded reading. It
	// writes no data — the elements and relations already live on disk.
	void HistoricalMapLayer::RunDeepAnswer(const std::string& subject)
	{
		if (subject.empty()) return;
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			// Not offline as a bug — just no key/local model yet. Say so where
			// the user is looking (the info card), and point at Settings.
			m_DeepSubject = subject;
			m_DeepError   = T("AI is not set up yet. Open Game Menu -> Settings -> AI and add an API key, or turn on a local model (Ollama / LM Studio).");
			m_DeepState   = FetchState::Failed;
			return;
		}

		// Pull the subject's related elements (contemporaries + before/after).
		RefreshElementRelations();

		std::string user = "Subject: " + subject + "\n\n";
		auto listRel = [&](const char* label, const std::vector<ElemRef>& v)
		{
			if (v.empty()) return;
			user += label; user += "\n";
			int n = 0;
			for (const auto& r : v)
			{
				if (r.Name.empty()) continue;
				user += "- [";
				user += ElementCategoryName(r.Cat);
				user += "] ";
				user += r.Name;
				if (r.Year != INT_MIN) { user += " ("; user += FormatYear(r.Year); user += ")"; }
				user += "\n";
				if (++n >= 12) break;
			}
			user += "\n";
		};
		listRel("Contemporaries (same era):", m_RelHorizontal);
		listRel("Leading up to it:",          m_RelBefore);
		listRel("Following it:",              m_RelAfter);

		const bool zh = (GetLanguage() == Language::Chinese);
		std::string sys =
			"You are a rigorous historian. You are given a SUBJECT and its KEY "
			"RELATED ELEMENTS drawn from a curated knowledge base. Write a deep, "
			"connected explanation of the subject that WEAVES THESE ELEMENTS "
			"TOGETHER - show how they link to the subject and to one another: "
			"what led to what, who influenced whom, what followed. Organise it "
			"into a few short SECTIONS, each a heading line ending with ':' then "
			"2-4 sentences. Ground every claim in the listed elements and "
			"well-known history; do not invent specific elements that were not "
			"provided. 250-500 words.";
		sys += zh ? " Reply in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87)."
		          : " Reply in English.";

		m_DeepSubject = subject;
		m_DeepAnswer.clear();
		m_DeepError.clear();
		m_DeepState      = FetchState::Loading;
		const uint64_t myToken = ++m_DeepToken;

		m_LlmAsk->AskAsync(sys, user, [this, myToken](LlmResult r)
		{
			if (myToken != m_DeepToken) return;   // a newer deep answer superseded us
			if (r.Ok) { m_DeepAnswer = std::move(r.Text); m_DeepState = FetchState::Loaded; }
			else      { m_DeepError = r.Error.empty() ? std::string("AI request failed.") : r.Error;
			            m_DeepState = FetchState::Failed; }
		});
	}

	// M150: Concept Lens - one concept -> essence + timeline + relation graph,
	// grounded on the Wikipedia body with AI allowed to add flagged extras.
	void HistoricalMapLayer::RunConceptLens(const std::string& subject, bool asBase, bool pushHistory)
	{
		if (subject.empty()) return;
		if (asBase) m_ConceptBase = subject;   // M168: remember the geographic base
		m_ShowConcept     = true;
		m_ConceptTab      = 2;   // M172: open on the Events (research) tab
		// M177: push the concept we are leaving onto the back-stack (browser-like)
		// so the lens gets a working "Back" across drill-ins / focuses / new opens.
		if (pushHistory && !m_Concept.Subject.empty() && m_Concept.Subject != subject)
			m_ConceptHistory.push_back(m_Concept.Subject);
		m_Concept         = ConceptGraph{};
		m_Concept.Subject = subject;
		// M178: a concept search/drill takes over the Information window. If the
		// selected TOP entity is not this subject, clear it so the top box does
		// not contradict the concept in the bottom box (matching entity is kept).
		{
			const bool keep =
				(!m_SelectedPersonName.empty()  && m_SelectedPersonName  == subject) ||
				(!m_SelectedCityName.empty()    && m_SelectedCityName    == subject) ||
				(!m_SelectedCountryName.empty() && m_SelectedCountryName == subject) ||
				(m_Selected.has_value() && m_Selected->Civ.Name == subject) ||
				(m_SelectedEventIndex >= 0 && m_SelectedEventIndex < (int)m_Events.All().size() &&
				 m_Events.All()[m_SelectedEventIndex].Name == subject);
			if (!keep)
			{
				m_Selected.reset();
				m_SelectedPersonName.clear();
				m_SelectedCityName.clear();
				m_SelectedCountryName.clear();
				m_SelectedHitName.clear();
				m_SelectedEventIndex = -1;
			}
		}
		m_ConceptError.clear();

		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_ConceptError = T("AI is not set up yet. Open Game Menu -> Settings -> AI and add an API key, or turn on a local model (Ollama / LM Studio).");
			m_ConceptState = FetchState::Failed;
			return;
		}

		m_ConceptState       = FetchState::Loading;
		const uint64_t myTok  = ++m_ConceptToken;
		const bool zh         = (GetLanguage() == Language::Chinese);

		// Fire the model once a reference body (possibly empty) is in hand.
		auto launch = [this, subject, myTok, zh](const std::string& body)
		{
			if (myTok != m_ConceptToken) return;   // superseded
			const std::string sys = ConceptSystemPrompt(zh);
			const std::string usr = ConceptUserPrompt(subject, body);

			// Attempt 1: STRONG constraint - json_schema forces the local model
			// to emit exactly {essence,timeline[],edges[]} at the grammar level.
			// Attempt 2 (fallback): if the endpoint rejects json_schema (older
			// server), retry once unconstrained so the feature still works and
			// the tolerant parser handles the reply.
			m_LlmAsk->AskAsync(sys, usr, [this, myTok, subject, sys, usr](LlmResult r)
			{
				if (myTok != m_ConceptToken) return;
				if (r.Ok)
				{
					ConceptGraph g = ParseConceptGraph(r.Text, subject);
					if (g.Ok) { m_Concept = std::move(g); m_ConceptState = FetchState::Loaded; IngestConceptTimelineToEvents(); IngestConceptPeople(); IngestConceptCountries(); RunStudy(subject); return; }
				}
				// Constrained attempt failed → retry once without the schema.
				m_LlmAsk->AskAsync(sys, usr, [this, myTok, subject](LlmResult r2)
				{
					if (myTok != m_ConceptToken) return;
					if (r2.Ok)
					{
						ConceptGraph g = ParseConceptGraph(r2.Text, subject);
						if (g.Ok) { m_Concept = std::move(g); m_ConceptState = FetchState::Loaded; IngestConceptTimelineToEvents(); IngestConceptPeople(); IngestConceptCountries(); RunStudy(subject); return; }
						m_ConceptError = T("AI reply could not be parsed - try again.");
					}
					else
						m_ConceptError = r2.Error.empty() ? std::string("AI request failed.") : r2.Error;
					m_ConceptState = FetchState::Failed;
				});
			}, ConceptResponseFormat());
		};

		// Ground on the Wikipedia article: reuse the cached body if present,
		// else fetch it first and then launch.
		auto it = m_WikiBody.find(subject);
		if (it != m_WikiBody.end())
			launch(it->second);
		else if (m_Wiki)
		{
			m_WikiPending.insert(subject);
			m_Wiki->FetchArticleAsync(LD(subject), [this, subject, launch](WikipediaArticle a)
			{
				m_WikiPending.erase(subject);
				m_WikiBody[subject] = a.Ok ? a.Text : std::string();
				launch(m_WikiBody[subject]);
			});
		}
		else
			launch(std::string());
	}

	// M158: after a Concept Lens resolves, quietly verify each timeline
	// milestone against Wikipedia in the background. If Wikipedia HAS an
	// article for it, add it to the Events element list (so it shows in the
	// Controls list and on the time scrubber). The lens's own Events tab lists
	// the same nouns; relationship-tree nodes are deliberately NOT ingested.
	void HistoricalMapLayer::IngestConceptTimelineToEvents()
	{
		if (!m_Wiki) return;
		const std::string subject = m_Concept.Subject;
		const uint64_t    tok     = m_ConceptToken;

		// M165: use the concise event NOUNS the lens extracted (short, exact
		// Wikipedia titles) - NOT the sentence-y timeline milestones, which
		// rarely match an article. Snapshot them so the async callbacks don't
		// depend on m_Concept, which a later lens run may replace.
		struct Pending { std::string name; std::string wiki; int year; };
		std::vector<Pending> items;
		for (const auto& ev : m_Concept.Events)
		{
			if (ev.Name.empty()) continue;
			// M171: search by the distilled wiki keyword; display the readable name.
			items.push_back({ ev.Name, ev.WikiKey.empty() ? ev.Name : ev.WikiKey, ev.Year });
		}

		for (const auto& p : items)
		{
			m_Wiki->FetchSummaryAsync(p.wiki,
				[this, tok, subject, p](WikipediaSummary s)
			{
				if (tok != m_ConceptToken) return;   // a newer lens superseded this run
				if (!s.Ok) return;                    // Wikipedia has no such article -> skip
				// Precise hit only: drop disambiguation pages so a vague noun does
				// not link to a "may refer to" stub.
				if (s.Extract.find("may refer to") != std::string::npos) return;
				HistoricalEvent e;
				e.Prov.Ingested  = true;
				e.Prov.Source    = "wikipedia";
				e.Prov.SourceUrl = s.PageUrl;
				e.Name        = p.name;              // M171: readable event (understanding)
				e.Description  = s.Extract;           // content from the wiki article (p.wiki)
				e.CivName      = subject;             // group this lens's events together
				e.Year         = p.year;
				e.FromAi       = true;                // amber marker / list provenance
				e.Kind         = "event";
				if (s.HasCoords) { e.Location = LatLon{ s.Lat, s.Lon }; e.HasCoords = true; }
				else             { e.Location = LatLon{ 0.0f, 0.0f };   e.HasCoords = false; }
				if (m_Events.Append({ e }) > 0)
					SearchIngest::AppendEvent(e);   // persist only genuinely new ones
			});
		}
	}

	// M166: person layer, mirroring the event ingest. The lens extracts concise
	// PERSON nouns (English Wikipedia titles); verify each against Wikipedia and,
	// on an exact hit, add it to the People list (Controls + globe birthplace)
	// and persist via SearchIngest. Coordinates come from the summary when the
	// article carries them, else the person is list-only.
	void HistoricalMapLayer::IngestConceptPeople()
	{
		if (!m_Wiki) return;
		const std::string subject = m_Concept.Subject;
		const uint64_t    tok     = m_ConceptToken;

		struct Pending { std::string name; int birth; int death; bool org; };
		std::vector<Pending> items;
		for (const auto& pn : m_Concept.People)
		{
			if (pn.Name.empty()) continue;
			items.push_back({ pn.Name, pn.BirthYear, pn.DeathYear, pn.Kind == "organization" });
		}

		for (const auto& p : items)
		{
			m_Wiki->FetchSummaryAsync(p.name,
				[this, tok, subject, p](WikipediaSummary s)
			{
				if (tok != m_ConceptToken) return;   // a newer lens superseded this run
				if (!s.Ok) return;                    // no article -> skip
				if (s.Extract.find("may refer to") != std::string::npos) return;
				HistoricalPerson person;
				person.Prov.Ingested  = true;
				person.Prov.Source    = "wikipedia";
				person.Prov.SourceUrl = s.PageUrl;
				person.Name        = s.Title.empty() ? p.name : s.Title;   // canonical wiki title
				person.Description  = s.Extract;
				person.CivName      = subject;
				person.BirthYear    = p.birth;
				// Keep AliveAt() usable when the model omitted a death year.
				person.DeathYear    = p.death != 0 ? p.death
				                    : (p.birth != 0 ? p.birth + 100 : 0);
				person.WikipediaUrl = s.PageUrl;
				person.FromAi       = true;
				person.Kind         = p.org ? PersonKind::Organization : PersonKind::Individual;
				if (s.HasCoords) person.BirthPlace = LatLon{ s.Lat, s.Lon };
				else             person.BirthPlace = LatLon{ 0.0f, 0.0f };
				person.DeathPlace = person.BirthPlace;
				if (m_People.Append({ person }) > 0)
					SearchIngest::AppendPerson(person);   // persist only genuinely new ones
			});
		}
	}

	// M167: country/polity layer, same wiki-verify pipeline. The lens extracts
	// English country/empire names; on an exact Wikipedia hit, add a Country
	// (point label from the summary coords, else list-only) to m_Countries and
	// persist it. NOTE: m_Countries has NO time dimension, so an ingested polity
	// shows at every year, alongside the present-day country labels.
	void HistoricalMapLayer::IngestConceptCountries()
	{
		if (!m_Wiki) return;
		const uint64_t tok = m_ConceptToken;

		struct Pending { std::string name; int start; int end; };
		std::vector<Pending> items;
		for (const auto& cn : m_Concept.Countries)
			if (!cn.Name.empty()) items.push_back({ cn.Name, cn.StartYear, cn.EndYear });

		for (const Pending& p : items)
		{
			m_Wiki->FetchSummaryAsync(p.name,
				[this, tok, p](WikipediaSummary s)
			{
				if (tok != m_ConceptToken) return;   // a newer lens superseded this run
				if (!s.Ok) return;                    // no article -> skip
				if (s.Extract.find("may refer to") != std::string::npos) return;
				Country c;
				c.Name       = s.Title.empty() ? p.name : s.Title;
				c.Location   = s.HasCoords ? LatLon{ s.Lat, s.Lon } : LatLon{ 0.0f, 0.0f };
				c.Population  = 50000000;   // sentinel so it clears the zoom-tier gate
				c.StartYear   = p.start;
				c.EndYear     = p.end;
				c.FromAi      = true;       // M170: lens polity -> time-gated
				if (m_Countries.Append({ c }) > 0)
					SearchIngest::AppendCountry(c);   // persist only genuinely new ones
			});
		}
	}

	// M173: generate the Study guide for a subject - a separate, deeper AI call
	// (phased narrative). Independent of RunConceptLens / ConceptGraph.
	void HistoricalMapLayer::RunStudy(const std::string& subject)
	{
		if (subject.empty()) return;
		m_StudySubject = subject;   // mark as attempted so the tab doesn't re-kick
		m_Study.clear();
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_StudyState = FetchState::Failed;
			return;
		}
		m_StudyState = FetchState::Loading;
		const uint64_t tok = ++m_StudyToken;
		const bool zh = (GetLanguage() == Language::Chinese);
		std::string body;
		auto it = m_WikiBody.find(subject);
		if (it != m_WikiBody.end()) body = it->second;

		m_LlmAsk->AskAsync(StudySystemPrompt(zh), StudyUserPrompt(subject, body),
			[this, tok](LlmResult r)
		{
			if (tok != m_StudyToken) return;   // superseded
			if (r.Ok)
			{
				std::vector<StudyPhase> ph = ParseStudyPhases(r.Text);
				if (!ph.empty()) { m_Study = std::move(ph); m_StudyState = FetchState::Loaded; return; }
			}
			m_StudyState = FetchState::Failed;
		});
	}

	// M174: generate the reference-class comparison for a subject (separate AI
	// call). Lazy - kicked from the Compare tab when first opened for a subject.
	void HistoricalMapLayer::RunCompare(const std::string& subject)
	{
		if (subject.empty()) return;
		m_CompareSubject = subject;
		m_Compare = CompareResult{};
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_CompareState = FetchState::Failed;
			return;
		}
		m_CompareState = FetchState::Loading;
		const uint64_t tok = ++m_CompareToken;
		const bool zh = (GetLanguage() == Language::Chinese);
		std::string body;
		auto it = m_WikiBody.find(subject);
		if (it != m_WikiBody.end()) body = it->second;

		m_LlmAsk->AskAsync(ComparePromptSystem(zh), ComparePromptUser(subject, body),
			[this, tok](LlmResult r)
		{
			if (tok != m_CompareToken) return;   // superseded
			if (r.Ok)
			{
				CompareResult c = ParseCompareResult(r.Text);
				if (!c.Factors.empty() || !c.ClassName.empty())
				{ m_Compare = std::move(c); m_CompareState = FetchState::Loaded; return; }
			}
			m_CompareState = FetchState::Failed;
		});
	}

	// M175: geo-temporal story playback (decoupled src/story module). One AI
	// call turns the subject into an ordered set of place-in-time beats, then
	// loads the headless player and starts it. Single LLM slot: callers guard.
	void HistoricalMapLayer::RunStory(const std::string& subject)
	{
		if (subject.empty()) return;
		m_StorySubject = subject;
		m_Story.Clear();
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			m_StoryState = FetchState::Failed;
			return;
		}
		m_StoryState = FetchState::Loading;
		const uint64_t tok = ++m_StoryToken;
		const bool zh = (GetLanguage() == Language::Chinese);

		m_LlmAsk->AskAsync(story::StoryGenSystemPrompt(zh),
		                   story::StoryGenUserPrompt(subject, zh),
			[this, tok, subject](LlmResult r)
		{
			if (tok != m_StoryToken) return;   // superseded
			if (r.Ok)
			{
				story::Story s = story::ParseStory(r.Text, subject);
				if (!s.Empty())
				{
					m_Story.Load(std::move(s));
					m_Story.Play();
					m_StoryState = FetchState::Loaded;
					return;
				}
			}
			m_StoryState = FetchState::Failed;
		});
	}

	void HistoricalMapLayer::RefreshElementRelations()
	{
		const NavEntry cur = CaptureNav();
		std::string key;
		if (cur.Kind == NavEntry::Target::Event ||
		    cur.Kind == NavEntry::Target::Person ||
		    cur.Kind == NavEntry::Target::City ||
		    cur.Kind == NavEntry::Target::Country ||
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
		else if (cur.Kind == NavEntry::Target::Civ)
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
		else   // Country (present-day): gather elements near its point (M156)
		{
			const Country* coc = m_Countries.Find(cur.Name);
			if (!coc) { m_RelKey.clear(); return; }
			y0 = m_Year; y1 = m_YearMax;
			loc = coc->Location; hasLoc = true;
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
				m_InfoFocus = InfoFocus::Person;   // M154
				break;
			case ElementCategory::City:
				PushNav();
				m_SelectedCountryName.clear();
				m_SelectedCityName = e.Name;
				m_InfoFocus = InfoFocus::City;     // M154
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
				return;

			default:
				return;
		}
	}

} // namespace HistoricalMap
