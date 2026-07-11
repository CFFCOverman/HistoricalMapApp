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


namespace HistoricalMap {


	// Stable per-civilization colour. We want successive civs in the panel /
	// on the map to be distinguishable, so we hash the name into a hue and
	// dial saturation/value to land in a saturated mid-tone that reads on the
	// dark blue basemap fallback.

	// Sniff the first few bytes to skip images Hazel's loader will choke on.
	// Hazel only supports 3-channel (RGB) and 4-channel (RGBA); a grayscale
	// PNG or palette PNG passed in will crash glTextureStorage2D.
	//
	// PNG color type lives at byte 25 of the file (IHDR chunk):
	//   0 = grayscale,  2 = RGB,  3 = palette,  4 = gray+alpha,  6 = RGBA
	// For JPG/BMP we trust the file — grayscale JPGs are rare.
	static bool LooksLikeRGBImage(const std::string& path)
	{
		std::ifstream f(path, std::ios::binary);
		if (!f) return false;
		unsigned char buf[26] = { 0 };
		f.read(reinterpret_cast<char*>(buf), 26);
		static const unsigned char pngMagic[8] = {
			0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A
		};
		const bool isPng = std::memcmp(buf, pngMagic, 8) == 0;
		if (!isPng) return true;   // probably JPG/BMP — trust it
		const unsigned char colorType = buf[25];
		return colorType == 2 || colorType == 6;
	}

	// Game-HUD theme: near-black glassy panels, cyan energy accents, visible
	// frame borders, strong rounding — sci-fi strategy-game cockpit look.
	static void ApplyFancyTheme()
	{
		ImGuiStyle& style = ImGui::GetStyle();
		style.WindowRounding    = 10.0f;
		style.ChildRounding     = 8.0f;
		style.FrameRounding     = 6.0f;
		style.PopupRounding     = 8.0f;
		style.GrabRounding      = 6.0f;
		style.ScrollbarRounding = 10.0f;
		style.WindowTitleAlign  = ImVec2(0.5f, 0.5f);
		style.WindowPadding     = ImVec2(12.0f, 12.0f);
		style.FramePadding      = ImVec2(9.0f, 5.0f);
		style.ItemSpacing       = ImVec2(8.0f, 6.0f);
		style.WindowBorderSize  = 1.0f;
		style.FrameBorderSize   = 1.0f;
		style.ScrollbarSize     = 12.0f;
		style.GrabMinSize       = 12.0f;

		// Palette: void black-blue base, cyan (#33CFFF-ish) accent.
		const ImVec4 kAccent      (0.20f, 0.81f, 1.00f, 1.00f);
		const ImVec4 kAccentDim   (0.10f, 0.42f, 0.58f, 1.00f);
		const ImVec4 kAccentGlow  (0.20f, 0.81f, 1.00f, 0.35f);

		ImVec4* c = style.Colors;
		c[ImGuiCol_Text]             = ImVec4(0.86f, 0.93f, 0.98f, 1.00f);
		c[ImGuiCol_TextDisabled]     = ImVec4(0.42f, 0.55f, 0.66f, 1.00f);
		c[ImGuiCol_WindowBg]         = ImVec4(0.030f, 0.045f, 0.075f, 0.92f);
		c[ImGuiCol_ChildBg]          = ImVec4(0.045f, 0.065f, 0.105f, 0.55f);
		c[ImGuiCol_PopupBg]          = ImVec4(0.035f, 0.050f, 0.085f, 0.97f);
		c[ImGuiCol_Border]           = kAccentGlow;
		c[ImGuiCol_TitleBg]          = ImVec4(0.020f, 0.035f, 0.060f, 1.00f);
		c[ImGuiCol_TitleBgActive]    = ImVec4(0.030f, 0.110f, 0.170f, 1.00f);
		c[ImGuiCol_TitleBgCollapsed] = ImVec4(0.020f, 0.035f, 0.060f, 0.80f);
		c[ImGuiCol_FrameBg]          = ImVec4(0.060f, 0.095f, 0.150f, 1.00f);
		c[ImGuiCol_FrameBgHovered]   = ImVec4(0.085f, 0.150f, 0.230f, 1.00f);
		c[ImGuiCol_FrameBgActive]    = ImVec4(0.100f, 0.200f, 0.300f, 1.00f);
		c[ImGuiCol_Button]           = ImVec4(0.070f, 0.190f, 0.280f, 1.00f);
		c[ImGuiCol_ButtonHovered]    = ImVec4(0.090f, 0.310f, 0.450f, 1.00f);
		c[ImGuiCol_ButtonActive]     = ImVec4(0.120f, 0.470f, 0.660f, 1.00f);
		c[ImGuiCol_Header]           = ImVec4(0.080f, 0.230f, 0.340f, 0.85f);
		c[ImGuiCol_HeaderHovered]    = ImVec4(0.100f, 0.330f, 0.480f, 0.95f);
		c[ImGuiCol_HeaderActive]     = ImVec4(0.130f, 0.450f, 0.640f, 1.00f);
		c[ImGuiCol_SliderGrab]       = kAccent;
		c[ImGuiCol_SliderGrabActive] = ImVec4(0.55f, 0.92f, 1.00f, 1.00f);
		c[ImGuiCol_CheckMark]        = kAccent;
		c[ImGuiCol_Separator]        = ImVec4(0.15f, 0.35f, 0.50f, 0.60f);
		c[ImGuiCol_SeparatorHovered] = kAccentDim;
		c[ImGuiCol_SeparatorActive]  = kAccent;
		c[ImGuiCol_ScrollbarBg]      = ImVec4(0.020f, 0.035f, 0.060f, 0.60f);
		c[ImGuiCol_ScrollbarGrab]    = ImVec4(0.100f, 0.250f, 0.370f, 0.80f);
		c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.130f, 0.350f, 0.510f, 0.95f);
		c[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.160f, 0.450f, 0.650f, 1.00f);
		c[ImGuiCol_ResizeGrip]        = kAccentGlow;
		c[ImGuiCol_ResizeGripHovered] = kAccentDim;
		c[ImGuiCol_ResizeGripActive]  = kAccent;
	}

	// Aspect ratio matches equirectangular map (2:1). The controller will
	// recompute as the window resizes via the orthographic camera's projection.
	HistoricalMapLayer::HistoricalMapLayer()
		: Hazel::Layer("HistoricalMapLayer"),
		  m_CameraController(2.0f / 1.0f, /*rotation=*/false)
	{
	}

	void HistoricalMapLayer::OnAttach()
	{
		HZ_PROFILE_FUNCTION();

		// ImGui setup that MUST run before the first frame builds the font atlas
		// — especially merging CJK glyphs (adding a font mid-run invalidates the
		// atlas and asserts). The heavy asset/data loading is deferred to
		// LazyInit() (run on ~frame 3) so the loading screen paints first; see
		// OnUpdate()/OnImGuiRender()/OnEvent() which gate on m_Initialized.
		ApplyFancyTheme();

		// Windows move only from their title bar. Without this, press-dragging
		// on plain text counts as "drag the window", which hijacked the
		// drag-to-select-a-phrase gesture in linked text (M40).
		ImGui::GetIO().ConfigWindowsMoveFromTitleBarOnly = true;

		// Don't let the ImGuiLayer swallow input events before they reach us:
		// with blocking on, ESC stopped responding whenever any ImGui window
		// had focus (M57). Our own handlers already check WantCaptureKeyboard/
		// WantCaptureMouse where it matters, so blocking is redundant here.
		Hazel::Application::Get().GetImGuiLayer()->BlockEvents(false);

		// Merge CJK glyphs into the default font so 中文 renders (both for the
		// Chinese UI and for native names like 秦始皇 in any language). Must
		// happen before the first frame builds the font atlas.
#ifdef HZ_PLATFORM_WINDOWS
		{
			ImGuiIO& io = ImGui::GetIO();
			ImFontConfig cfg;
			cfg.MergeMode = true;   // merge into the font Hazel already loaded
			const char* cjkCandidates[] = {
				"C:/Windows/Fonts/msyh.ttc",     // Microsoft YaHei
				"C:/Windows/Fonts/msyh.ttf",
				"C:/Windows/Fonts/simhei.ttf",   // SimHei
				"C:/Windows/Fonts/simsun.ttc",   // SimSun
			};
			for (const char* path : cjkCandidates)
			{
				std::error_code ec;
				if (!std::filesystem::exists(path, ec)) continue;
				if (io.Fonts->AddFontFromFileTTF(path, 20.0f, &cfg,
						io.Fonts->GetGlyphRangesChineseFull()))
				{
					HZ_INFO("Merged CJK glyphs from {}", path);
					break;
				}
			}
		}
#endif
	}

	void HistoricalMapLayer::LazyInit()
	{
		HZ_PROFILE_FUNCTION();

		// World map texture disabled by default to avoid Hazel's loader
		// crashing on non-RGB images (grayscale PNG/JPG, palette PNG, etc.).
		// Set HM_ENABLE_WORLD_MAP_TEXTURE=1 and supply a verified RGB image
		// at assets/textures/world_map.png to enable.
#if defined(HM_ENABLE_WORLD_MAP_TEXTURE) && HM_ENABLE_WORLD_MAP_TEXTURE
		const char* mapCandidates[] = {
			"assets/textures/world_map.png",
			"assets/textures/world_map.jpg",
			"assets/textures/world_map.jpeg",
			"assets/textures/world_map.bmp",
		};
		for (const char* path : mapCandidates)
		{
			std::error_code ec;
			if (!std::filesystem::exists(path, ec)) continue;
			if (!LooksLikeRGBImage(path))
			{
				HZ_WARN("Skipping {}: not an RGB image.", path);
				continue;
			}
			auto tex = Hazel::Texture2D::Create(path);
			if (tex && tex->GetWidth() > 1 && tex->GetHeight() > 1)
			{
				m_WorldMapTexture = tex;
				HZ_INFO("Loaded world map from {}", path);
				break;
			}
		}
		if (!m_WorldMapTexture)
			HZ_WARN("No usable world_map.* — flat-colour fallback.");
#else
		HZ_INFO("World map texture disabled (HM_ENABLE_WORLD_MAP_TEXTURE not set). "
		        "Using flat-colour fallback so the app can boot.");
#endif

		// Terrain base layer (M61/M64) — equirectangular earth, wrapped onto
		// the globe and used as the flat-map base too. Prefers the NASA
		// Blue Marble jpg (true projection — run tools/fetch_earth.py) over
		// the bundled generated png.
		{
			const char* terrainCandidates[] = {
				"assets/textures/earth_terrain.jpg",   // NASA, exact projection
				"assets/textures/earth_terrain.png",   // bundled fallback
			};
			for (const char* path : terrainCandidates)
			{
				std::error_code ec;
				if (!std::filesystem::exists(path, ec)) continue;
				auto tex = Hazel::Texture2D::Create(path);
				if (tex && tex->GetWidth() > 1)
				{
					m_EarthTexture = tex;
					if (!m_WorldMapTexture)
						m_WorldMapTexture = m_EarthTexture;
					HZ_INFO("Terrain base layer: {} ({}x{}).",
						path, tex->GetWidth(), tex->GetHeight());
					break;
				}
			}
			if (!m_EarthTexture)
				HZ_WARN("No earth_terrain.* — globe stays wireframe.");

			// Optional night-lights + cloud maps (M83). Absent → the shader just
			// skips them (dark night side, no clouds). Run tools/fetch_earth.py
			// to install earth_night.jpg / earth_clouds.jpg.
			auto tryLoad = [](const char* const* paths, int n) -> Hazel::Ref<Hazel::Texture2D>
			{
				for (int i = 0; i < n; ++i)
				{
					std::error_code ec;
					if (!std::filesystem::exists(paths[i], ec)) continue;
					auto t = Hazel::Texture2D::Create(paths[i]);
					if (t && t->GetWidth() > 1) { HZ_INFO("Loaded {}.", paths[i]); return t; }
				}
				return nullptr;
			};
			const char* nightPaths[] = { "assets/textures/earth_night.jpg",
			                             "assets/textures/earth_night.png" };
			const char* cloudPaths[] = { "assets/textures/earth_clouds.jpg",
			                             "assets/textures/earth_clouds.png" };
			m_NightTexture = tryLoad(nightPaths, 2);
			m_CloudTexture = tryLoad(cloudPaths, 2);
		}

		// Textured lit globe (M81). The earlier hang was NOT the GPU — it was the
		// inline "#version 330" shader with default-block uniforms, which is
		// illegal under Hazel's shaderc→Vulkan/SPIR-V pipeline (and even if it
		// compiled, glGetUniformLocation returns -1 for SPIR-V, so SetMat4/Float3
		// silently no-op). GlobeRenderer now loads a proper "#version 450" shader
		// from a FILE (the cached path the engine's own shaders use) and feeds
		// eye/sun data through a UBO. Init() is fully guarded: if the shader or
		// texture is missing, Ready() stays false and we fall back to the
		// procedural shaded-ocean globe below — the app never stalls or breaks.
		if (m_UseGpuGlobe)
			m_Globe.Init();

		// Load polygon regions from GeoJSON.
		if (!RegionLoader::LoadGeoJsonFile("assets/data/regions.geojson", m_Regions))
			HZ_WARN("HistoricalMapLayer: region database is empty — clicks will find nothing.");

		// Country-level world layer (M63), generated by
		// tools/fetch_basemaps.py. Optional: merged on top of the curated
		// civilizations (curated names win), so every polity of each time
		// slice appears on the globe.
		{
			std::error_code ec;
			if (std::filesystem::exists("assets/data/regions_world.geojson", ec))
			{
				RegionLoader::LoadGeoJsonFile("assets/data/regions_world.geojson",
					m_Regions, /*merge=*/true);
				HZ_INFO("World country layer merged: {} total polities.",
					m_Regions.All().size());
			}
			else
				HZ_INFO("No regions_world.geojson - run tools/fetch_basemaps.py "
				        "for country-level borders.");
		}

		// Load historical events (Point features).
		if (!EventLoader::LoadGeoJsonFile("assets/data/events.geojson", m_Events))
			HZ_WARN("HistoricalMapLayer: event database is empty.");

		// AI-generated events overlay (M72): merge if present, tagged FromAi.
		{
			std::error_code ec;
			if (std::filesystem::exists("assets/data/events_ai.geojson", ec))
			{
				EventDatabase tmp;
				if (EventLoader::LoadGeoJsonFile("assets/data/events_ai.geojson", tmp))
				{
					std::vector<HistoricalEvent> aiev = tmp.All();
					for (auto& e : aiev) e.FromAi = true;
					const int n = m_Events.Append(aiev);
					HZ_INFO("Loaded {} AI event(s) from events_ai.geojson.", n);
				}
			}
		}

		// Extend the timeline to the present so current events have somewhere to
		// live (M74); load the last cached current-events batch if present.
		m_YearMax = std::max(m_YearMax, CurrentUtcYear());
		{
			std::error_code ec;
			if (std::filesystem::exists("assets/data/events_current.geojson", ec))
			{
				EventDatabase tmp;
				if (EventLoader::LoadGeoJsonFile("assets/data/events_current.geojson", tmp))
				{
					std::vector<HistoricalEvent> cur = tmp.All();
					for (auto& e : cur) { e.FromAi = true; e.Current = true; }
					const int n = m_Events.Append(cur);
					HZ_INFO("Loaded {} current event(s) from events_current.geojson.", n);
				}
			}
		}

		// Build the similarity index (covers curated + AI events).
		m_Similarity.Build(m_Events.All());

		// App-wide AI facade (M50): Ask AI from anywhere.
		m_AIService.Init(&m_Regions, &m_Events, &m_People, &m_Cities, &m_Similarity);

		// Load coastlines so the globe has actual geography.
		if (!CoastlineLoader::LoadGeoJsonFile("assets/data/coastlines.geojson", m_Coastlines))
			HZ_WARN("HistoricalMapLayer: no coastlines loaded.");

		// M80: pre-triangulate each continent outline once so the globe can
		// fill land as shaded triangles (ear-clip is O(n^2) but the rings are
		// tiny — a few dozen points each).
		m_LandTris.clear();
		m_LandTris.reserve(m_Coastlines.size());
		for (const auto& coast : m_Coastlines)
		{
			std::vector<LatLon> tris;
			Triangulate::EarClip(coast.Points, tris);
			m_LandTris.push_back(std::move(tris));
		}

		// Load city hubs (historical, keyword-linked to events/civs).
		if (!CityLoader::LoadGeoJsonFile("assets/data/cities.geojson", m_Cities))
			HZ_WARN("HistoricalMapLayer: no cities loaded.");

		// M84: merge the present-day world-cities layer (capitals + metros).
		// Enriches historical entries with population/capital and adds the rest.
		{
			CityDatabase modern;
			if (CityLoader::LoadGeoJsonFile("assets/data/cities_modern.geojson", modern))
			{
				m_Cities.Add(modern.All());
				HZ_INFO("Cities: {} total after merging modern layer.", m_Cities.All().size());
			}
		}

		// M85: present-day country facts (geography / people / politics / economy).
		if (!CountryLoader::LoadGeoJsonFile("assets/data/countries.geojson", m_Countries))
			HZ_WARN("HistoricalMapLayer: no country facts loaded.");

		// M90: first-level admin divisions (provinces/states) for the mid-zoom tier.
		if (!AdminLoader::LoadGeoJsonFile("assets/data/admin1.geojson", m_Admin1))
			HZ_WARN("HistoricalMapLayer: no admin1 divisions loaded.");

		// Load tectonic plates.
		if (!PlateLoader::LoadGeoJsonFile("assets/data/plates.geojson", m_Plates))
			HZ_WARN("HistoricalMapLayer: no tectonic plates loaded.");

		// Data-content translations (M48): event/civ/city names + descriptions.
		DataLocalization::Load("assets/data/lang_zh.json");

		// Soundtrack (M43) + Notes (M44).
		m_Music = MusicPlayer::Create();
		m_Music->ScanFolder(kMusicFolder);
		m_NotesStore.Load(kNotesPath);
		LoadAnalyzeBracket();   // M138: the Analyze bracket remembers
		m_PendingCount = SearchIngest::PendingCount();   // M142

		// Self-provisioning (M65): whatever world data is missing downloads
		// itself in the background and hot-loads when ready — no scripts.
		if (!WorldDataBootstrap::EarthFileExists() ||
		    !WorldDataBootstrap::WorldFileExists())
		{
			m_Bootstrap.Start(
				[this]()   // terrain ready → hot-load the texture
				{
					auto tex = Hazel::Texture2D::Create("assets/textures/earth_terrain.jpg");
					if (tex && tex->GetWidth() > 1)
					{
						m_EarthTexture    = tex;
						m_WorldMapTexture = m_EarthTexture;
						HZ_INFO("Bootstrap: terrain hot-loaded.");
					}
				},
				[this]()   // world borders ready → hot-merge into the globe
				{
					RegionLoader::LoadGeoJsonFile("assets/data/regions_world.geojson",
						m_Regions, /*merge=*/true);
					HZ_INFO("Bootstrap: world layer hot-merged, {} polities total.",
						m_Regions.All().size());
					// Now that the polities exist, fill their descriptions.
					StartEnrichment();
				});
		}

		// Enrichment (M67): apply any cached descriptions and, if the world
		// layer is already present, start filling whatever's still missing.
		// (On first launch the world file doesn't exist yet; the bootstrap's
		// onWorldReady callback above kicks this off once borders land.)
		StartEnrichment();

		// Load historical persons + biographies.
		if (!PersonLoader::LoadGeoJsonFile("assets/data/persons.geojson", m_People))
			HZ_WARN("HistoricalMapLayer: no persons loaded.");

		// AI-generated people overlay (M73): merge if present, tagged FromAi.
		{
			std::error_code ec;
			if (std::filesystem::exists("assets/data/persons_ai.geojson", ec))
			{
				PersonDatabase tmp;
				if (PersonLoader::LoadGeoJsonFile("assets/data/persons_ai.geojson", tmp))
				{
					std::vector<HistoricalPerson> aip = tmp.All();
					for (auto& p : aip) p.FromAi = true;
					const int n = m_People.Append(aip);
					HZ_INFO("Loaded {} AI person(s) from persons_ai.geojson.", n);
				}
			}
		}

		// Info source: live Wikipedia REST API on Windows (WinHTTP, no
		// vendored TLS needed); offline stub elsewhere. Failures surface in
		// the UI as fetch errors, so no network = degraded, not broken.
#ifdef HZ_PLATFORM_WINDOWS
		m_Wiki = Hazel::CreateScope<HttpsWikipediaClient>();
#else
		m_Wiki = Hazel::CreateScope<StubWikipediaClient>();
#endif
		// AI briefing: offline synthesis over the live databases — briefings
		// now cover every civ and improve automatically as data grows.
		// (StubAIEventClient remains available for comparison/testing.)
		m_AI   = Hazel::CreateScope<LocalAIEventClient>(&m_Regions, &m_Events, &m_People);

		// Real-LLM Ask AI (M71): if a key is configured (env HM_AI_API_KEY or
		// assets/ai_config.json), Ask AI grounds an Anthropic answer on the
		// offline retrieval. No key → Ask AI stays fully offline.
		{
			AiConfig aicfg = LoadAiConfig();
			m_LlmAsk = Hazel::CreateScope<LlmAskClient>(aicfg);
			if (aicfg.Ok())
				HZ_INFO("Ask AI: LLM enabled (model {}).", aicfg.Model);
			else
			{
				HZ_INFO("Ask AI: no API key - using offline synthesis.");
				// M126: zero-config local AI. If an Ollama server is already
				// answering on this machine, adopt it as the DEFAULT provider
				// automatically and remember the choice - the user set it up
				// once (setup_local_ai.ps1), the app should just use it.
				m_LlmAsk->ListModelsAsync("http://127.0.0.1:11434",
					[this](LlmAskClient::ModelList r)
					{
						if (!r.Ok || r.Models.empty()) return;   // no local AI: stay offline
						AiConfig cfg = LoadAiConfig();
						if (cfg.Ok()) return;   // configured meanwhile - don't override
						cfg.UseLocal = true;
						if (cfg.LocalModel.empty()) cfg.LocalModel = r.Models.front();
						SaveAiConfig(cfg);
						ReloadAiClients();
						HZ_INFO("Local AI detected - '{}' adopted as the default model.",
							cfg.LocalModel);
					});
			}

			// M100: the live-search channel shares the same credentials — the LLM
			// key drives the AI channel, the optional Google key widens the Web
			// channel. Wikipedia needs neither, so Web always works.
			m_SearchHub = Hazel::CreateScope<SearchHub>(aicfg);

			// M103: article -> entities. Needs the LLM for salience only; every
			// coordinate and date it produces comes from Wikidata.
			m_Extractor = Hazel::CreateScope<EntityExtractor>(aicfg);

			// M106: the current-affairs analysis loop. Judgement from the LLM,
			// facts from Wikipedia/Wikidata, results into the ingest layer.
			m_Analysis = Hazel::CreateScope<EventAnalysis>(aicfg);

			// M107: the pure-data Web pipeline. No credentials involved — it
			// only exists in this block for tidiness alongside its siblings.
			m_WebGraph = Hazel::CreateScope<WebEntityGraph>();
			// Default the Analysis tab to whichever pipeline can actually run.
			m_AnalysisSource = aicfg.Ok() ? m_AnalysisSource : 0;
		}

		// M100: merge previously-ingested search results. These live in their own
		// files, so a bad scrape can be reverted by deleting the ingest layer
		// without ever touching the curated datasets. Loaded LAST so curated
		// records always win a name collision.
		m_IngestCount = SearchIngest::Count();
		if (m_IngestCount > 0)
			SearchIngest::LoadAll(m_Cities, m_Events, m_People);

		// Frame the entire world. World quad spans 360x180; with a 2:1 aspect
		// controller, a zoom of 90 (= half-height in world units) shows
		// y ∈ [-90,90] and x ∈ [-180,180].
		m_CameraController.SetZoomLevel(100.0f);

		// Globe camera initial viewport — refined by OnWindowResize.
		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		m_OrbitCamera.SetViewport((float)win.GetWidth(), (float)win.GetHeight());
		m_OrbitCamera.SetDistance(220.0f);
		m_OrbitCamera.SetPitch(-15.0f);
		m_OrbitCamera.SetYaw(0.0f);

		// Restore last session, if any. Has to happen after the database
		// is loaded so we can look up the saved civ name.
		SessionState saved;
		if (LoadSession(kSessionPath, saved))
		{
			m_Year       = saved.Year;
			m_Playing    = saved.Playing;
			m_Loop       = saved.Loop;
			m_PlaySpeed  = saved.PlaySpeed;
			m_ShowOverlays = saved.ShowOverlays;
			m_CameraController.SetZoomLevel(saved.CameraZoom);
			// (Camera X/Y restored via OrthographicCamera::SetPosition isn't
			// directly exposed by all Hazel versions; the controller's
			// internal position state will resync as soon as the user pans.
			// We at least restore zoom, which is the most user-noticeable.)
			if (!saved.SelectedCivName.empty())
			{
				for (const auto& c : m_Regions.All())
				{
					if (c.Name == saved.SelectedCivName)
					{
						if (const auto* s = c.SnapshotAt(m_Year))
							m_Selected = LookupResult{ c, *s };
						break;
					}
				}
			}
			m_ProfileName    = saved.ProfileName;
			m_Favorites      = saved.Favorites;
			m_ShowLoginModal = m_ProfileName.empty();
			SetLanguage(saved.LanguageIdx == 1 ? Language::Chinese : Language::English);
			m_AnchorWindows = saved.AnchorWindows;
			m_AutoEnrich    = saved.AutoEnrich;
			m_SearchAutoSave = saved.SearchAutoSave;   // M105: sticky Save-to-disk
			ApplyDisplayMode(saved.DisplayMode);
			HZ_INFO("Session restored from {}", kSessionPath);
		}
	}

	void HistoricalMapLayer::OnDetach()
	{
		HZ_PROFILE_FUNCTION();

		// If the app is closed during the loading frame (before LazyInit ran),
		// nothing was loaded and no threads were started — skip teardown so we
		// don't overwrite the saved session with default values.
		if (!m_Initialized)
			return;

		// Persist session so the next run lands where we left off.
		SessionState s;
		s.Year         = m_Year;
		s.Playing      = m_Playing;
		s.Loop         = m_Loop;
		s.PlaySpeed    = m_PlaySpeed;
		s.ShowOverlays = m_ShowOverlays;
		s.CameraZoom   = 100.0f;   // controller zoom isn't always queryable; conservative default
		s.SelectedCivName = m_Selected.has_value() ? m_Selected->Civ.Name : std::string{};
		s.ProfileName     = m_ProfileName;
		s.Favorites       = m_Favorites;
		s.LanguageIdx     = (GetLanguage() == Language::Chinese) ? 1 : 0;
		s.AnchorWindows   = m_AnchorWindows;
		s.AutoEnrich      = m_AutoEnrich;
		s.DisplayMode     = m_DisplayMode;
		s.SearchAutoSave  = m_SearchAutoSave;   // M105: sticky Save-to-disk
		SaveSession(kSessionPath, s);

		// Bump the token so any worker that hasn't dispatched its main-thread
		// callback yet will no-op when it does. NOTE: not a hard guarantee —
		// a lambda capturing `this` could still race with layer destruction.
		// Hazel's layer-stack lifecycle (OnDetach called only at app
		// shutdown, after the main-thread queue is drained) makes this safe
		// in practice.
		CancelFetch();
		CancelAIBriefing();

		m_NotesStore.Save(kNotesPath);
		SaveAnalyzeBracket();   // M138: the bracket survives the restart
		if (m_Music) m_Music->Stop();
		// Abort any in-flight HTTP and join the download threads cleanly. The
		// abort makes join near-instant even mid-request, so Exit doesn't freeze.
		m_Enrichment.Stop();
		m_Bootstrap.Stop();
		StopCurrentEvents();
		StopTidyUp();   // M142
		if (m_LlmAsk) m_LlmAsk->Stop();
		if (m_SearchHub) m_SearchHub->Stop();   // M100: abort any in-flight query
		if (m_Extractor) m_Extractor->Stop();   // M103: abort extraction
		if (m_Analysis)  m_Analysis->Stop();    // M106: abort analysis
		if (m_WebGraph)  m_WebGraph->Stop();    // M107: abort web pipeline

		// M130: reap the viz-grounding worker.
		m_VizCancel.store(true);
		HttpAbort(&m_VizHttp);
		if (m_VizThread.joinable()) m_VizThread.join();

		// M139: reap the history writer (SaveAnalyzeBracket above spawned it).
		if (m_HistThread.joinable()) m_HistThread.join();
	}

	void HistoricalMapLayer::OnUpdate(Hazel::Timestep ts)
	{
		HZ_PROFILE_FUNCTION();

		// Deferred init (M69): paint a loading frame first, then load on the next
		// frame. Until then, clear to the loading screen's dark ground (never
		// white / never the old parchment) and let OnImGuiRender draw the splash.
		if (!m_Initialized)
		{
			Hazel::Renderer2D::ResetStats();
			Hazel::RenderCommand::SetClearColor(glm::vec4{ 0.039f, 0.071f, 0.106f, 1.0f });
			Hazel::RenderCommand::Clear();
			// Let a couple of clean frames present first (the very first ImGui
			// frame can have incomplete layout), then do the heavy load.
			if (++m_PrimeFrames >= 3)
			{
				LazyInit();            // heavy asset/data load (blocks this frame)
				m_Initialized = true;
			}
			return;
		}

		m_CameraController.OnUpdate(ts);
		m_Time += (float)ts;

		if (m_Music) m_Music->Update();   // auto-advance at end of track

		// Globe input: right-drag = orbit, wheel = zoom, idle = drift.
		if (m_GlobeMode)
		{
			const float mx = Hazel::Input::GetMouseX();
			const float my = Hazel::Input::GetMouseY();
			const bool  rmb = Hazel::Input::IsMouseButtonPressed(Hazel::Mouse::ButtonRight);
			const bool  uiCaptured = ImGui::GetIO().WantCaptureMouse;

			if (rmb && !uiCaptured)
			{
				if (m_GlobeDragging)
				{
					const float dx = mx - m_LastMouseX;
					const float dy = my - m_LastMouseY;
					// Negative dx → yaw the other way so dragging right
					// pulls the globe right (natural feel).
					m_OrbitCamera.OrbitBy(-dx * 0.4f, dy * 0.4f);
					m_OrbitCamera.CancelTarget();
					m_IdleSeconds = 0.0f;
				}
				m_GlobeDragging = true;
			}
			else
			{
				m_GlobeDragging = false;
			}
			m_LastMouseX = mx;
			m_LastMouseY = my;

			m_OrbitCamera.OnUpdate(ts);

			// Idle drift — slow yaw when nothing's happening.
			const bool active = rmb || uiCaptured || m_OrbitCamera.HasTarget() || m_Playing;
			m_IdleSeconds = active ? 0.0f : m_IdleSeconds + (float)ts;
			if (m_AutoRotate && !m_OrbitCamera.HasTarget() && m_IdleSeconds > 3.0f && !m_Playing)
				m_OrbitCamera.OrbitBy(3.0f * (float)ts, 0.0f);  // 3°/sec
		}

		// Playback: advance the year using a fractional accumulator so
		// playback is smooth at any framerate, then commit integer steps.
		if (m_Playing)
		{
			m_FractionalYear += (float)ts * m_PlaySpeed;
			const int whole = (int)m_FractionalYear;
			if (whole != 0)
			{
				m_FractionalYear -= (float)whole;
				m_Year += whole;
				if (m_Year > m_YearMax)
				{
					if (m_Loop) m_Year = m_YearMin + (m_Year - m_YearMax - 1);
					else { m_Year = m_YearMax; m_Playing = false; }
				}
				else if (m_Year < m_YearMin)
				{
					// Negative-speed support (future): clamp/loop the other way.
					if (m_Loop) m_Year = m_YearMax - (m_YearMin - m_Year - 1);
					else { m_Year = m_YearMin; m_Playing = false; }
				}
			}
		}

		Hazel::Renderer2D::ResetStats();
		Hazel::RenderCommand::SetClearColor(m_GlobeMode
			? glm::vec4{ 0.015f, 0.020f, 0.045f, 1.0f }    // deep space
			: glm::vec4{ 0.08f, 0.10f, 0.13f, 1.0f });
		Hazel::RenderCommand::Clear();

		if (m_GlobeMode)
		{
			// Perspective scene with the orbit camera.
			Hazel::Renderer2D::BeginScene(m_OrbitCamera.GetCamera(),
			                              m_OrbitCamera.GetTransform());
			RenderGlobe();
			Hazel::Renderer2D::EndScene();
			return;
		}

		Hazel::Renderer2D::BeginScene(m_CameraController.GetCamera());

		// 1. The map itself: one big textured quad at the origin.
		{
			glm::vec3 pos  = { 0.0f, 0.0f, 0.0f };
			glm::vec2 size = { MapProjection::MapWidth, MapProjection::MapHeight };
			if (m_WorldMapTexture)
				Hazel::Renderer2D::DrawQuad(pos, size, m_WorldMapTexture);
			else
				Hazel::Renderer2D::DrawQuad(pos, size, glm::vec4{ 0.15f, 0.20f, 0.30f, 1.0f });
		}

		// 1a. Coastlines on the flat map.
		{
			constexpr float kCoastZ = 0.003f;
			const glm::vec4 kCoastCol{ 0.85f, 0.92f, 1.0f, 0.55f };
			for (const auto& coast : m_Coastlines)
			{
				const auto& p = coast.Points;
				for (size_t i = 1; i < p.size(); ++i)
				{
					glm::vec3 a{ p[i - 1].Longitude, p[i - 1].Latitude, kCoastZ };
					glm::vec3 b{ p[i].Longitude,     p[i].Latitude,     kCoastZ };
					Hazel::Renderer2D::DrawLine(a, b, kCoastCol);
				}
			}
		}

		// 1a-ii. Tectonic plates on the flat map (current + drift ghost).
		if (m_ShowPlates)
		{
			constexpr float kPlateZ = 0.004f;
			const bool drift = m_DriftMa > 0.5f;
			for (const auto& plate : m_Plates)
			{
				const glm::vec3 pc = ColorForCiv(plate.Name);
				const size_t n = plate.Ring.size();
				auto drawRing = [&](bool rewound, const glm::vec4& col)
				{
					for (size_t i = 0; i < n; ++i)
					{
						LatLon a = plate.Ring[i];
						LatLon b = plate.Ring[(i + 1) % n];
						if (rewound) { a = plate.RewindPoint(a, m_DriftMa); b = plate.RewindPoint(b, m_DriftMa); }
						// Skip segments that wrap the antimeridian on the flat map.
						if (std::fabs(a.Longitude - b.Longitude) > 180.0f) continue;
						glm::vec3 p0{ a.Longitude, a.Latitude, kPlateZ };
						glm::vec3 p1{ b.Longitude, b.Latitude, kPlateZ };
						Hazel::Renderer2D::DrawLine(p0, p1, col);
					}
				};
				if (drift) drawRing(true, { pc.r, pc.g, pc.b, 0.40f });
				drawRing(false, { pc.r, pc.g, pc.b, 0.90f });
			}
		}

		// 1b. Globe polish — graticule + reference circles.
		//     Drawn just above the map texture, just below polygon overlays.
		{
			constexpr float kGridZ      = 0.005f;
			constexpr float kEquatorZ   = 0.007f;
			const glm::vec4 kGridCol    { 1.0f, 1.0f, 1.0f, 0.10f };  // faint meridians/parallels
			const glm::vec4 kEquatorCol { 1.0f, 0.95f, 0.6f, 0.55f };  // equator + prime meridian
			const glm::vec4 kTropicCol  { 0.7f, 0.9f, 1.0f, 0.35f };   // Tropics
			const glm::vec4 kPolarCol   { 0.6f, 0.8f, 1.0f, 0.30f };   // Arctic / Antarctic circles

			// Meridians every 30° (lon = -180, -150, ..., 180).
			// NOTE: this Hazel build's DrawLine takes the second point by
			// non-const reference, so brace-initialised temporaries don't
			// bind. Use named glm::vec3 lvalues throughout.
			for (int lon = -180; lon <= 180; lon += 30)
			{
				const float x = (float)lon;
				const bool isPrime = (lon == 0);
				const glm::vec4 col = isPrime ? kEquatorCol : kGridCol;
				const float z       = isPrime ? kEquatorZ  : kGridZ;
				glm::vec3 a{ x, -90.0f, z };
				glm::vec3 b{ x,  90.0f, z };
				Hazel::Renderer2D::DrawLine(a, b, col);
			}
			// Parallels every 30° (lat = -90, -60, ..., 90).
			for (int lat = -90; lat <= 90; lat += 30)
			{
				const float y = (float)lat;
				const bool isEquator = (lat == 0);
				const glm::vec4 col = isEquator ? kEquatorCol : kGridCol;
				const float z       = isEquator ? kEquatorZ  : kGridZ;
				glm::vec3 a{ -180.0f, y, z };
				glm::vec3 b{  180.0f, y, z };
				Hazel::Renderer2D::DrawLine(a, b, col);
			}
			// Tropic of Cancer + Capricorn (~23.44°).
			for (float y : { 23.44f, -23.44f })
			{
				glm::vec3 a{ -180.0f, y, kGridZ };
				glm::vec3 b{  180.0f, y, kGridZ };
				Hazel::Renderer2D::DrawLine(a, b, kTropicCol);
			}
			// Arctic + Antarctic circles (~66.56°).
			for (float y : { 66.56f, -66.56f })
			{
				glm::vec3 a{ -180.0f, y, kGridZ };
				glm::vec3 b{  180.0f, y, kGridZ };
				Hazel::Renderer2D::DrawLine(a, b, kPolarCol);
			}
		}

		// 2. Time-filtered overlays for regions active at m_Year.
		//    Translucent bbox fill (fast, no triangulation) +
		//    proper polygon outline via Renderer2D::DrawLine.
		if (m_ShowOverlays)
		{
			constexpr float kFillZ    = 0.01f;
			constexpr float kOutlineZ = 0.02f;

			// Selection pulse: outline alpha modulated for the selected civ.
			const float pulse = 0.5f + 0.5f * std::sin(m_Time * 3.5f);

			const auto activeList = m_Regions.ActiveAt(m_Year);
			const bool dense = activeList.size() > 30;   // country-level world (M63)
			for (const auto& active : activeList)
			{
				const Civilization&   civ  = *active.Civ;
				const RegionSnapshot& snap = *active.Snap;

				const bool isSelected = m_Selected.has_value() &&
				                        m_Selected->Civ.Name == civ.Name;

				// Per-civ colour (M11) — stable hash from civ name.
				const glm::vec3 civColor = ColorForCiv(civ.Name);
				const float outlineAlpha = isSelected ? (0.6f + 0.4f * pulse) : 1.0f;
				const float fillAlpha    = isSelected ? 0.35f : 0.20f;
				const glm::vec4 fillCol   { civColor, fillAlpha };
				const glm::vec4 outlineCol{ civColor, outlineAlpha };

				// Solid fill from the cached ear-clip triangulation — empires
				// render as true tinted regions, not bbox rectangles.
				// (Outline-only in dense country-level mode, M63.)
				if (!dense || isSelected)
				for (size_t i = 0; i + 2 < snap.Triangles.size(); i += 3)
				{
					const LatLon& ta = snap.Triangles[i];
					const LatLon& tb = snap.Triangles[i + 1];
					const LatLon& tc = snap.Triangles[i + 2];
					Hazel::Renderer2D::DrawTriangle(
						{ ta.Longitude, ta.Latitude, kFillZ },
						{ tb.Longitude, tb.Latitude, kFillZ },
						{ tc.Longitude, tc.Latitude, kFillZ },
						fillCol);
				}

				// Outline every ring (Polygon = 1 ring, MultiPolygon = many).
				for (const auto& ring : snap.Rings)
				{
					const size_t n = ring.size();
					for (size_t i = 0; i < n; ++i)
					{
						const LatLon& a = ring[i];
						const LatLon& b = ring[(i + 1) % n];
						glm::vec3 p0{ a.Longitude, a.Latitude, kOutlineZ };
						glm::vec3 p1{ b.Longitude, b.Latitude, kOutlineZ };
						Hazel::Renderer2D::DrawLine(p0, p1, outlineCol);
					}
				}
			}
		}

		// 3. Last-click marker.
		if (m_HasLastClick)
		{
			glm::vec2 p = MapProjection::LatLonToWorld(m_LastClickLatLon);
			Hazel::Renderer2D::DrawQuad({ p.x, p.y, 0.05f }, { 2.0f, 2.0f }, glm::vec4{ 1.0f, 0.2f, 0.2f, 1.0f });
		}

		Hazel::Renderer2D::EndScene();
	}

	void HistoricalMapLayer::OnImGuiRender()
	{
		// Deferred init (M69): before the databases are loaded, draw ONLY the
		// loading splash — none of the panels below touch valid data yet.
		if (!m_Initialized)
		{
			DrawLoadingOverlay();
			return;
		}

		// M139/M140: no window may leave the app (borderless fullscreen has
		// no OS decorations to rescue an off-screen window with). The clamp
		// runs at the START of the frame — before any window is submitted —
		// so the correction and the drawing agree within the same frame.
		// (M140: it used to run at the END, after everything had already
		// been drawn at the old position; that one-frame mismatch fought
		// ImGui's own drag logic and flickered for several frames when a
		// drag ended at an edge.) While the user is actively dragging a
		// window (g.MovingWindow) we stay out of the way entirely and only
		// pull the window back once the mouse releases.
		{
			ImGuiContext& g = *ImGui::GetCurrentContext();
			if (g.MovingWindow == nullptr)
			{
				const ImGuiViewport* vp = ImGui::GetMainViewport();
				for (ImGuiWindow* w : g.Windows)
				{
					if (!w->WasActive || w->Hidden) continue;
					if (w->Flags & (ImGuiWindowFlags_ChildWindow |
					                ImGuiWindowFlags_Tooltip |
					                ImGuiWindowFlags_Popup)) continue;
					float maxX = vp->Pos.x + vp->Size.x - w->Size.x;
					float maxY = vp->Pos.y + vp->Size.y - w->Size.y;
					if (maxX < vp->Pos.x) maxX = vp->Pos.x;   // wider than the app
					if (maxY < vp->Pos.y) maxY = vp->Pos.y;
					const float nx = glm::clamp(w->Pos.x, vp->Pos.x, maxX);
					const float ny = glm::clamp(w->Pos.y, vp->Pos.y, maxY);
					if (nx != w->Pos.x || ny != w->Pos.y)
						ImGui::SetWindowPos(w, ImVec2(nx, ny), ImGuiCond_Always);
				}
			}
		}

		// LOD label tiers (globe): continents/oceans (far) → countries → cities.
		if (m_GlobeMode)
			DrawGeoLabels();
		// Resident modern-country labels (teal) BELOW the warm city labels.
		if (m_GlobeMode && m_ShowCountryLabels)
			DrawCountryLabels();
		// Province/state labels (mid-zoom tier, between countries and cities).
		if (m_GlobeMode && m_ShowAdminLabels)
			DrawAdminLabels();
		// City name labels floating on the globe (projected world→screen).
		if (m_GlobeMode && m_ShowCityLabels)
			DrawGlobeLabels();

		// HUD overlay: borderless window pinned to top-center showing the
		// current year in big text plus the count of active civs. Drawn
		// before the main panel so it sits underneath if they overlap.
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImVec2 hudPos = ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + 20.0f);
			ImGui::SetNextWindowPos(hudPos, ImGuiCond_Always, ImVec2(0.5f, 0.0f));
			ImGui::SetNextWindowBgAlpha(0.55f);
			const ImGuiWindowFlags hudFlags =
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
			if (ImGui::Begin("##HUD", nullptr, hudFlags))
			{
				const auto activeCount = m_Regions.ActiveAt(m_Year).size();
				const float scale = 2.2f;
				ImGui::SetWindowFontScale(scale);
				ImGui::Text("%s", FormatYear(m_Year).c_str());
				ImGui::SetWindowFontScale(1.0f);
				ImGui::Text(T("%zu civilization(s) active"), activeCount);
			}
			ImGui::End();
		}

		// Window placement (M51/M54).
		// Anchored (default): the info windows dock to fixed slots along the
		// right side, so they always stay inside the app and never overlap.
		// Unanchored: they cascade from the last globe-click point.
		// Slots: 0 Information, 1 City, 2 Biography, 3 Event.
		auto placeAtClick = [&](int slot)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			if (m_AnchorWindows)
			{
				// M129: the anchor is an INITIAL tidy layout, not a cage —
				// FirstUseEver lets the user move and resize every info window
				// freely afterwards (the old Cond_Always re-imposed the slot
				// every frame, so nothing could be resized). Defaults are also
				// wider/taller so the text fits without immediate scrolling.
				const float W = vp->Size.x, H = vp->Size.y;
				float x = W - 450.0f, y = 50.0f, h = H * 0.46f;
				switch (slot)
				{
					case 0: break;                                                  // Information: right-top
					case 3: y = 54.0f + H * 0.46f; h = H * 0.26f;            break; // Event: below it
					case 1: y = 58.0f + H * 0.72f; h = H - y - 14.0f;        break; // City: bottom
					case 2: x = W - 900.0f; h = H * 0.60f;                   break; // Biography: 2nd column
				}
				if (x < 8.0f) x = 8.0f;
				if (h < 140.0f) h = 140.0f;
				ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + x, vp->Pos.y + y), ImGuiCond_FirstUseEver);
				ImGui::SetNextWindowSize(ImVec2(440.0f, h), ImGuiCond_FirstUseEver);
				return;
			}
			if (!m_PlaceAtClick) return;
			float x = vp->Pos.x + m_ClickScreenX + 26.0f + 30.0f * (float)slot;
			float y = vp->Pos.y + m_ClickScreenY + 10.0f + 30.0f * (float)slot;
			x = std::min(x, vp->Pos.x + vp->Size.x - 380.0f);
			y = std::min(y, vp->Pos.y + vp->Size.y - 340.0f);
			if (x < vp->Pos.x) x = vp->Pos.x;
			if (y < vp->Pos.y) y = vp->Pos.y;
			ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
		};

		// ============================================================
		//  Login modal — shown on first launch until the user picks a name.
		// ============================================================
		if (m_ShowLoginModal)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f,
			                                vp->Pos.y + vp->Size.y * 0.5f),
			                        ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(380.0f, 0.0f), ImGuiCond_Always);
			ImGui::Begin(T("Welcome to HistoricalMapApp"), nullptr,
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
				ImGuiWindowFlags_NoMove   | ImGuiWindowFlags_AlwaysAutoResize);
			ImGui::TextWrapped(T("An interactive 3D history globe."));
			ImGui::TextDisabled(T("Created by Xuhao Chao & JiaKang Zhang"));
			ImGui::Spacing();
			ImGui::TextWrapped(T("Pick a name to begin — it's used only to save your"));
			ImGui::TextWrapped(T("favourites and comparisons locally."));
			ImGui::Spacing();

			static char nameBuf[64] = {};
			ImGui::PushItemWidth(-1.0f);
			ImGui::InputTextWithHint("##name", "your name", nameBuf, sizeof(nameBuf));
			ImGui::PopItemWidth();
			if (ImGui::Button(T("Enter")) && nameBuf[0] != '\0')
			{
				m_ProfileName    = nameBuf;
				m_ShowLoginModal = false;
			}
			ImGui::SameLine();
			if (ImGui::Button(T("Skip")))
			{
				m_ProfileName    = "Guest";
				m_ShowLoginModal = false;
			}
			ImGui::End();
		}

		// ============================================================
		//  Bootstrap progress (M65) — top-left overlay while world data
		//  downloads itself on first launch.
		// ============================================================
		if (m_Bootstrap.IsRunning() || m_Enrichment.IsRunning())
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + 12.0f, vp->Pos.y + 12.0f),
				ImGuiCond_Always);
			ImGui::SetNextWindowBgAlpha(0.65f);
			const ImGuiWindowFlags bsFlags =
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
			if (ImGui::Begin("##bootstrap", nullptr, bsFlags))
			{
				if (m_Bootstrap.IsRunning())
				{
					ImGui::TextUnformatted(T("Preparing world data..."));
					const int total = m_Bootstrap.Total();
					if (total > 0)
					{
						char lbl[48];
						std::snprintf(lbl, sizeof(lbl), "%d / %d", m_Bootstrap.Done(), total);
						ImGui::ProgressBar((float)m_Bootstrap.Done() / (float)total,
							ImVec2(230.0f, 0.0f), lbl);
					}
					const std::string msg = m_Bootstrap.Message();
					if (!msg.empty())
						ImGui::TextDisabled("%s", msg.c_str());
				}
				if (m_Enrichment.IsRunning())
				{
					if (m_Bootstrap.IsRunning()) ImGui::Separator();
					ImGui::TextUnformatted(T("Enriching civilizations..."));
					// Cumulative completeness (persists across restarts) — not a
					// per-session counter, so it visibly keeps climbing.
					const RegionDatabase::Stats es = m_Regions.ComputeStats();
					const int processed = es.WithSummary + es.AttemptedEmpty;
					if (es.Total > 0)
					{
						char lbl[48];
						std::snprintf(lbl, sizeof(lbl), "%d / %d", processed, es.Total);
						ImGui::ProgressBar((float)processed / (float)es.Total,
							ImVec2(230.0f, 0.0f), lbl);
					}
					const std::string msg = m_Enrichment.Message();
					if (!msg.empty())
						ImGui::TextDisabled("%s", msg.c_str());
				}
			}
			ImGui::End();
		}

		// ============================================================
		//  Menu launcher — small button pinned to the bottom-right corner.
		// ============================================================
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(
				ImVec2(vp->Pos.x + vp->Size.x - 16.0f, vp->Pos.y + vp->Size.y - 16.0f),
				ImGuiCond_Always, ImVec2(1.0f, 1.0f));
			ImGui::SetNextWindowBgAlpha(0.45f);
			const ImGuiWindowFlags flags =
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
			if (ImGui::Begin("##menuLauncher", nullptr, flags))
			{
				if (ImGui::Button(T("Menu")))
					m_ShowGameMenu = !m_ShowGameMenu;
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("ESC");
			}
			ImGui::End();
		}

		// ============================================================
		//  Game Menu (M42) — ESC-toggled, WoW-style. Settings + About +
		//  session actions, centered on screen.
		// ============================================================
		if (m_ShowGameMenu)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(
				ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
				ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(320.0f, 0.0f), ImGuiCond_Always);
			ImGui::Begin(T("Game Menu"), &m_ShowGameMenu,
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
				ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize);

			if (m_MenuPage == MenuPage::Root)
			{
				// --- Root: buttons only, WoW-style. Click into details. ---
				if (ImGui::Button(T("Return to Game"), ImVec2(-1.0f, 0.0f)))
					m_ShowGameMenu = false;
				ImGui::Separator();
				if (ImGui::Button(T("Settings"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				if (ImGui::Button(T("Soundtrack"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Soundtrack;
				if (ImGui::Button(T("Credits"), ImVec2(-1.0f, 0.0f)))
				{
					m_ShowCredits   = true;
					m_CreditsScroll = 0.0f;
					m_ShowGameMenu  = false;   // credits take the stage
				}
				ImGui::Separator();
				if (ImGui::Button(T("Sign out"), ImVec2(-1.0f, 0.0f)))
				{
					m_ProfileName.clear();
					m_ShowLoginModal = true;
					m_ShowGameMenu   = false;
				}
				if (ImGui::Button(T("Exit Game"), ImVec2(-1.0f, 0.0f)))
					Hazel::Application::Get().Close();
			}
			else if (m_MenuPage == MenuPage::Settings)
			{
				// Category list — each opens its own sub-page.
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Root;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Settings"));
				if (ImGui::Button(T("Language"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::SettingsLanguage;
				if (ImGui::Button(T("Display"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::SettingsDisplay;
				if (ImGui::Button(T("Civilization data"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::SettingsData;
				if (ImGui::Button(T("AI (Ask AI)"), ImVec2(-1.0f, 0.0f)))
					OpenAiSettings();
			}
			else if (m_MenuPage == MenuPage::SettingsLanguage)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Language"));
				int lang = (GetLanguage() == Language::Chinese) ? 1 : 0;
				const char* kLangs[] = { "English", "\xE4\xB8\xAD\xE6\x96\x87" };   // "中文"
				ImGui::PushItemWidth(-1.0f);
				if (ImGui::Combo("##uilang", &lang, kLangs, 2))
					SetLanguage(lang == 1 ? Language::Chinese : Language::English);
				ImGui::PopItemWidth();
			}
			else if (m_MenuPage == MenuPage::SettingsDisplay)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Display"));

				ImGui::TextUnformatted(T("Window mode"));
				const char* kModes[] = {
					T("Borderless fullscreen"), T("Maximized (with title bar)"), T("Windowed")
				};
				int mode = m_DisplayMode;
				ImGui::PushItemWidth(-1.0f);
				if (ImGui::Combo("##dispmode", &mode, kModes, 3))
					ApplyDisplayMode(mode);
				ImGui::PopItemWidth();

				ImGui::Separator();
				ImGui::Checkbox(T("Anchor windows"), &m_AnchorWindows);
				ImGui::TextDisabled("%s", T("Windows dock to fixed positions on screen."));
			}
			else if (m_MenuPage == MenuPage::SettingsData)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Civilization data"));

				const RegionDatabase::Stats dst = m_Regions.ComputeStats();
				{
					const int processed = dst.WithSummary + dst.AttemptedEmpty;
					const float frac = dst.Total > 0
						? (float)processed / (float)dst.Total : 0.0f;
					char lbl[64];
					std::snprintf(lbl, sizeof(lbl), "%d / %d (%.0f%%)",
						processed, dst.Total, frac * 100.0f);
					ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f), lbl);
					ImGui::TextDisabled(T("With summary: %d   No article: %d   Pending: %d"),
						dst.WithSummary, dst.AttemptedEmpty, dst.Remaining);
				}

				if (ImGui::Checkbox(T("Auto-update from Wikipedia"), &m_AutoEnrich))
				{
					if (m_AutoEnrich)      StartEnrichment();      // just enabled → begin
					else                   m_Enrichment.RequestStop();
				}
				ImGui::TextDisabled("%s",
					T("Off = cached data only (no network, avoids rate limits)."));

				if (m_Enrichment.IsRunning())
				{
					if (ImGui::Button(T("Stop update"), ImVec2(-1.0f, 0.0f)))
						m_Enrichment.RequestStop();
				}
				else if (dst.Remaining > 0)
				{
					if (ImGui::Button(T("Update now"), ImVec2(-1.0f, 0.0f)))
						StartEnrichment(/*force=*/true);
				}
				else
					ImGui::TextDisabled("%s", T("All available data fetched."));

				// M142: the pending queue + the AI tidy pass. Everything
				// acquired that couldn't be classified/placed yet waits
				// here; one click grounds + classifies + promotes it into
				// the four category files.
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Element classification"));
				ImGui::Text(T("pending: %d"), m_PendingCount);
				ImGui::SameLine();
				if (m_TidyState == FetchState::Loading)
				{
					ImGui::TextDisabled("%s", T("tidying..."));
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Stop##tidy")))
					{
						StopTidyUp();
						m_TidyState = FetchState::Idle;
					}
				}
				else if (m_PendingCount > 0)
				{
					if (ImGui::SmallButton(T("Tidy up (AI)")))
						RunTidyUp();
				}
				if (!m_TidyMsg.empty() && m_TidyState != FetchState::Loading)
					ImGui::TextDisabled("%s", m_TidyMsg.c_str());
			}
			else if (m_MenuPage == MenuPage::SettingsAI)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("AI (Ask AI)"));

				// M121: local model first — it changes what the rest of the
				// page needs (no key, no cloud provider).
				ImGui::Checkbox(T("Use local model (Ollama / LM Studio)"), &m_AiUseLocal);
				if (m_AiUseLocal)
				{
					ImGui::PushItemWidth(-1.0f);
					ImGui::TextUnformatted(T("Local endpoint"));
					ImGui::InputText("##ailocalep", m_AiLocalEndpointBuf, sizeof(m_AiLocalEndpointBuf));
					ImGui::TextUnformatted(T("Local model"));
					ImGui::InputText("##ailocalmodel", m_AiLocalModelBuf, sizeof(m_AiLocalModelBuf));
					ImGui::PopItemWidth();

					if (ImGui::Button(T("Refresh model list"), ImVec2(-1.0f, 0.0f)))
						FetchLocalModels();
					if (m_LocalModelsState == FetchState::Loading)
						ImGui::TextDisabled("%s", T("Thinking..."));
					else if (m_LocalModelsState == FetchState::Failed)
						ImGui::TextColored(ImVec4(0.90f, 0.52f, 0.40f, 1.0f), "%s",
							m_LocalModelsMsg.c_str());
					else if (!m_LocalModelList.empty())
					{
						// Click a model to select it — switching models is one click.
						ImGui::TextDisabled("%s", T("Installed models (click to select):"));
						for (int i = 0; i < (int)m_LocalModelList.size(); ++i)
						{
							const bool sel = m_LocalModelList[i] == m_AiLocalModelBuf;
							const std::string lbl = "  " + m_LocalModelList[i] + "##lm" + std::to_string(i);
							if (ImGui::Selectable(lbl.c_str(), sel))
								std::snprintf(m_AiLocalModelBuf, sizeof(m_AiLocalModelBuf),
									"%s", m_LocalModelList[i].c_str());
						}
					}
					// M126: the install feature shows only while it is needed -
					// once the local server answers with models, it disappears
					// and a ready-status takes its place.
					if (!m_LocalModelList.empty())
					{
						ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.42f, 1.0f),
							T("Ask AI ready - %zu model(s) installed."),
							m_LocalModelList.size());
						ImGui::TextDisabled("%s", T("More models: see tools/AI models/README.md"));
					}
					else
					{
						// M125: full provisioning in one click - downloads the
						// installer if needed, silent-installs INTO tools/AI
						// models, starts the service, pulls the default model,
						// and makes it the app default. Idempotent.
						if (ImGui::Button(T("One-click install / repair local AI"), ImVec2(-1.0f, 0.0f)))
							RunLocalAiSetup();
						ImGui::TextDisabled("%s", T("Runs tools/setup_local_ai.ps1 in a console window."));
						ImGui::TextDisabled("%s", T("No key needed. Everything stays on this machine."));
					}
					ImGui::Separator();
				}
				else
				{
					ImGui::TextUnformatted(T("Provider"));
					const char* kProviders[] = { "Anthropic", "OpenAI", T("OpenAI-compatible") };
					ImGui::PushItemWidth(-1.0f);
					ImGui::Combo("##aiprovider", &m_AiProviderIdx, kProviders, 3);

					ImGui::TextUnformatted(T("API key"));
					ImGui::InputText("##aikey", m_AiKeyBuf, sizeof(m_AiKeyBuf),
						ImGuiInputTextFlags_Password);
					ImGui::TextUnformatted(T("Model"));
					ImGui::InputText("##aimodel", m_AiModelBuf, sizeof(m_AiModelBuf));
					if (m_AiProviderIdx == 2)
					{
						ImGui::TextUnformatted(T("Base URL (full chat/completions endpoint)"));
						ImGui::InputText("##aibase", m_AiBaseUrlBuf, sizeof(m_AiBaseUrlBuf));
					}
					ImGui::PopItemWidth();
				}

				if (ImGui::Button(T("Save"), ImVec2(-1.0f, 0.0f)))
					SaveAiSettings();
				if (ImGui::Button(T("Test connection"), ImVec2(-1.0f, 0.0f)))
					TestAiConnection();

				switch (m_AiTestState)
				{
					case FetchState::Loading:
						ImGui::TextDisabled("%s", T("Thinking...")); break;
					case FetchState::Loaded:
						ImGui::TextColored(ImVec4(0.40f, 0.78f, 0.42f, 1.0f), "%s", T("Connected.")); break;
					case FetchState::Failed:
						ImGui::TextColored(ImVec4(0.90f, 0.52f, 0.40f, 1.0f), "%s",
							m_AiTestMsg.empty() ? T("Failed.") : m_AiTestMsg.c_str()); break;
					default: break;
				}

				ImGui::Separator();
				if (AiKeyFromEnv())
					ImGui::TextDisabled("%s", T("HM_AI_API_KEY env var is set; it overrides this."));
				ImGui::TextDisabled("%s", T("Saved to assets/ai_config.json (gitignored). No key = offline."));

				// Current events (M74) — fetch today's world events onto the globe.
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Current events (from Wikipedia)"));
				if (m_LlmAsk && m_LlmAsk->Configured())
				{
					if (ImGui::Button(T("Update current events"), ImVec2(-1.0f, 0.0f)))
						FetchCurrentEvents();
					if (m_CurEvState == FetchState::Loading)
						ImGui::TextDisabled("%s", T("Fetching + organizing..."));
					else if (m_CurEvState == FetchState::Loaded)
						ImGui::TextDisabled("%s %s", T("Added events:"), m_CurEvMsg.c_str());
					else if (m_CurEvState == FetchState::Failed)
						ImGui::TextColored(ImVec4(0.90f, 0.52f, 0.40f, 1.0f), "%s", m_CurEvMsg.c_str());
				}
				else
					ImGui::TextDisabled("%s", T("Set an API key first."));
			}
			else if (m_MenuPage == MenuPage::Soundtrack)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Root;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Soundtrack"));
				if (m_Music)
				{
					const auto& tracks = m_Music->Tracks();
					if (tracks.empty())
					{
						ImGui::TextDisabled("%s", T("Put .mp3 / .wav files into assets/music"));
						if (ImGui::SmallButton(T("Rescan")))
							m_Music->ScanFolder(kMusicFolder);
					}
					else
					{
						const int cur = m_Music->CurrentTrack();
						if (cur >= 0)
							ImGui::TextWrapped("%s %s", m_Music->IsPlaying() ? ">" : "||",
								tracks[cur].Name.c_str());
						else
							ImGui::TextDisabled("%s", T("(nothing playing)"));

						if (ImGui::SmallButton("|<##mus")) m_Music->Prev();
						ImGui::SameLine();
						if (ImGui::SmallButton(m_Music->IsPlaying() ? T("Pause##mus") : T("Play##mus")))
							m_Music->TogglePause();
						ImGui::SameLine();
						if (ImGui::SmallButton(">|##mus")) m_Music->Next();
						ImGui::SameLine();
						if (ImGui::SmallButton(T("Stop##mus"))) m_Music->Stop();

						float vol = m_Music->GetVolume();
						ImGui::PushItemWidth(-1.0f);
						if (ImGui::SliderFloat("##vol", &vol, 0.0f, 1.0f, "%.2f"))
							m_Music->SetVolume(vol);
						ImGui::PopItemWidth();

						bool autoNext = m_Music->GetAutoNext();
						if (ImGui::Checkbox(T("Auto-next"), &autoNext))
							m_Music->SetAutoNext(autoNext);

						if (tracks.size() > 1 &&
						    ImGui::BeginChild("##tracklist", ImVec2(0.0f, 90.0f), true))
						{
							for (int i = 0; i < (int)tracks.size(); ++i)
							{
								char lbl[192];
								std::snprintf(lbl, sizeof(lbl), "%s##trk%d", tracks[i].Name.c_str(), i);
								if (ImGui::Selectable(lbl, i == cur))
									m_Music->Play(i);
							}
							ImGui::EndChild();
						}
						else if (tracks.size() > 1)
							ImGui::EndChild();
					}
					ImGui::Checkbox(T("Show music bar"), &m_ShowMusicBar);
				}
			}

			ImGui::End();
		}

		// ============================================================
		//  Study toolbar (M60) — bottom-center quick access to the tools.
		// ============================================================
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(
				ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y - 12.0f),
				ImGuiCond_Always, ImVec2(0.5f, 1.0f));
			ImGui::SetNextWindowBgAlpha(0.50f);
			const ImGuiWindowFlags tbFlags =
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
			if (ImGui::Begin("##studybar", nullptr, tbFlags))
			{
				// M141: ONE ask system — the Ask AI window carries the
				// materials bracket + the conversation (the Simiducer is gone).
				if (ImGui::Button(T("Ask AI")))
					m_ShowAskAI = !m_ShowAskAI;
				if (!m_Basket.empty())
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%d", (int)m_Basket.size());
				}
				ImGui::SameLine();
				if (ImGui::Button(T("Notes")))
					m_ShowNotes = !m_ShowNotes;
				ImGui::SameLine();
				// M133: the Event tree gave way to the analysis engine — one
				// click analyzes whatever is selected (or typed in search).
				// M137: the button stays visible while a run is in flight.
				// M138: snapshot the flag (see the ##civ site).
				{
					const bool anBusy = m_AnalysisBusy;
					if (anBusy) UiBeginDisabled();
					if (ImGui::Button(T("Analyze##bar")) && !anBusy)
					{
						const NavEntry cur = CaptureNav();
						if (!cur.Name.empty())      RunAnalysisDispatch(cur.Name);
						else if (m_SearchBuffer[0]) RunAnalysisDispatch(m_SearchBuffer);
						else                        m_ShowAnalyzeBracket = !m_ShowAnalyzeBracket;
					}
					if (anBusy) UiEndDisabled();
				}
				if (!m_AnalyzeBracket.empty())
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%d", (int)m_AnalyzeBracket.size());
				}
			}
			ImGui::End();
		}

		// ============================================================
		//  Music bar (M46/M60) — compact player, bottom-left corner.
		// ============================================================
		if (m_ShowMusicBar && m_Music && !m_Music->Tracks().empty())
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(
				ImVec2(vp->Pos.x + 12.0f, vp->Pos.y + vp->Size.y - 12.0f),
				ImGuiCond_Always, ImVec2(0.0f, 1.0f));
			ImGui::SetNextWindowBgAlpha(0.55f);
			const ImGuiWindowFlags flags =
				ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
				ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
			if (ImGui::Begin("##musicbar", nullptr, flags))
			{
				const auto& tracks = m_Music->Tracks();
				const int cur = m_Music->CurrentTrack();
				if (ImGui::SmallButton("|<##mb")) m_Music->Prev();
				ImGui::SameLine();
				if (ImGui::SmallButton(m_Music->IsPlaying() ? "||##mb" : ">##mb"))
					m_Music->TogglePause();
				ImGui::SameLine();
				if (ImGui::SmallButton(">|##mb")) m_Music->Next();
				ImGui::SameLine();
				ImGui::TextDisabled("%s",
					cur >= 0 ? tracks[cur].Name.c_str() : T("(nothing playing)"));
				ImGui::SameLine();
				float vol = m_Music->GetVolume();
				ImGui::PushItemWidth(90.0f);
				if (ImGui::SliderFloat("##mbvol", &vol, 0.0f, 1.0f, ""))
					m_Music->SetVolume(vol);
				ImGui::PopItemWidth();
			}
			ImGui::End();
		}

		// ============================================================
		//  Credits roll (M46) — WoW-style auto-scrolling credits.
		// ============================================================
		if (m_ShowCredits)
		{
			const ImGuiViewport* vp = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(
				ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f),
				ImGuiCond_Always, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2(420.0f, 470.0f), ImGuiCond_Always);
			ImGui::Begin(T("Credits"), &m_ShowCredits,
				ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
				ImGuiWindowFlags_NoMove);

			auto centered = [](const char* txt)
			{
				const float w = ImGui::CalcTextSize(txt).x;
				ImGui::SetCursorPosX((ImGui::GetWindowWidth() - w) * 0.5f);
				ImGui::TextUnformatted(txt);
			};

			if (ImGui::BeginChild("##creditsroll", ImVec2(0.0f, 400.0f), false,
					ImGuiWindowFlags_NoScrollbar))
			{
				const float pad = 380.0f;   // start off-screen, roll up through
				ImGui::Dummy(ImVec2(0.0f, pad));

				ImGui::SetWindowFontScale(1.4f);
				centered(T("HistoricalMapApp"));
				ImGui::SetWindowFontScale(1.0f);
				centered(T("A journey through five thousand years"));
				ImGui::Dummy(ImVec2(0.0f, 30.0f));

				centered(T("Created by"));
				ImGui::SetWindowFontScale(1.2f);
				centered("Xuhao Chao");
				centered("JiaKang Zhang");
				ImGui::SetWindowFontScale(1.0f);
				centered(T("Programming, design & data"));
				ImGui::Dummy(ImVec2(0.0f, 30.0f));

				centered(T("Built with"));
				centered("Hazel Engine - TheCherno (Apache-2.0)");
				centered("Dear ImGui - Omar Cornut");
				centered("Open Sans - Steve Matteson (SIL OFL 1.1)");
				centered(T("Article text: Wikipedia (CC BY-SA 4.0)"));
				ImGui::Dummy(ImVec2(0.0f, 30.0f));

				centered(T("Earth imagery"));
				centered("Earth day/night/cloud maps - Solar System Scope (CC BY 4.0)");
				centered("https://www.solarsystemscope.com/textures");
				centered("NASA Blue Marble / Earth Observatory (public domain)");
				ImGui::Dummy(ImVec2(0.0f, 30.0f));

				centered(T("Special thanks"));
				centered(T("The Hazel community"));
				centered(T("Wikipedia contributors"));
				centered(T("and you - the explorer of history"));

				ImGui::Dummy(ImVec2(0.0f, pad));

				// Auto-scroll: slow roll, loop when the tail clears the top.
				m_CreditsScroll += ImGui::GetIO().DeltaTime * 26.0f;
				if (m_CreditsScroll > ImGui::GetScrollMaxY() + 8.0f)
					m_CreditsScroll = 0.0f;
				ImGui::SetScrollY(m_CreditsScroll);
			}
			ImGui::EndChild();

			if (ImGui::Button(T("Close##cred"), ImVec2(-1.0f, 0.0f)))
				m_ShowCredits = false;
			ImGui::End();
		}

		// ============================================================
		//  Controls window
		// ============================================================
		ImGui::Begin(T("Controls"));

		// User strip.
		if (!m_ProfileName.empty())
		{
			ImGui::TextDisabled(T("Signed in: %s"), m_ProfileName.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Sign out"))) { m_ProfileName.clear(); m_ShowLoginModal = true; }
			ImGui::Separator();
		}

		// Global search. Enter fires the remote channels; typing only refilters
		// the local data (which is instant and free).
		ImGui::PushItemWidth(-90.0f);
		const bool submitted = ImGui::InputTextWithHint("##search",
			T("search civilizations / events / cities..."),
			m_SearchBuffer, sizeof(m_SearchBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
		ImGui::PopItemWidth();
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Clear##sr")))
		{
			m_SearchBuffer[0] = '\0';
			m_RemoteHits.clear();
			m_SearchStatus.clear();
			m_SearchLastQuery.clear();
		}

		// --- M100: channel selection ----------------------------------------
		// Three sources, independently toggleable. Local = the curated .geojson
		// on disk; Web = Wikipedia (+ Google if configured); AI = the LLM.
		ImGui::Checkbox(T("Local"), &m_SearchLocal);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("Curated on-disk data. Instant, offline, hand-checked."));
		ImGui::SameLine();
		ImGui::Checkbox(T("Web"), &m_SearchWeb);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("Live Wikipedia lookup: real extracts and real coordinates."));
		ImGui::SameLine();

		// M102: the AI box is always clickable. Ticking it without a key opens
		// the key prompt rather than silently doing nothing — a disabled box the
		// user can't act on is a dead end.
		const bool aiReady = m_SearchHub && m_SearchHub->AiAvailable();
		if (ImGui::Checkbox(T("AI"), &m_SearchAi) && m_SearchAi && !aiReady)
		{
			m_SearchAi          = false;   // stays off until a key actually works
			m_AiKeyModalBuf[0]  = '\0';
			m_ShowAiKeyModal    = true;
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(aiReady
				? T("Ask the model for entities. Fluent, but it can invent coordinates.")
				: T("No API key yet - tick this to add one."));

		// Google is an optional widening of the Web channel, not its own channel.
		if (m_SearchWeb)
		{
			const bool googleReady = m_SearchHub && m_SearchHub->GoogleAvailable();
			ImGui::SameLine();
			if (!googleReady) UiBeginDisabled();
			ImGui::Checkbox(T("+Google"), &m_SearchUseGoogle);
			if (!googleReady) UiEndDisabled();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(googleReady
					? T("Also query Google. Adds reading links; no coordinates.")
					: T("Set google_api_key and google_cx in assets/ai_config.json."));
		}

		// M136: Auto-analyze (M111) is GONE — analysis is explicit now. The
		// Analyze buttons file the topic into the Analyze bracket and open
		// the standalone Analysis window; only the source choice lives here.
		ImGui::TextDisabled("%s", T("Analysis source:"));
		ImGui::SameLine();
		ImGui::RadioButton(T("Web data (no AI)"), &m_AnalysisSource, 0);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("Entities from the article's wikilinks; types, coordinates\nand dates from Wikidata; involvement strength from mention\ncounts; causal chain from P828/P1542. Works without a key."));
		ImGui::SameLine();
		ImGui::RadioButton(T("AI judgement"), &m_AnalysisSource, 1);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("The model judges who matters and how strongly, and can\ntrace per-country chains. Every fact still comes from\nWikidata. Needs an API key."));
		if (m_AnalysisBusy)
		{
			ImGui::TextDisabled(m_AnalysisSource == 1
				? T("working... (article -> judgement -> Wikidata grounding)")
				: T("working... (links -> Wikidata types/claims -> mention counts)"));
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Stop##an")))
			{
				if (m_Analysis) m_Analysis->Stop();
				if (m_WebGraph) m_WebGraph->Stop();
				++m_AnalysisGen;          // orphan any already-queued callback
				m_AnalysisBusy    = false;
				m_ChainCountryIdx = -1;
				m_ChainQueue.clear();
				m_AnalysisStatus  = T("stopped");
				m_AnnotateBusy = false;
				m_AnnotateStatus.clear();
			}
		}
		else if (m_AnalysisResult.Ok && !m_AnalysisSelected)
		{
			// The user clicked away from the analysis — one click brings the
			// result back into the Information window.
			if (ImGui::SmallButton(T("Show analysis##ctrl")))
				SelectAnalysis();
		}
		if (!m_AnalysisStatus.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%s", m_AnalysisStatus.c_str());

		const bool remoteOn = m_SearchWeb || m_SearchAi;
		if (remoteOn)
		{
			// M105: ticking the box acts RETROACTIVELY — whatever has already
			// been searched is written to disk right now, not only future
			// queries. Ungrounded rows go through the Wikidata funnel first
			// (which saves when it lands); grounded ones save immediately.
			// The tick itself is persisted in session.yaml.
			if (ImGui::Checkbox(T("Save to disk"), &m_SearchAutoSave) &&
			    m_SearchAutoSave && !m_RemoteHits.empty())
			{
				bool needGround = false;
				for (const auto& h : m_RemoteHits)
					if (!h.Grounded && !h.Persistable()) { needGround = true; break; }
				if (needGround && m_Extractor && !m_GroundBusy)
					GroundRemoteHits(true);
				else
					SaveRemoteHits();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(T("Write every placeable result into the ingest layer\n"
				                    "(assets/data/ingest_*.geojson) - including results\n"
				                    "already on screen, from now on automatically.\n"
				                    "Your curated files are never modified; each record\n"
				                    "is tagged with its source, owner, and marked unverified."));
			ImGui::SameLine();
			if (m_SearchBusy)
			{
				ImGui::TextDisabled(T("searching..."));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Stop##sr")) && m_SearchHub)
				{
					m_SearchHub->Stop();
					m_SearchBusy = false;
				}
			}
			else if (ImGui::SmallButton(T("Search##remote")))
			{
				RunRemoteSearch(m_SearchBuffer);
			}
			ImGui::TextDisabled(T("Press Enter to query the Web / AI channels."));
		}

		// (M136: the M111 "Enter = search AND analyze" auto-run is gone —
		// analysis is explicit via the Analyze buttons / Analyze bracket.)

		if (submitted && remoteOn)
			RunRemoteSearch(m_SearchBuffer);
		else if (submitted && m_SearchBuffer[0] != '\0')
		{
			// M109: Enter on a query the LOCAL data can't answer should not be
			// a dead end. If nothing local matches, turn the Web channel on
			// (visibly — the checkbox ticks) and fire the query; with Save to
			// disk on, the results ground and land in the databases without
			// another click.
			std::string ql = m_SearchBuffer;
			for (auto& ch : ql) ch = (char)std::tolower((unsigned char)ch);
			auto contains = [&](const std::string& hay)
			{
				std::string hl = hay;
				for (auto& ch : hl) ch = (char)std::tolower((unsigned char)ch);
				return hl.find(ql) != std::string::npos;
			};
			bool anyLocal = false;
			for (const auto& c : m_Regions.All())
				if (contains(c.Name)) { anyLocal = true; break; }
			if (!anyLocal)
				for (const auto& e : m_Events.All())
					if (contains(e.Name)) { anyLocal = true; break; }
			if (!anyLocal)
				for (const auto& c : m_Cities.All())
					if (contains(c.Name)) { anyLocal = true; break; }
			if (!anyLocal)
				for (const auto& p : m_People.All())
					if (contains(p.Name) || contains(p.AlternateName)) { anyLocal = true; break; }

			if (!anyLocal)
			{
				m_SearchWeb = true;   // sticky + visible in the checkbox
				m_SearchStatus = T("no local matches - searching the web...");
				RunRemoteSearch(m_SearchBuffer);
			}
		}

		if (!m_SearchStatus.empty())
			ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%s", m_SearchStatus.c_str());

		// Compute matches (case-insensitive substring across many fields).
		const std::string q = [&]()
		{
			std::string s = m_SearchBuffer;
			for (auto& c : s) c = (char)std::tolower((unsigned char)c);
			return s;
		}();
		auto matchIn = [&](const std::string& hay)
		{
			if (q.empty()) return false;
			std::string h = hay;
			for (auto& c : h) c = (char)std::tolower((unsigned char)c);
			return h.find(q) != std::string::npos;
		};

		if (!q.empty() && m_SearchLocal)
		{
			ImGui::Text(T("Matches (local):"));
			if (ImGui::BeginChild("##matches", ImVec2(0.0f, 130.0f), true))
			{
				int shown = 0;
				for (const auto& c : m_Regions.All())
				{
					if (shown > 40) break;
					if (matchIn(c.Name) || matchIn(c.Summary))
					{
						const glm::vec3 col = ColorForCiv(c.Name);
						ImGui::ColorButton(("##m_" + c.Name).c_str(),
							ImVec4(col.r, col.g, col.b, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
							ImVec2(8, 8));
						ImGui::SameLine();
						if (ImGui::Selectable((LD(c.Name) + "  [civ]##m").c_str()))
							NavigateTo(c, m_Year);
						++shown;
					}
				}
				for (const auto& e : m_Events.All())
				{
					if (shown > 40) break;
					if (matchIn(e.Name) || matchIn(e.Description) || matchIn(e.CivName))
					{
						char lbl[256];
						std::snprintf(lbl, sizeof(lbl), "%s  (%s)  [event]##m%d",
							LD(e.Name).c_str(), FormatYear(e.Year).c_str(), shown);
						if (ImGui::Selectable(lbl))
							SelectEvent(FindEventIndex(e.Name, e.Year));
						++shown;
					}
				}
				for (const auto& city : m_Cities.All())
				{
					if (shown > 40) break;
					if (matchIn(city.Name) || matchIn(city.Description))
					{
						char lbl[256];
						std::snprintf(lbl, sizeof(lbl), "%s  [city]##m%d", LD(city.Name).c_str(), shown);
						if (ImGui::Selectable(lbl))
						{
							m_Selected.reset(); m_SelectedPersonName.clear(); m_SelectedEventIndex = -1;
							m_SelectedHitName.clear();
							m_AnalysisSelected = false;   // M108
							m_SelectedCityName = city.Name;
							m_LastClickLatLon  = city.Location;
							m_HasLastClick     = true;
							m_SelectedCountryName.clear();
							if (!city.Country.empty() && m_Countries.Find(city.Country))
								m_SelectedCountryName = city.Country;
							else if (const Country* co = m_Countries.Nearest(city.Location, 16.0f))
								m_SelectedCountryName = co->Name;
							// Fly camera in.
							m_OrbitCamera.SetTargetYaw(city.Location.Longitude);
							m_OrbitCamera.SetTargetPitch(glm::clamp(city.Location.Latitude, -75.0f, 75.0f));
							m_OrbitCamera.SetTargetDistance(150.0f);
						}
						++shown;
					}
				}
				for (const auto& pr : m_People.All())
				{
					if (shown > 40) break;
					if (matchIn(pr.Name) || matchIn(pr.AlternateName) ||
					    matchIn(pr.Description) || matchIn(pr.CivName))
					{
						char lbl[256];
						std::snprintf(lbl, sizeof(lbl), "%s  (%s -- %s)  [person]##m%d",
							pr.Name.c_str(),
							FormatYear(pr.BirthYear).c_str(),
							FormatYear(pr.DeathYear).c_str(),
							shown);
						if (ImGui::Selectable(lbl))
						{
							PushNav();   // M117
							m_Selected.reset(); m_SelectedCityName.clear();
							m_SelectedCountryName.clear(); m_SelectedEventIndex = -1;
							m_SelectedHitName.clear();
							m_AnalysisSelected = false;   // M108
							m_SelectedPersonName = pr.Name;
							m_Year = (pr.BirthYear + pr.DeathYear) / 2;
							m_OrbitCamera.SetTargetYaw(pr.BirthPlace.Longitude);
							m_OrbitCamera.SetTargetPitch(glm::clamp(pr.BirthPlace.Latitude, -75.0f, 75.0f));
							m_OrbitCamera.SetTargetDistance(150.0f);
						}
						++shown;
					}
				}
				if (shown == 0) ImGui::TextDisabled(T("(no matches)"));
			}
			ImGui::EndChild();
		}

		// Remote channels render below the local ones, clearly separated so you
		// always know which source you're looking at.
		DrawRemoteResults();

		ImGui::Separator();

		ImGui::Text(T("Year"));
		ImGui::SliderInt("##year", &m_Year, m_YearMin, m_YearMax);
		ImGui::SameLine();
		if (ImGui::SmallButton("-100")) m_Year = std::max(m_YearMin, m_Year - 100);
		ImGui::SameLine();
		if (ImGui::SmallButton("+100")) m_Year = std::min(m_YearMax, m_Year + 100);

		// Scrubbing back past the selected city's founding must release it (M99),
		// otherwise the Info window keeps describing a city that doesn't exist yet.
		if (const City* sel = m_Cities.Find(m_SelectedCityName))
			if (!sel->ExistsAt(m_Year))
				m_SelectedCityName.clear();

		// Timeline ribbon — every event as a tick; drag to scrub time.
		DrawTimelineRibbon();

		// Playback controls.
		if (ImGui::Button(m_Playing ? T("Pause") : T("Play")))
		{
			m_Playing = !m_Playing;
			m_FractionalYear = 0.0f;
		}
		ImGui::SameLine();
		if (ImGui::Button(T("Restart")))
		{
			m_Year = m_YearMin;
			m_FractionalYear = 0.0f;
		}
		ImGui::SameLine();
		ImGui::Checkbox(T("Loop"), &m_Loop);

		ImGui::SliderFloat(T("Speed (yrs/sec)"), &m_PlaySpeed, 1.0f, 500.0f, "%.0f");

		ImGui::Checkbox(T("Show region overlays"), &m_ShowOverlays);

		// Globe mode controls.
		ImGui::Checkbox(T("3D globe view"), &m_GlobeMode);
		if (m_GlobeMode)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Reset orientation")))
			{
				m_OrbitCamera.SetTargetYaw(0.0f);
				m_OrbitCamera.SetTargetPitch(-15.0f);
				m_OrbitCamera.SetTargetDistance(220.0f);
				m_IdleSeconds = 0.0f;
			}
			ImGui::Checkbox(T("Auto-rotate when idle"), &m_AutoRotate);
			if (m_EarthTexture)
			{
				ImGui::SameLine();
				ImGui::Checkbox(T("Terrain"), &m_ShowTerrain);
			}
			// M81: real Earth photo on a GPU sphere. Off → procedural shaded
			// globe (no texture). Only meaningful once the GPU globe is ready.
			if (m_ShowTerrain)
			{
				ImGui::Checkbox(T("Photoreal globe (GPU)"), &m_UseGpuGlobe);
				if (m_UseGpuGlobe && !m_Globe.Ready())
				{
					ImGui::SameLine();
					ImGui::TextDisabled(T("(building/unavailable — showing procedural globe)"));
				}
			}
			ImGui::Checkbox(T("City labels"), &m_ShowCityLabels);
			ImGui::SameLine();
			ImGui::Checkbox(T("Country labels"), &m_ShowCountryLabels);
			ImGui::SameLine();
			ImGui::Checkbox(T("Province labels"), &m_ShowAdminLabels);
			if (m_CloudTexture)
			{
				ImGui::SameLine();
				ImGui::Checkbox(T("Clouds"), &m_ShowClouds);
			}
			ImGui::TextDisabled(T("Right-drag to rotate the globe."));
		}

		// Tectonic plates (M39): today's boundaries + continental drift rewind.
		ImGui::Separator();
		ImGui::Text(T("Tectonic plates"));
		ImGui::Checkbox(T("Show plate boundaries"), &m_ShowPlates);
		if (m_ShowPlates)
		{
			ImGui::PushItemWidth(-60.0f);
			ImGui::SliderFloat("##driftma", &m_DriftMa, 0.0f, 200.0f, "%.0f million years ago");
			ImGui::PopItemWidth();
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Now##tp"))) m_DriftMa = 0.0f;
			if (m_DriftMa > 0.5f)
			{
				ImGui::TextDisabled(T("Bright outline = today. Tinted ghost = rewound position;"));
				ImGui::TextDisabled(T("gold trail shows each plate's path (simplified linear"));
				ImGui::TextDisabled(T("drift from present-day GPS velocities)."));
			}
			else
			{
				ImGui::TextDisabled(T("Drag the slider to rewind continental drift."));
				ImGui::TextDisabled(T("(Historical years move plates only metres - that's"));
				ImGui::TextDisabled(T("why this slider counts in millions of years.)"));
			}
		}

		ImGui::Separator();
		ImGui::Text(T("Year: %s"), FormatYear(m_Year).c_str());

		// Active-civilization list (click an entry to select it as if you'd
		// clicked it on the map). Useful when the polygon is too small or
		// off-screen to hit by mouse.
		const auto active = m_Regions.ActiveAt(m_Year);
		if (ImGui::BeginTabBar("##cvtabs"))
		{
			// --- Civilizations at the current year -------------------------
			if (ImGui::BeginTabItem(T("Civilizations")))
			{
				ImGui::Text(T("Active: %zu"), active.size());
				if (ImGui::BeginChild("##active", ImVec2(0.0f, 150.0f), true))
				{
					for (const auto& a : active)
					{
						const Civilization& c = *a.Civ;
						const RegionSnapshot& s = *a.Snap;
						const bool isSel = m_Selected.has_value() && m_Selected->Civ.Name == c.Name;
						const glm::vec3 col = ColorForCiv(c.Name);
						ImGui::ColorButton(("##bullet_" + c.Name).c_str(),
							ImVec4(col.r, col.g, col.b, 1.0f),
							ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
							ImVec2(10, 10));
						ImGui::SameLine();
						char label[160];
						std::snprintf(label, sizeof(label), "%s  (%s)##sel_%s",
							LD(c.Name).c_str(), FormatYearRange(s.StartYear, s.EndYear).c_str(), c.Name.c_str());
						if (ImGui::Selectable(label, isSel))
						{
							NavigateTo(c, m_Year);
							(void)s;
							CancelFetch();
							CancelAIBriefing();
						}
					}
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			// --- Cities present at the current year ------------------------
			if (ImGui::BeginTabItem(T("Cities")))
			{
				// When a civilization is selected, list the cities that belong to
				// it AT THE CURRENT YEAR — a dynamic snapshot, so dragging the
				// timeline refreshes the list (M98). A city counts if the civ's
				// polygon contains it, OR its country name matches the civ, OR a
				// city keyword names the civ. Clear drops the filter → all cities.
				const Civilization*   selCiv  = m_Selected.has_value() ? &m_Selected->Civ : nullptr;
				const RegionSnapshot* selSnap = selCiv ? selCiv->SnapshotAt(m_Year) : nullptr;
				if (selCiv)
				{
					ImGui::TextWrapped(T("In %s"), LD(selCiv->Name).c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##cityfilter")))
					{
						m_Selected.reset();
						selCiv  = nullptr;   // M105: the LookupResult they pointed
						selSnap = nullptr;   // into died with m_Selected — don't dangle
						CancelFetch();
						CancelAIBriefing();
					}
					if (selCiv && !selSnap)
						ImGui::TextDisabled(T("(not present at year %d)"), m_Year);
				}

				auto cityInCiv = [&](const City& c) -> bool {
					if (!selCiv) return true;
					if (!selSnap) return false;   // polity absent this year → no cities
					if (selSnap->ContainsPoint(c.Location)) return true;
					if (!c.Country.empty() && c.Country == selCiv->Name) return true;
					for (const auto& kw : c.Keywords)
						if (kw == selCiv->Name) return true;
					return false;
				};

				// The year gate is UNCONDITIONAL (M99). Previously it only ran inside
				// cityInCiv, so with no civilization selected every city passed and
				// dragging the timeline changed nothing.
				std::vector<const City*> here;
				int notYetFounded = 0;
				for (const auto& c : m_Cities.All())
				{
					if (!c.ExistsAt(m_Year)) { ++notYetFounded; continue; }
					if (cityInCiv(c)) here.push_back(&c);
				}
				std::sort(here.begin(), here.end(),
					[](const City* a, const City* b){ return a->Population > b->Population; });

				ImGui::Text(T("Cities: %zu"), here.size());
				ImGui::SameLine();
				ImGui::TextDisabled(T("(year %d)"), m_Year);
				if (notYetFounded > 0)
					ImGui::TextDisabled(T("%d not founded yet at this year"), notYetFounded);
				if (!selCiv)
					ImGui::TextDisabled(T("(select a civilization to also filter by polity)"));
				if (ImGui::BeginChild("##citylist", ImVec2(0.0f, 150.0f), true))
				{
					for (const City* c : here)
					{
						const bool isSel = (m_SelectedCityName == c->Name);
						std::string label = LD(c->Name);
						if (!c->Country.empty()) label += "  -  " + LD(c->Country);
						if (c->Capital) label += "  *";
						label += "##cty_" + c->Name;
						if (ImGui::Selectable(label.c_str(), isSel))
						{
							// Keep the civilization filter active (you're browsing
							// its cities); just point the detail windows at this
							// city and clear the other point selections.
							m_SelectedPersonName.clear();
							m_SelectedEventIndex = -1;
							m_SelectedHitName.clear();
							m_AnalysisSelected = false;   // M108
							m_SelectedCityName  = c->Name;
							m_LastClickLatLon   = c->Location;
							m_HasLastClick      = true;
							m_PlaceAtClick      = false;
							m_SelectedCountryName.clear();
							if (!c->Country.empty() && m_Countries.Find(c->Country))
								m_SelectedCountryName = c->Country;
							else if (const Country* co = m_Countries.Nearest(c->Location, 16.0f))
								m_SelectedCountryName = co->Name;
							// Rotate the globe to center on the city.
							m_OrbitCamera.SetTargetYaw(c->Location.Longitude);
							m_OrbitCamera.SetTargetPitch(glm::clamp(c->Location.Latitude, -75.0f, 75.0f));
							m_OrbitCamera.SetTargetDistance(150.0f);
						}
					}
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			// --- People alive at the current year (M105) --------------------
			if (ImGui::BeginTabItem(T("People")))
			{
				const Civilization* selCiv = m_Selected.has_value() ? &m_Selected->Civ : nullptr;

				// M115: a selected EVENT refocuses this tab — it lists the
				// people related to it (mentioned in the event, or same civ
				// and alive when it happened). The mirror of the Events tab's
				// person mode: pick either side, see the other.
				const HistoricalEvent* selEv = nullptr;
				if (m_SelectedPersonName.empty() &&
				    m_SelectedEventIndex >= 0 &&
				    m_SelectedEventIndex < (int)m_Events.All().size())
					selEv = &m_Events.All()[m_SelectedEventIndex];

				if (selEv)
				{
					ImGui::TextWrapped(T("Related to %s"), LD(selEv->Name).c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##evperfilter")))
					{
						m_SelectedEventIndex = -1;
						selEv = nullptr;
					}
				}
				else if (selCiv)
				{
					ImGui::TextWrapped(T("In %s"), LD(selCiv->Name).c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##pplfilter")))
					{
						m_Selected.reset();
						selCiv = nullptr;   // the LookupResult it pointed into is gone
						CancelFetch();
						CancelAIBriefing();
					}
				}

				std::vector<const HistoricalPerson*> alive;
				if (selEv)
				{
					// Named in the event first, then same-civ contemporaries.
					const auto mentioned = PersonsMentionedIn(selEv->Name + " " + selEv->Description);
					for (const HistoricalPerson* pr : mentioned)
						alive.push_back(pr);
					for (const auto& pr : m_People.All())
					{
						if (!pr.AliveAt(selEv->Year)) continue;
						if (selEv->CivName.empty() || pr.CivName != selEv->CivName) continue;
						bool dup = false;
						for (const HistoricalPerson* have : alive)
							if (have == &pr) { dup = true; break; }
						if (!dup) alive.push_back(&pr);
					}
				}
				else
				{
					for (const auto& pr : m_People.All())
					{
						if (!pr.AliveAt(m_Year)) continue;
						if (selCiv && !pr.CivName.empty() && pr.CivName != selCiv->Name) continue;
						// M143: individuals / organizations filter.
						if (m_PeopleKindFilter == 1 && pr.Kind != PersonKind::Individual) continue;
						if (m_PeopleKindFilter == 2 && pr.Kind != PersonKind::Organization) continue;
						alive.push_back(&pr);
					}
					std::sort(alive.begin(), alive.end(),
						[](const HistoricalPerson* a, const HistoricalPerson* b)
						{ return a->BirthYear < b->BirthYear; });
				}

				// M143: switch People between individuals and organizations
				// (both are people-kind since M143).
				if (!selEv)
				{
					ImGui::RadioButton(T("All##pk"),           &m_PeopleKindFilter, 0); ImGui::SameLine();
					ImGui::RadioButton(T("Individuals##pk"),   &m_PeopleKindFilter, 1); ImGui::SameLine();
					ImGui::RadioButton(T("Organizations##pk"), &m_PeopleKindFilter, 2);
				}

				ImGui::Text(selEv ? T("Related: %zu") : T("Alive: %zu"), alive.size());
				ImGui::SameLine();
				if (selEv) ImGui::TextDisabled(T("(at year %d)"), selEv->Year);
				else       ImGui::TextDisabled(T("(year %d)"), m_Year);
				if (!selCiv)
					ImGui::TextDisabled(T("(select a civilization to also filter by polity)"));
				if (ImGui::BeginChild("##ppllist", ImVec2(0.0f, 150.0f), true))
				{
					for (const HistoricalPerson* pr : alive)
					{
						const bool isSel = (m_SelectedPersonName == pr->Name);
						std::string lbl;
						if (pr->Kind == PersonKind::Organization)
							lbl += std::string(T("[org] "));   // M143
						lbl += pr->Name + "  (" + FormatYear(pr->BirthYear) +
						                  " -- " + FormatYear(pr->DeathYear) + ")";
						// M108: saved search/analysis results are marked, so a
						// freshly grounded person is findable at a glance.
						if (pr->Prov.Ingested) lbl += std::string("  ") + T("[new]");
						lbl += "##ppl_" + pr->Name;
						if (ImGui::Selectable(lbl.c_str(), isSel))
						{
							// Keep the civilization filter; point the biography
							// window at this person and clear other selections.
							PushNav();   // M117
							m_SelectedCityName.clear();
							m_SelectedEventIndex = -1;
							m_SelectedHitName.clear();
							m_AnalysisSelected = false;   // M108
							m_SelectedPersonName = pr->Name;
							m_LastClickLatLon    = pr->BirthPlace;
							m_HasLastClick       = true;
							m_PlaceAtClick       = false;
							m_OrbitCamera.SetTargetYaw(pr->BirthPlace.Longitude);
							m_OrbitCamera.SetTargetPitch(glm::clamp(pr->BirthPlace.Latitude, -75.0f, 75.0f));
							m_OrbitCamera.SetTargetDistance(150.0f);
						}
					}
					if (alive.empty()) ImGui::TextDisabled(T("(nobody in the databases is alive this year)"));
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			// --- Events near the current year (M105) ------------------------
			if (ImGui::BeginTabItem(T("Events")))
			{
				const Civilization* selCiv = m_Selected.has_value() ? &m_Selected->Civ : nullptr;

				// M114: a selected PERSON refocuses this tab — it lists the
				// events related to them (named in the event, or same civ
				// within their lifetime), across ALL years, oldest first.
				const HistoricalPerson* selPer = nullptr;
				if (!m_SelectedPersonName.empty())
					for (const auto& pr : m_People.All())
						if (pr.Name == m_SelectedPersonName) { selPer = &pr; break; }

				if (selPer)
				{
					ImGui::TextWrapped(T("Related to %s"), selPer->Name.c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##perfilter")))
					{
						m_SelectedPersonName.clear();
						selPer = nullptr;
					}
				}
				else if (selCiv)
				{
					ImGui::TextWrapped(T("In %s"), LD(selCiv->Name).c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##evtfilter")))
					{
						m_Selected.reset();
						selCiv = nullptr;   // the LookupResult it pointed into is gone
						CancelFetch();
						CancelAIBriefing();
					}
				}

				if (!selPer)
				{
					ImGui::PushItemWidth(-80.0f);
					ImGui::SliderInt("##evttol", &m_ChronicleTol, 10, 500, T("+/- %d years"));
					ImGui::PopItemWidth();
				}

				struct EvRef { int Index; const HistoricalEvent* Ev; };
				std::vector<EvRef> nearEv;
				const auto& all = m_Events.All();
				for (int i = 0; i < (int)all.size(); ++i)
				{
					const auto& e = all[i];
					if (selPer)
					{
						const bool named = e.Name.find(selPer->Name) != std::string::npos ||
						                   e.Description.find(selPer->Name) != std::string::npos;
						const bool lived = e.Year >= selPer->BirthYear &&
						                   e.Year <= selPer->DeathYear &&
						                   !selPer->CivName.empty() &&
						                   e.CivName == selPer->CivName;
						if (!named && !lived) continue;
					}
					else
					{
						if (std::abs(e.Year - m_Year) > m_ChronicleTol) continue;
						if (selCiv && !e.CivName.empty() && e.CivName != selCiv->Name) continue;
					}
					nearEv.push_back({ i, &e });
				}
				if (selPer)
					std::sort(nearEv.begin(), nearEv.end(),
						[](const EvRef& a, const EvRef& b) { return a.Ev->Year < b.Ev->Year; });
				else
					std::sort(nearEv.begin(), nearEv.end(),
						[&](const EvRef& a, const EvRef& b)
						{
							const int da = std::abs(a.Ev->Year - m_Year);
							const int db = std::abs(b.Ev->Year - m_Year);
							return da != db ? da < db : a.Ev->Year < b.Ev->Year;
						});

				ImGui::Text(T("Events: %zu"), nearEv.size());
				ImGui::SameLine();
				if (selPer) ImGui::TextDisabled(T("(all years)"));
				else        ImGui::TextDisabled(T("(year %d)"), m_Year);
				if (ImGui::BeginChild("##evtlist", ImVec2(0.0f, 150.0f), true))
				{
					int shown = 0;
					for (const EvRef& r : nearEv)
					{
						if (shown++ > 120) break;   // keep the frame cheap
						const bool isSel = (m_SelectedEventIndex == r.Index);
						std::string lbl = LD(r.Ev->Name) + "  (" + FormatYear(r.Ev->Year) + ")";
						if (!r.Ev->Kind.empty()) lbl += "  [" + r.Ev->Kind + "]";
						if (r.Ev->Current)       lbl += "  [live]";
						// M108: saved search/analysis results are marked.
						if (r.Ev->Prov.Ingested) lbl += std::string("  ") + T("[new]");
						lbl += "##evt_" + std::to_string(r.Index);
						if (ImGui::Selectable(lbl.c_str(), isSel))
							SelectEvent(r.Index);
					}
					if (nearEv.empty()) ImGui::TextDisabled(T("(no events in this window - widen the year range)"));
				}
				ImGui::EndChild();
				ImGui::EndTabItem();
			}

			// (M112: the Analysis tab is gone — analysis runs automatically on
			// every search and shows its result in the Information window.)
			ImGui::EndTabBar();
		}

		if (m_HasLastClick)
		{
			ImGui::Text(T("Last click: lat %.2f, lon %.2f"),
				m_LastClickLatLon.Latitude, m_LastClickLatLon.Longitude);
		}

		ImGui::Separator();
		auto stats = Hazel::Renderer2D::GetStats();
		ImGui::Text("Draw calls: %d  Quads: %d", stats.DrawCalls, stats.QuadCount);

		ImGui::End();   // end Controls

		// ============================================================
		//  Information window — selected civ + nav + events + AI + Wiki
		// ============================================================
		placeAtClick(0);   // pop from the clicked globe point
		bool infoOwnsEvent = false;   // M118: set when the event card renders here
		ImGui::Begin(T("Information"));

		// Back button (always visible; disabled when stack is empty).
		const bool canGoBack = !m_NavHistory.empty();
		if (!canGoBack)
			ImGui::TextDisabled(T("<- Back"));
		else if (ImGui::SmallButton(T("<- Back")))
			NavigateBack();
		ImGui::SameLine();
		ImGui::TextDisabled(T("(history: %zu)"), m_NavHistory.size());
		ImGui::Separator();

		// (M134: the analysis moved into its OWN window — see below — so the
		// Information surface always belongs to the clicked entity.)
		if (!m_SelectedPersonName.empty() &&
		         [&]{ for (const auto& pr : m_People.All())
		                  if (pr.Name == m_SelectedPersonName) return true;
		              return false; }())
		{
			// M114: a person is the active selection — the Information window
			// follows the click, same as it does for a civilization.
			for (const auto& pr : m_People.All())
				if (pr.Name == m_SelectedPersonName) { DrawPersonInfo(pr); break; }
		}
		else if (m_Selected.has_value())
		{
			const Civilization&   civ  = m_Selected->Civ;
			const RegionSnapshot& snap = m_Selected->Snapshot;

			// Color swatch in front of civ name.
			const glm::vec3 col = ColorForCiv(civ.Name);
			ImGui::ColorButton(("##head_" + civ.Name).c_str(),
				ImVec4(col.r, col.g, col.b, 1.0f),
				ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
				ImVec2(14, 14));
			ImGui::SameLine();
			ImGui::TextWrapped("%s", LD(civ.Name).c_str());

			ImGui::TextWrapped(T("Snapshot: %s"),
				FormatYearRange(snap.StartYear, snap.EndYear).c_str());
			ImGui::TextWrapped(T("Lifetime: %s"),
				FormatYearRange(civ.FirstYear(), civ.LastYear()).c_str());

			// Focused-empire timeline (M53): lifespan bar, event ticks,
			// progress up to "now"; drag to scrub within this civ's era.
			{
				std::vector<std::pair<int, std::string>> ticks;
				for (const auto& e : m_Events.All())
					if (e.CivName == civ.Name)
						ticks.push_back({ e.Year, LD(e.Name) });
				for (const auto& pr : m_People.All())
					if (pr.CivName == civ.Name)
						ticks.push_back({ pr.BirthYear, pr.Name });
				DrawEntityTimeline("##civtl", civ.FirstYear(), civ.LastYear(), ticks);
			}

			if (!civ.Summary.empty())
				DrawLinkedText(LD(civ.Summary), "civsum");   // every word links to the Reader
			else if (civ.EnrichmentAttempted)
			{
				// Already tried and Wikipedia had no matching article — don't
				// keep re-fetching (that only burns requests / hits HTTP 429).
				ImGui::TextDisabled("%s", T("Community borders (historical-basemaps)"));
				ImGui::TextDisabled("%s", T("No encyclopedia summary available."));
			}
			else
			{
				// Community world-layer polity (M66): no curated summary yet, so
				// fetch the Wikipedia summary once on selection. The result is
				// shown in the "Wikipedia summary" section below.
				ImGui::TextDisabled("%s", T("Community borders (historical-basemaps)"));
				if (m_FetchState == FetchState::Idle)
					StartFetch(civ);
			}
			// M85: present-day country facts. If the selected polity's name
			// matches a modern country, show its static baseline facts, grouped.
			if (const Country* co = m_Countries.Find(civ.Name))
				DrawCountryFacts(*co);

			ImGui::TextWrapped(T("Source: %s"), civ.WikipediaUrl.c_str());
			if (ImGui::SmallButton(T("Read here##civ")))
				OpenReader(civ.Name);
			ImGui::SameLine();
			// M137: stay visible while an analysis runs — just disabled.
			// M138: SNAPSHOT the flag — the click flips m_AnalysisBusy inside
			// the block, and an unmatched UiEndDisabled corrupts ImGui's
			// stacks (the "click Analyze → app hangs" bug).
			{
				const bool anBusy = m_AnalysisBusy;
				if (anBusy) UiBeginDisabled();
				if (ImGui::SmallButton(T("Development##civ")) && !anBusy)
					RunAnalysisDispatch(civ.Name);   // M115: vertical+horizontal graph
				if (anBusy) UiEndDisabled();
			}
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open Wikipedia##civ")))
				OpenUrl(civ.WikipediaUrl.empty() ? WikipediaSearchUrl(civ.Name) : civ.WikipediaUrl);
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open in Google Maps##civ")))
			{
				const auto& bb = snap.BBox;
				OpenUrl(GoogleMapsUrl((bb.MinLat + bb.MaxLat) * 0.5f,
				                      (bb.MinLon + bb.MaxLon) * 0.5f));
			}

			// AI generation (M72/M73) — only when an LLM key is configured.
			if (m_LlmAsk && m_LlmAsk->Configured())
			{
				if (m_GenCiv == civ.Name)
				{
					ImGui::SameLine();
					if (m_GenState == FetchState::Loading)
						ImGui::TextDisabled("%s", T("Thinking..."));
					else if (m_GenState == FetchState::Loaded)
						ImGui::TextDisabled("%s %s", T("Added events:"), m_GenMsg.c_str());
					else if (m_GenState == FetchState::Failed)
						ImGui::TextColored(ImVec4(0.90f, 0.52f, 0.40f, 1.0f), "%s", m_GenMsg.c_str());
				}

				if (m_GenPCiv == civ.Name)
				{
					ImGui::SameLine();
					if (m_GenPState == FetchState::Loading)
						ImGui::TextDisabled("%s", T("Thinking..."));
					else if (m_GenPState == FetchState::Loaded)
						ImGui::TextDisabled("%s %s", T("Added people:"), m_GenPMsg.c_str());
					else if (m_GenPState == FetchState::Failed)
						ImGui::TextColored(ImVec4(0.90f, 0.52f, 0.40f, 1.0f), "%s", m_GenPMsg.c_str());
				}
			}

			// === People of this civilization (M33) — click for the biography.
			{
				std::vector<const HistoricalPerson*> people;
				for (const auto& pr : m_People.All())
					if (pr.CivName == civ.Name) people.push_back(&pr);
				if (!people.empty())
				{
					ImGui::Spacing();
					ImGui::TextDisabled(T("People:"));
					for (size_t i = 0; i < people.size(); ++i)
					{
						const HistoricalPerson* pr = people[i];
						std::string lbl = pr->Name + "##cvp" + std::to_string(i);
						ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.28f, 0.55f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.58f, 0.40f, 0.75f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.70f, 0.50f, 0.90f, 1.0f));
						if (ImGui::SmallButton(lbl.c_str()))
						{
							PushNav();   // M117
							m_SelectedPersonName = pr->Name;
						}
						ImGui::PopStyleColor(3);
						if ((i + 1) % 3 != 0 && i + 1 < people.size())
							ImGui::SameLine();
					}
				}
			}

			// === Mention chips (clickable navigation to related civs) ===
			if (!civ.Mentions.empty())
			{
				ImGui::Spacing();
				ImGui::TextDisabled(T("Related:"));
				for (size_t i = 0; i < civ.Mentions.size(); ++i)
				{
					const std::string& mname = civ.Mentions[i];
					const Civilization* target = nullptr;
					for (const auto& c : m_Regions.All())
						if (c.Name == mname) { target = &c; break; }

					const glm::vec3 chipCol = ColorForCiv(mname);
					ImGui::PushStyleColor(ImGuiCol_Button,
						ImVec4(chipCol.r * 0.55f, chipCol.g * 0.55f, chipCol.b * 0.55f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
						ImVec4(chipCol.r * 0.85f, chipCol.g * 0.85f, chipCol.b * 0.85f, 1.0f));
					ImGui::PushStyleColor(ImGuiCol_ButtonActive,
						ImVec4(chipCol.r, chipCol.g, chipCol.b, 1.0f));
					const std::string chipLabel = LD(mname) + "##chip" + std::to_string(i);
					if (ImGui::SmallButton(chipLabel.c_str()) && target)
					{
						int targetYear = m_Year;
						if (!target->SnapshotAt(targetYear))
							targetYear = (target->FirstYear() + target->LastYear()) / 2;
						NavigateTo(*target, targetYear);
					}
					ImGui::PopStyleColor(3);
					// Wrap every ~3 chips so the row doesn't run off the panel.
					if ((i + 1) % 3 != 0 && i + 1 < civ.Mentions.size())
						ImGui::SameLine();
				}
			}

			// === Local event DB: events near here, near now ===
			{
				LatLon center = m_HasLastClick
					? m_LastClickLatLon
					: LatLon{ (snap.BBox.MinLat + snap.BBox.MaxLat) * 0.5f,
					          (snap.BBox.MinLon + snap.BBox.MaxLon) * 0.5f };
				auto nearby = m_Events.Nearby(center, m_Year, 30.0f, 200, civ.Name);
				// Sort by year for readability.
				std::sort(nearby.begin(), nearby.end(),
					[](const auto& a, const auto& b) { return a.Year < b.Year; });

				ImGui::Separator();
				ImGui::Text(T("Nearby events (%zu within ±200 years):"), nearby.size());
				if (ImGui::BeginChild("##events", ImVec2(0.0f, 140.0f), true))
				{
					for (size_t i = 0; i < nearby.size(); ++i)
					{
						const auto& e = nearby[i];
						char rowLabel[256];
						std::snprintf(rowLabel, sizeof(rowLabel),
							"%s  -  %s##ev%zu",
							FormatYear(e.Year).c_str(), LD(e.Name).c_str(), i);
						if (ImGui::Selectable(rowLabel))
							SelectEvent(FindEventIndex(e.Name, e.Year));  // opens Event window + fly-to
						if (!e.Description.empty())
							ImGui::TextDisabled("    %s", LD(e.Description).c_str());
					}
					if (nearby.empty())
						ImGui::TextDisabled(T("(none in the local database)"));
				}
				ImGui::EndChild();
			}

			// === AI briefing ===
			{

				switch (m_AIState)
				{
					case FetchState::Loading:
						ImGui::TextDisabled(T("AI briefing loading..."));
						break;
					case FetchState::Loaded:
						ImGui::Separator();
						ImGui::TextWrapped(T("AI briefing:"));
						if (!m_AIResult.Summary.empty())
							DrawLinkedText(m_AIResult.Summary, "aisum");
						for (size_t i = 0; i < m_AIResult.Events.size(); ++i)
						{
							const auto& b = m_AIResult.Events[i];
							char rowLabel[256];
							std::snprintf(rowLabel, sizeof(rowLabel),
								"%s  %s##ai%zu",
								FormatYear(b.Year).c_str(), b.Text.c_str(), i);
							// Resolve the AI bullet to a real entity (M59):
							// event bullets open the Event window, birth/death
							// bullets open the Biography; otherwise jump years.
							if (ImGui::Selectable(rowLabel))
							{
								int evIdx = -1;
								const auto& allEv = m_Events.All();
								for (int k = 0; k < (int)allEv.size(); ++k)
									if (allEv[k].Year == b.Year &&
									    b.Text.rfind(allEv[k].Name, 0) == 0)
									{ evIdx = k; break; }

								if (evIdx >= 0)
									SelectEvent(evIdx);   // full Event window + fly-to
								else
								{
									bool person = false;
									for (const auto& pr : m_People.All())
										if ((b.Year == pr.BirthYear || b.Year == pr.DeathYear) &&
										    b.Text.find(pr.Name) != std::string::npos)
										{
											PushNav();   // M117
											m_SelectedPersonName = pr.Name;
											m_Year = glm::clamp(b.Year, m_YearMin, m_YearMax);
											person = true;
											break;
										}
									if (!person)
										NavigateTo(civ, b.Year);
								}
							}
						}
						break;
					case FetchState::Failed:
						ImGui::Separator();
						ImGui::TextWrapped(T("AI briefing failed: %s"), m_AIResult.Error.c_str());
						break;
					case FetchState::Idle:
					default:
						break;
				}
			}

			// === Comparison basket + Favorites (M23/M24) ===
			ImGui::Separator();
			{
				bool inBasket = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Civ && b.Name == civ.Name) { inBasket = true; break; }
				if (inBasket) ImGui::TextDisabled(T("(in AI library)"));
				else if (ImGui::Button(T("Add to AI library##addciv")))
					AddToAskBasket({ BasketKind::Civ, civ.Name });

			}

			ImGui::Separator();
			// Live fetch button. (ImGui::BeginDisabled was added in 1.86; some
			// Hazel checkouts ship an older ImGui, so just hide the button
			// while a request is in flight.)

			switch (m_FetchState)
			{
				case FetchState::Loading:
					ImGui::TextDisabled(T("Loading..."));
					break;
				case FetchState::Loaded:
					ImGui::Separator();
					ImGui::TextWrapped(T("Wikipedia summary:"));
					DrawLinkedText(m_FetchResult.Extract, "wikiext");
					if (!m_FetchResult.PageUrl.empty())
						ImGui::TextWrapped("URL: %s", m_FetchResult.PageUrl.c_str());
					break;
				case FetchState::Failed:
					ImGui::Separator();
					ImGui::TextWrapped(T("Fetch failed: %s"), m_FetchResult.Error.c_str());
					break;
				case FetchState::Idle:
				default:
					break;
			}
		}
		else if (const SearchHit* wh = FindPinnedHit(m_SelectedHitName))
		{
			// M101: a web/AI entity that has no local counterpart. It sits at the
			// same level as a civilization in the fallback chain — it IS the
			// highest available abstraction for this subject.
			DrawWebHitInfo(*wh);
		}
		else if (m_SelectedEventIndex >= 0 &&
		         m_SelectedEventIndex < (int)m_Events.All().size() &&
		         m_SelectedCountryName.empty() && m_SelectedCityName.empty())
		{
			// M115: no civilization, country, city or person claims this spot —
			// the selected EVENT is the highest available layer, so it takes
			// the Information window.
			infoOwnsEvent = true;   // M118: the separate Event window would be a duplicate
			DrawEventInfoCard(m_Events.All()[m_SelectedEventIndex]);
		}
		else if (!m_SelectedCountryName.empty() || !m_SelectedCityName.empty() || m_HasLastClick)
		{
			// M96/M97: no historical polity here — walk UP the abstraction
			// hierarchy and show the highest available layer inline instead of an
			// empty panel: civilization -> country -> city. (Only when there is a
			// higher layer does the city stay in its own compact popup.)
			const Country* co = m_Countries.Find(m_SelectedCountryName);
			const City* fcity = nullptr;
			for (const auto& c : m_Cities.All())
				if (c.Name == m_SelectedCityName) { fcity = &c; break; }

			if (co)
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.35f, 0.86f, 0.80f, 1.0f));
				ImGui::TextWrapped("%s", LD(co->Name).c_str());
				ImGui::PopStyleColor();
				ImGui::TextDisabled(T("Present-day country (no historical polity at year %d)"), m_Year);
				DrawCountryFacts(*co);
				ImGui::Separator();
				if (ImGui::SmallButton(T("Open Wikipedia##fco")))
					OpenUrl(WikipediaSearchUrl(co->Name));
				ImGui::SameLine();
				{
					const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
					if (anBusy) UiBeginDisabled();        // M137: visible, disabled
					if (ImGui::SmallButton(T("Development##fco")) && !anBusy)
						RunAnalysisDispatch(co->Name);   // M115
					if (anBusy) UiEndDisabled();
				}
				ImGui::SameLine();
				bool inB = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Cnt && b.Name == co->Name) { inB = true; break; }
				if (inB) ImGui::TextDisabled(T("(in AI library)"));
				else if (ImGui::SmallButton(T("Add to AI library##fco")))
					AddToAskBasket({ BasketKind::Cnt, co->Name });
			}
			else if (fcity)
			{
				// City is the highest available layer — show it here in full.
				ImGui::TextDisabled(T("Place (no country/polity data here)"));
				ImGui::TextWrapped("%s", LD(fcity->Name).c_str());
				if (fcity->FoundedYear != 0)
					ImGui::TextDisabled(T("Founded %s"), FormatYear(fcity->FoundedYear).c_str());
				if (!fcity->Description.empty())
					DrawLinkedText(LD(fcity->Description), "fctydesc");
				ImGui::Separator();
				if (ImGui::SmallButton(T("Read here##fcty")))       OpenReader(fcity->Name);
				ImGui::SameLine();
				{
					const bool anBusy = m_AnalysisBusy;   // M138: snapshot (see ##civ)
					if (anBusy) UiBeginDisabled();        // M137: visible, disabled
					if (ImGui::SmallButton(T("Development##fcty")) && !anBusy)
						RunAnalysisDispatch(fcity->Name);   // M115
					if (anBusy) UiEndDisabled();
				}
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Open Wikipedia##fcty")))  OpenUrl(WikipediaSearchUrl(fcity->Name));
				if (ImGui::SmallButton(T("Street View##fcty")))
					OpenUrl(StreetViewUrl(fcity->Location.Latitude, fcity->Location.Longitude));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Google Maps##fcty")))
					OpenUrl(GoogleMapsUrl(fcity->Location.Latitude, fcity->Location.Longitude));
				ImGui::SameLine();
				bool inB = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Cty && b.Name == fcity->Name) { inB = true; break; }
				if (inB) ImGui::TextDisabled(T("(in AI library)"));
				else if (ImGui::SmallButton(T("Add to AI library##fcty")))
					AddToAskBasket({ BasketKind::Cty, fcity->Name });

				// M102: if this city came from the ingest layer, let the user
				// bless or drop it right here.
				DrawProvenance(fcity->Prov, IngestFile::Cities, fcity->Name, "fcty");
			}
			else
			{
				ImGui::TextWrapped(T("No civilization, country or city matches this point at year %d."), m_Year);
				ImGui::TextDisabled(T("(ocean or unclaimed territory)"));
			}
		}
		else
		{
			ImGui::TextDisabled(T("Click anywhere on the map to inspect it:"));
			ImGui::TextDisabled(T("civilization -> country -> city, whichever applies."));
		}

		DrawElementRelations();   // M142: horizontal + vertical, always on

		ImGui::End();   // end Information

		// ============================================================
		//  City info window (M21) — the city is the lowest abstraction, so it
		//  only gets its own popup when a HIGHER layer (civilization or country)
		//  is also selected. When the city is the top layer, it shows inline in
		//  the Information panel instead (M97).
		// ============================================================
		const bool cityHasUpper = m_Selected.has_value() ||
		                          (m_Countries.Find(m_SelectedCountryName) != nullptr);
		if (!m_SelectedCityName.empty() && cityHasUpper)
		{
			const City* city = nullptr;
			for (const auto& c : m_Cities.All())
				if (c.Name == m_SelectedCityName) { city = &c; break; }
			if (city)
			{
				placeAtClick(1);   // cascade below the Information window
				ImGui::Begin(T("City"));
				ImGui::TextWrapped("%s", LD(city->Name).c_str());
				if (city->FoundedYear != 0)
					ImGui::TextDisabled(T("Founded %s"), FormatYear(city->FoundedYear).c_str());
				DrawLinkedText(LD(city->Description), "ctydesc");
				if (!city->Keywords.empty())
				{
					ImGui::TextDisabled(T("Related:"));
					for (size_t i = 0; i < city->Keywords.size(); ++i)
					{
						const std::string& k = city->Keywords[i];
						const std::string lbl = k + "##ck" + std::to_string(i);
						if (ImGui::SmallButton(lbl.c_str()))
						{
							// Try to navigate to a matching civ; else stuff into search.
							bool jumped = false;
							for (const auto& c : m_Regions.All())
								if (c.Name == k) { NavigateTo(c, m_Year); jumped = true; break; }
							if (!jumped)
							{
								OpenReader(k);   // Wikipedia-style read, then back to the globe
							}
						}
						if ((i + 1) % 3 != 0 && i + 1 < city->Keywords.size())
							ImGui::SameLine();
					}
				}
				bool inBasket = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Cty && b.Name == city->Name) { inBasket = true; break; }
				ImGui::Separator();
				if (ImGui::Button(T("Street View")))
					OpenUrl(StreetViewUrl(city->Location.Latitude, city->Location.Longitude));
				ImGui::SameLine();
				if (ImGui::Button(T("Open in Google Maps##city")))
					OpenUrl(GoogleMapsUrl(city->Location.Latitude, city->Location.Longitude));
				if (ImGui::Button(T("Read here##city")))
					OpenReader(city->Name);
				ImGui::SameLine();
				if (ImGui::Button(T("Open Wikipedia##city")))
					OpenUrl(WikipediaSearchUrl(city->Name));
				ImGui::Separator();
				if (inBasket) ImGui::TextDisabled(T("(in AI library)"));
				else if (ImGui::Button(T("Add to AI library##addcity")))
					AddToAskBasket({ BasketKind::Cty, city->Name });
				ImGui::SameLine();
				if (ImGui::Button(T("Close"))) m_SelectedCityName.clear();
				ImGui::End();
			}
		}

		// (M96) The standalone "Country" popup was folded into the main
		// Information panel — country facts now show there as the fallback layer
		// when no historical polity is selected, so there's one place to look.

		// ============================================================
		//  Event window (M28) — event details + "most similar events".
		//  The similarity list is the compare-similarities-and-differences
		//  core: TF-IDF cosine over name/description/civ, top-5, clickable.
		// ============================================================
		if (m_SelectedEventIndex >= 0 && m_SelectedEventIndex < (int)m_Events.All().size() &&
		    !infoOwnsEvent)   // M118: the Information window already shows THIS event
		{
			const HistoricalEvent& ev = m_Events.All()[m_SelectedEventIndex];
			placeAtClick(3);   // anchored slot / click cascade
			ImGui::Begin(T("Event"));
			ImGui::TextWrapped("%s", LD(ev.Name).c_str());
			ImGui::TextDisabled("%s", FormatYear(ev.Year).c_str());
			if (!ev.Kind.empty() && ev.Kind != "event")
			{
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.42f, 1.0f), "[%s]", ev.Kind.c_str());
			}
			if (!ev.CivName.empty())
				ImGui::TextDisabled(T("Civilization: %s"), LD(ev.CivName).c_str());
			if (ev.FromAi)
				ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
					T("AI-generated - verify before citing."));

			// Context bar (M53): this event inside its civilization's era.
			if (!ev.CivName.empty())
				for (const auto& c : m_Regions.All())
					if (c.Name == ev.CivName)
					{
						std::vector<std::pair<int, std::string>> ticks;
						for (const auto& e2 : m_Events.All())
							if (e2.CivName == c.Name)
								ticks.push_back({ e2.Year, LD(e2.Name) });
						DrawEntityTimeline("##evtl", c.FirstYear(), c.LastYear(), ticks);
						break;
					}

			ImGui::Separator();
			DrawLinkedText(LD(ev.Description), "evdesc");   // every word links to the Reader

			// === People chips (M33) — anyone mentioned in this event is one
			// click away from their full life story (Biography window).
			{
				const auto mentioned = PersonsMentionedIn(ev.Name + " " + ev.Description);
				if (!mentioned.empty())
				{
					ImGui::Spacing();
					ImGui::TextDisabled(T("People:"));
					for (size_t i = 0; i < mentioned.size(); ++i)
					{
						const HistoricalPerson* pr = mentioned[i];
						std::string lbl = pr->Name;
						if (!pr->AlternateName.empty())
							lbl += "  " + pr->AlternateName;
						lbl += "##evp" + std::to_string(i);
						ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.42f, 0.28f, 0.55f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.58f, 0.40f, 0.75f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.70f, 0.50f, 0.90f, 1.0f));
						if (ImGui::SmallButton(lbl.c_str()))
						{
							PushNav();   // M117
							m_SelectedPersonName = pr->Name;   // opens Biography
						}
						ImGui::PopStyleColor(3);
						if ((i + 1) % 2 != 0 && i + 1 < mentioned.size())
							ImGui::SameLine();
					}
				}
			}

			// External links + in-app Reader + AI.
			ImGui::Separator();
			if (ImGui::SmallButton(T("Read here##ev")))
				OpenReader(ev.Name);
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open Wikipedia##ev")))
				OpenUrl(WikipediaSearchUrl(ev.Name));
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open in Google Maps##ev")))
				OpenUrl(GoogleMapsUrl(ev.Location.Latitude, ev.Location.Longitude));
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Street View##ev")))
				OpenUrl(StreetViewUrl(ev.Location.Latitude, ev.Location.Longitude));

			// Basket.
			{
				bool inBasket = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Evt && b.Name == ev.Name) { inBasket = true; break; }
				ImGui::Separator();
				if (inBasket) ImGui::TextDisabled(T("(in AI library)"));
				else if (ImGui::Button(T("Add to AI library##ev")))
					AddToAskBasket({ BasketKind::Evt, ev.Name });
			}

			// M102: ingested events (incl. policies) are editable here.
			DrawProvenance(ev.Prov, IngestFile::Events, ev.Name, "ev");

			// Most similar events across the whole globe + timeline.
			ImGui::Separator();
			ImGui::Text(T("Most similar events:"));
			const auto similar = m_Similarity.TopSimilar(m_SelectedEventIndex, 5);
			if (similar.empty())
				ImGui::TextDisabled(T("(no strong matches in the database)"));
			for (size_t i = 0; i < similar.size(); ++i)
			{
				const auto& m = similar[i];
				const HistoricalEvent& se = m_Events.All()[m.EventIndex];
				char row[320];
				std::snprintf(row, sizeof(row), "%3.0f%%  %s  (%s)##sim%zu",
					m.Score * 100.0f, LD(se.Name).c_str(), FormatYear(se.Year).c_str(), i);
				if (ImGui::Selectable(row))
				{
					SelectEvent(m.EventIndex);
					break;   // selection changed; similar[] is now stale
				}
				if (ImGui::IsItemHovered() && !se.Description.empty())
					ImGui::SetTooltip("%s", LD(se.Description).c_str());
			}
			ImGui::TextDisabled(T("Click a match to fly there and compare."));

			ImGui::Separator();
			if (ImGui::Button(T("Close##ev"))) m_SelectedEventIndex = -1;
			ImGui::End();
		}

		// ============================================================
		//  Reader window (M32) — full Wikipedia article, in-app.
		//  Fetched over WinHTTP; no external browser needed.
		// ============================================================
		if (m_ShowReader)
		{
			ImGui::SetNextWindowSize(ImVec2(540.0f, 520.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Reader"), &m_ShowReader);

			if (m_ReaderHistory.empty())
				ImGui::TextDisabled(T("<- Back"));
			else if (ImGui::SmallButton((std::string(T("<- Back")) + "##rdback").c_str()))
				ReaderBack();
			ImGui::SameLine();
			if (!m_ReaderHistory.empty())
			{
				ImGui::TextDisabled(T("(history: %zu)"), m_ReaderHistory.size());
				ImGui::SameLine();
			}
			ImGui::TextDisabled(T("Search: %s"), m_ReaderQuery.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Ask AI##rd")))
				OpenAskAI(m_ReaderQuery);
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open in browser##rd")))
				OpenUrl(WikipediaSearchUrl(m_ReaderQuery));

			// M103: read an article, then pull its entities onto the globe.
			// Only meaningful once the text has actually arrived.
			if (m_ReaderState == FetchState::Loaded && !m_ReaderResult.Text.empty())
			{
				ImGui::SameLine();
				if (m_ExtractBusy)
				{
					ImGui::TextDisabled(T("extracting..."));
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Stop##ex")) && m_Extractor)
					{
						m_Extractor->Stop();
						m_ExtractBusy = false;
					}
				}
				else if (ImGui::SmallButton(T("Extract entities##rd")))
				{
					ExtractFromReader();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(T("Find the people, countries, policies and events\n"
					                    "in this article. The model picks them; Wikidata\n"
					                    "supplies every coordinate and date."));

				// M107: annotate the article from DATA alone — its wikilinks and
				// Wikidata claims. Entities light up in the text, colour-coded,
				// click to navigate. No API key needed.
				ImGui::SameLine();
				if (m_AnnotateBusy)
				{
					ImGui::TextDisabled(T("annotating..."));
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Stop##ann")) && m_WebGraph)
					{
						m_WebGraph->Stop();
						m_AnnotateBusy = false;
						m_AnnotateStatus.clear();
					}
				}
				else if (m_AnnotatedTitle == m_ReaderResult.Title && !m_ReaderEntities.empty())
				{
					ImGui::TextDisabled(T("(%zu entities lit)"), m_ReaderEntities.size());
				}
				else if (ImGui::SmallButton(T("Annotate##rd")))
				{
					AnnotateReader();
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(T("Colour every entity this article links to, using\n"
					                    "Wikipedia's own links + Wikidata types. Person =\n"
					                    "purple, country = teal, event = gold, policy =\n"
					                    "orange, city = cyan. Click one to navigate. No AI."));
			}
			if (!m_ExtractStatus.empty())
				ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.95f, 1.0f), "%s", m_ExtractStatus.c_str());
			if (!m_AnnotateStatus.empty())
				ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.95f, 1.0f), "%s", m_AnnotateStatus.c_str());

			ImGui::Separator();

			switch (m_ReaderState)
			{
				case FetchState::Loading:
					ImGui::TextDisabled(T("Fetching article..."));
					break;
				case FetchState::Failed:
					ImGui::TextWrapped("%s", m_ReaderResult.Error.c_str());
					break;
				case FetchState::Loaded:
				{
					ImGui::SetWindowFontScale(1.15f);
					ImGui::TextWrapped("%s", m_ReaderResult.Title.c_str());
					ImGui::SetWindowFontScale(1.0f);
					ImGui::TextDisabled(T("Source: Wikipedia (CC BY-SA)"));
					ImGui::Separator();
					if (ImGui::BeginChild("##rdbody", ImVec2(0.0f, 0.0f), false))
					{
						// Every word of the article is itself a link — click
						// any term to chain into a new Reader search.
						DrawLinkedText(m_ReaderResult.Text, "rdbody");
					}
					ImGui::EndChild();
					break;
				}
				case FetchState::Idle:
				default:
					ImGui::TextDisabled(T("Click 'Read here' on any civilization, event,"));
					ImGui::TextDisabled(T("city, or person to load its article."));
					break;
			}
			ImGui::End();
		}

		// ============================================================
		//  Ask AI window (M141) — THE ask system, replacing the Simiducer.
		//  The bracket collects materials ("+ Ask AI" on any entity); the
		//  AI answers grounded on the materials + the local databases,
		//  keeps the conversation, and may draw on the globe ([[VIZ]]).
		// ============================================================
		if (m_ShowAskAI)
		{
			ImGui::SetNextWindowSize(ImVec2(470.0f, 500.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Ask AI"), &m_ShowAskAI);

			// --- The materials bracket ---
			ImGui::TextDisabled(T("materials: %zu"), m_Basket.size());
			if (!m_Basket.empty())
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Empty##askbk")))
					m_Basket.clear();
			}
			{
				int removeIdx = -1;
				for (int i = 0; i < (int)m_Basket.size(); ++i)
				{
					ImGui::PushID(i);
					if (ImGui::SmallButton("x##askbx")) removeIdx = i;
					ImGui::SameLine();
					ImGui::TextWrapped("%s", LD(m_Basket[i].Name).c_str());
					ImGui::PopID();
				}
				if (removeIdx >= 0)
					m_Basket.erase(m_Basket.begin() + removeIdx);
			}
			ImGui::Separator();

			// --- The conversation ---
			if (!m_CmpChat.empty())
			{
				const float chatH = std::min(300.0f,
					60.0f + (float)m_CmpChat.size() * 70.0f);
				ImGui::BeginChild("askchat", ImVec2(0.0f, chatH), true);
				const bool stickBottom =
					ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 24.0f;
				int chatIdx = 0;
				for (const auto& msg : m_CmpChat)
				{
					if (msg.FromUser)
					{
						ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.0f),
							"%s", T("You:"));
						ImGui::SameLine();
						ImGui::TextWrapped("%s", msg.Text.c_str());
					}
					else
					{
						ImGui::TextColored(ImVec4(0.45f, 0.75f, 0.95f, 1.0f),
							"%s", T("AI:"));
						DrawLinkedText(msg.Text,
							("askchat" + std::to_string(chatIdx)).c_str());
					}
					ImGui::Spacing();
					++chatIdx;
				}
				if (m_AskState == FetchState::Loading)
					ImGui::TextDisabled("%s", T("Thinking..."));
				if (stickBottom)
					ImGui::SetScrollHereY(1.0f);
				ImGui::EndChild();
			}
			else if (m_AskState == FetchState::Loading)
				ImGui::TextDisabled("%s", T("Thinking..."));

			// --- Ask ---
			ImGui::PushItemWidth(-70.0f);
			const bool go = ImGui::InputTextWithHint("##aiq",
				T("Ask anything - the materials and the database ground the answer."),
				m_AskAIBuf, sizeof(m_AskAIBuf), ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::PopItemWidth();
			ImGui::SameLine();
			if ((ImGui::Button(T("Ask")) || go) && m_AskAIBuf[0] != '\0')
			{
				RunAsk(m_AskAIBuf);
				m_AskAIBuf[0] = '\0';   // sent — the transcript holds it now
			}
			if (!m_LlmAsk || !m_LlmAsk->Configured())
				ImGui::TextDisabled("%s", T("(offline report - configure AI in Settings for synthesis)"));
			if (!m_CmpChat.empty() && ImGui::SmallButton(T("Clear chat##ask")))
			{
				m_CmpChat.clear();
				// Orphan any in-flight reply; don't stay "Thinking...".
				m_CmpToken.fetch_add(1, std::memory_order_relaxed);
				m_AskState = FetchState::Idle;
			}
			if (!m_VizMarks.empty() || !m_VizLinks.empty())
			{
				ImGui::Checkbox(T("AI viz on globe##ask"), &m_ShowVizOverlay);
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Clear##aiviz2")))
				{
					m_VizMarks.clear();
					m_VizLinks.clear();
				}
			}

			// --- Routing chips (M128): the offline retrieval judged what the
			// last question calls for; one click hands it to the right engine.
			if (m_AskAIAnswer.Ok && !m_AskAIAnswer.Topic.empty() &&
			    (m_AskAIAnswer.SuggestAnalysis || m_AskAIAnswer.SuggestPerspectives))
			{
				ImGui::Separator();
				if (m_AskAIAnswer.SuggestAnalysis && !m_AnalysisBusy)
				{
					const std::string lbl = std::string(T("Analyze")) + ": " +
						m_AskAIAnswer.Topic + "##aisga";
					if (ImGui::SmallButton(lbl.c_str()))
						RunAnalysisDispatch(m_AskAIAnswer.Topic);
					ImGui::SameLine();
				}
				if (m_AskAIAnswer.SuggestPerspectives && !m_PerspBusy)
				{
					const std::string lbl = std::string(T("Judge both sides")) + ": " +
						m_AskAIAnswer.Topic + "##aisgp";
					if (ImGui::SmallButton(lbl.c_str()))
					{
						// The last question becomes the intent.
						std::string lastQ;
						for (auto it = m_CmpChat.rbegin(); it != m_CmpChat.rend(); ++it)
							if (it->FromUser) { lastQ = it->Text; break; }
						std::snprintf(m_PerspIntentBuf, sizeof(m_PerspIntentBuf),
							"%s", lastQ.c_str());
						RunPerspectives(m_AskAIAnswer.Topic);
					}
				}
				ImGui::Spacing();
			}

			// --- Related events from the offline retrieval ---
			if (m_AskAIAnswer.Ok && !m_AskAIAnswer.EventRefs.empty())
			{
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("Related events:"));
				for (size_t i = 0; i < m_AskAIAnswer.EventRefs.size(); ++i)
				{
					const int idx = m_AskAIAnswer.EventRefs[i];
					if (idx < 0 || idx >= (int)m_Events.All().size()) continue;
					const auto& e = m_Events.All()[idx];
					char row[288];
					std::snprintf(row, sizeof(row), "%s  %s##air%zu",
						FormatYear(e.Year).c_str(), LD(e.Name).c_str(), i);
					if (ImGui::Selectable(row))
					{
						SelectEvent(idx);
						break;   // selection may reorder state
					}
				}
			}

			// --- Ask AI -> Notes (M60): save the conversation, with the
			// user's own thoughts attached. ---
			ImGui::Separator();
			ImGui::PushItemWidth(-1.0f);
			ImGui::InputTextWithHint("##asknote", T("Your thoughts..."),
				m_CmpNoteBuf, sizeof(m_CmpNoteBuf));
			ImGui::PopItemWidth();
			if (!m_CmpChat.empty() && ImGui::Button(T("Add to notes##ask")))
			{
				std::string title = "Ask AI";
				if (!m_Basket.empty())
					title += ": " + m_Basket.front().Name;
				else
					for (const auto& m : m_CmpChat)
						if (m.FromUser) { title += ": " + m.Text; break; }
				if (title.size() > 80) { title.resize(80); title += "..."; }

				std::string body;
				for (const auto& msg : m_CmpChat)
					body += std::string(msg.FromUser ? T("You:") : T("AI:"))
					     + " " + msg.Text + "\n\n";
				while (!body.empty() && body.back() == '\n') body.pop_back();
				if (m_CmpNoteBuf[0] != '\0')
				{
					body += "\n\n";
					body += T("My thoughts:");
					body += "\n";
					body += m_CmpNoteBuf;
				}

				m_NoteSel = m_NotesStore.Add(title, m_Year, "Ask AI");
				m_NotesStore.All()[m_NoteSel].Text = body;
				m_NoteLoadedSel = -1;
				m_ShowNotes = true;
				m_NotesStore.Save(kNotesPath);
				m_CmpNoteBuf[0] = '\0';
			}
			ImGui::End();
		}

		// ============================================================
		//  Analysis window (M134) — the analysis engine's own surface.
		//  Horizontal countries, vertical chains, timeline, view modes,
		//  comparison — everything DrawAnalysisInfo offers, independent of
		//  what the Information window is showing.
		// ============================================================
		// ============================================================
		//  Analyze bracket window (M137) — the analysis engine's own
		//  Simiducer-style collection, on its OWN surface (separate from
		//  the Analysis result window). Every Analyze click files its
		//  topic here; click an entry to bring its analysis back (instant
		//  when the result was kept), x to drop it.
		// ============================================================
		if (m_ShowAnalyzeBracket)
		{
			ImGui::SetNextWindowSize(ImVec2(320.0f, 260.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Analyze bracket###AnBracket"), &m_ShowAnalyzeBracket);
			ImGui::TextDisabled(T("bracket: %zu"), m_AnalyzeBracket.size());
			if (!m_AnalyzeBracket.empty())
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Empty##anbrk")))
				{
					m_AnalyzeBracket.clear();
					m_AnalyzeSel = -1;
					SaveAnalyzeBracket();   // M138: removals persist too
				}
			}
			ImGui::Separator();
			if (m_AnalyzeBracket.empty())
				ImGui::TextDisabled("%s", T("Empty. Click Analyze on any event, person,\ncivilization or search result to collect it here."));
			int removeIdx = -1;
			for (int i = 0; i < (int)m_AnalyzeBracket.size(); ++i)
			{
				ImGui::PushID(i);
				if (ImGui::SmallButton("x##anbrx")) removeIdx = i;
				ImGui::SameLine();
				const bool cur = (i == m_AnalyzeSel);
				std::string lbl = LD(m_AnalyzeBracket[i].Topic);
				if (cur && m_AnalysisBusy)
					lbl += T(" (analyzing...)");
				else if (!m_AnalyzeBracket[i].Result.Ok && !cur)
					lbl += T(" (not run yet)");
				if (ImGui::Selectable(lbl.c_str(), cur) && !m_AnalysisBusy)
				{
					// M139: clicking a message is what OPENS the result window.
					if (cur)
						m_ShowAnalysisWin = true;
					else if (m_AnalyzeBracket[i].Result.Ok)
					{
						// Instant flip — the result was kept. (Stash the
						// outgoing result BEFORE re-pointing the selection.)
						StashCurrentAnalysis();
						m_AnalyzeSel       = i;
						m_AnalysisResult   = m_AnalyzeBracket[i].Result;
						m_AnalysisChainSel = -1;
						m_AnalysisStatus.clear();
						std::snprintf(m_AnalysisTopicBuf, sizeof(m_AnalysisTopicBuf),
							"%s", m_AnalyzeBracket[i].Topic.c_str());
						m_ShowAnalysisWin  = true;   // information shows THERE
					}
					else
					{
						// Never finished — run it now. Dispatch stashes the
						// outgoing result and re-selects this entry itself.
						RunAnalysisDispatch(m_AnalyzeBracket[i].Topic);
						m_ShowAnalysisWin = true;    // watch it arrive
					}
				}
				ImGui::PopID();
			}
			if (removeIdx >= 0)
			{
				m_AnalyzeBracket.erase(m_AnalyzeBracket.begin() + removeIdx);
				if (m_AnalyzeSel == removeIdx)      m_AnalyzeSel = -1;
				else if (m_AnalyzeSel > removeIdx)  --m_AnalyzeSel;
				SaveAnalyzeBracket();   // M138: removals persist too
			}
			ImGui::End();
		}

		if (m_ShowAnalysisWin)
		{
			ImGui::SetNextWindowSize(ImVec2(540.0f, 580.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Analysis###AnWin"), &m_ShowAnalysisWin);

			// M137: one-click hop to the collection this result belongs to.
			if (!m_AnalyzeBracket.empty())
			{
				if (ImGui::SmallButton(T("Bracket##anwin")))
					m_ShowAnalyzeBracket = !m_ShowAnalyzeBracket;
				ImGui::SameLine();
				ImGui::TextDisabled("%d", (int)m_AnalyzeBracket.size());
			}

			if (m_AnalysisBusy)
				ImGui::TextDisabled("%s", T("Thinking..."));
			if (!m_AnalysisStatus.empty())
				ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.4f, 1.0f), "%s",
					m_AnalysisStatus.c_str());
			if (m_AnalysisResult.Ok)
				DrawAnalysisInfo();
			else if (!m_AnalysisBusy)
				ImGui::TextDisabled("%s", T("Run Analyze on any event, person or search result."));
			ImGui::End();
		}

		// ============================================================
		//  Perspectives window (M127) — the affair's LEFT vs RIGHT.
		//  The AI splits the affair into two opposing sides along the
		//  user's intent; every piece of evidence is a Wikipedia-grounded
		//  entity (M104 funnel), listed per side and drawn on the globe.
		// ============================================================
		if (m_ShowPersp)
		{
			ImGui::SetNextWindowSize(ImVec2(540.0f, 470.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Perspectives"), &m_ShowPersp);

			ImGui::TextDisabled("%s", T("Intent - how to split it (who benefits? who supports?)"));
			ImGui::PushItemWidth(-1.0f);
			ImGui::InputTextWithHint("##perspintent",
				T("supporters vs opponents (default)"),
				m_PerspIntentBuf, sizeof(m_PerspIntentBuf));
			ImGui::PopItemWidth();
			if (!m_PerspTopic.empty() && !m_PerspBusy)
			{
				if (ImGui::SmallButton(T("Re-judge##persp")))
					RunPerspectives(m_PerspTopic);
				ImGui::SameLine();
				ImGui::TextDisabled("%s", m_PerspTopic.c_str());
			}
			if (m_PerspBusy)
				ImGui::TextDisabled("%s", T("Thinking..."));
			else if (!m_PerspStatus.empty())
				ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", m_PerspStatus.c_str());

			if (m_Persp.Ok)
			{
				ImGui::Separator();
				ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", m_Persp.Topic.c_str());
				if (!m_Persp.Intent.empty())
					ImGui::TextDisabled(T("intent: %s"), m_Persp.Intent.c_str());
				ImGui::Checkbox(T("Show on globe##persp"), &m_ShowPerspViz);

				// The balance of evidence: total weight per side.
				float wa = 0.0f, wb = 0.0f;
				int   na = 0,    nb = 0;
				for (const auto& e : m_Persp.Evidence)
				{
					if (e.Side == 1)      { wa += e.Weight; ++na; }
					else if (e.Side == 2) { wb += e.Weight; ++nb; }
				}
				const float tot = (wa + wb) > 0.001f ? (wa + wb) : 1.0f;
				char ovA[160], ovB[160];
				std::snprintf(ovA, sizeof(ovA), "%s  (%d)", m_Persp.SideA.c_str(), na);
				std::snprintf(ovB, sizeof(ovB), "%s  (%d)", m_Persp.SideB.c_str(), nb);
				ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.68f, 0.25f, 1.0f));
				ImGui::ProgressBar(wa / tot, ImVec2(-1.0f, 0.0f), ovA);
				ImGui::PopStyleColor();
				ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.30f, 0.50f, 0.90f, 1.0f));
				ImGui::ProgressBar(wb / tot, ImVec2(-1.0f, 0.0f), ovB);
				ImGui::PopStyleColor();

				// Save-all (when auto-save is off) — evidence is data too.
				if (!m_SearchAutoSave)
				{
					int savable = 0;
					for (const auto& e : m_Persp.Evidence)
						if (e.Hit.Persistable() && !e.Hit.Saved) ++savable;
					if (savable > 0 && ImGui::SmallButton(T("Save all##persp")))
					{
						std::vector<SearchHit> hs;
						hs.reserve(m_Persp.Evidence.size());
						for (const auto& e : m_Persp.Evidence) hs.push_back(e.Hit);
						SaveHitsChecked(hs);
						for (size_t i = 0; i < hs.size(); ++i)
							m_Persp.Evidence[i].Hit.Saved = hs[i].Saved;
					}
				}

				ImGui::Separator();
				ImGui::Columns(2, "##perspcols", true);
				ImGui::TextColored(ImVec4(0.95f, 0.78f, 0.30f, 1.0f), "%s", m_Persp.SideA.c_str());
				ImGui::NextColumn();
				ImGui::TextColored(ImVec4(0.35f, 0.60f, 0.95f, 1.0f), "%s", m_Persp.SideB.c_str());
				ImGui::NextColumn();
				ImGui::Separator();

				int pi = 0;
				for (auto& e : m_Persp.Evidence)
				{
					if (e.Side != 1 && e.Side != 2) continue;
					if (e.Side == 2) ImGui::NextColumn();
					ImGui::PushID(pi++);

					// M124 rule: action button first, then the clickable name.
					if (!m_SearchAutoSave && e.Hit.Persistable() && !e.Hit.Saved)
					{
						if (ImGui::SmallButton(T("Save##pev")))
						{
							std::vector<SearchHit> one{ e.Hit };
							SaveHitsChecked(one);   // M108
							e.Hit.Saved = one[0].Saved;
						}
						ImGui::SameLine();
					}
					char pct[16];
					std::snprintf(pct, sizeof(pct), "%3.0f%%  ", e.Weight * 100.0f);
					std::string lbl = std::string(pct) + e.Hit.Title;
					if (e.Hit.Year != INT_MIN) lbl += "  (" + FormatYear(e.Hit.Year) + ")";
					if (!e.Hit.HasCoords)      lbl += "  " + std::string(T("(no location)"));
					if (e.Hit.Saved)           lbl += "  [saved]";
					lbl += "##pev";
					if (ImGui::Selectable(lbl.c_str()))
						NavigateToHit(e.Hit);
					if (!e.Claim.empty())
					{
						ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetColumnWidth() - 16.0f);
						ImGui::TextDisabled("   %s", e.Claim.c_str());
						ImGui::PopTextWrapPos();
					}
					ImGui::Spacing();

					ImGui::PopID();
					if (e.Side == 2) ImGui::NextColumn();
					else { ImGui::NextColumn(); ImGui::NextColumn(); }
				}
				ImGui::Columns(1);
				ImGui::TextDisabled("%s", T("Click evidence to fly there; gold = left, blue = right."));
			}
			ImGui::End();
		}


		// ============================================================
		//  Biography window (M26) — full life story of a person.
		// ============================================================
		if (!m_SelectedPersonName.empty())
		{
			const HistoricalPerson* p = nullptr;
			for (const auto& pr : m_People.All())
				if (pr.Name == m_SelectedPersonName) { p = &pr; break; }
			if (p)
			{
				placeAtClick(2);   // cascade further
				ImGui::Begin(T("Biography"));
				ImGui::TextWrapped("%s", p->Name.c_str());
				if (!p->AlternateName.empty())
					ImGui::TextDisabled("%s", p->AlternateName.c_str());
				ImGui::TextDisabled("%s -- %s",
					FormatYear(p->BirthYear).c_str(),
					FormatYear(p->DeathYear).c_str());
				if (!p->CivName.empty())
					ImGui::TextDisabled(T("Affiliated: %s"), LD(p->CivName).c_str());
				if (p->FromAi)
					ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
						T("AI-generated - verify before citing."));

				// Life-progress bar (M53): birth → death, life events as ticks.
				{
					std::vector<std::pair<int, std::string>> ticks;
					for (const auto& le : p->Timeline)
						ticks.push_back({ le.Year, le.Text });
					DrawEntityTimeline("##biotlbar", p->BirthYear, p->DeathYear, ticks);
				}

				ImGui::Separator();
				DrawLinkedText(p->Description, "biodesc");

				// External links + in-app Reader + AI.
				ImGui::Separator();
				if (ImGui::SmallButton(T("Read here##bio")))
					OpenReader(p->Name);
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Open Wikipedia##bio")))
					OpenUrl(p->WikipediaUrl.empty() ? WikipediaSearchUrl(p->Name) : p->WikipediaUrl);
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Birthplace on Maps")))
					OpenUrl(GoogleMapsUrl(p->BirthPlace.Latitude, p->BirthPlace.Longitude));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Street View birthplace")))
					OpenUrl(StreetViewUrl(p->BirthPlace.Latitude, p->BirthPlace.Longitude));
				// M97: persons can go in the comparison basket too.
				{
					bool inB = false;
					for (const auto& b : m_Basket)
						if (b.Kind == BasketKind::Per && b.Name == p->Name) { inB = true; break; }
					if (inB) ImGui::TextDisabled(T("(in AI library)"));
					else if (ImGui::SmallButton(T("Add to AI library##bio")))
						AddToAskBasket({ BasketKind::Per, p->Name });
				}

				// M102: ingested people are editable here.
				DrawProvenance(p->Prov, IngestFile::Persons, p->Name, "bio");

				// Full timeline — each row is clickable and jumps the year slider.
				ImGui::Separator();
				ImGui::Text(T("Timeline:"));
				if (ImGui::BeginChild("##biotl", ImVec2(0.0f, 220.0f), true))
				{
					for (size_t i = 0; i < p->Timeline.size(); ++i)
					{
						const auto& le = p->Timeline[i];
						char row[512];
						std::snprintf(row, sizeof(row), "%s -- %s##bt%zu",
							FormatYear(le.Year).c_str(), le.Text.c_str(), i);
						if (ImGui::Selectable(row))
						{
							m_Year = le.Year;
							// Fly-to
							m_OrbitCamera.SetTargetYaw(p->BirthPlace.Longitude);
							m_OrbitCamera.SetTargetPitch(glm::clamp(p->BirthPlace.Latitude, -75.0f, 75.0f));
							m_OrbitCamera.SetTargetDistance(150.0f);
						}
					}
					if (p->Timeline.empty())
						ImGui::TextDisabled(T("(no timeline entries)"));
				}
				ImGui::EndChild();

				// Keyword chips — click to search / navigate.
				if (!p->Keywords.empty())
				{
					ImGui::Separator();
					ImGui::TextDisabled(T("Related:"));
					for (size_t i = 0; i < p->Keywords.size(); ++i)
					{
						const std::string& k = p->Keywords[i];
						const glm::vec3 chipCol = ColorForCiv(k);
						ImGui::PushStyleColor(ImGuiCol_Button,
							ImVec4(chipCol.r * 0.55f, chipCol.g * 0.55f, chipCol.b * 0.55f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
							ImVec4(chipCol.r * 0.85f, chipCol.g * 0.85f, chipCol.b * 0.85f, 1.0f));
						ImGui::PushStyleColor(ImGuiCol_ButtonActive,
							ImVec4(chipCol.r, chipCol.g, chipCol.b, 1.0f));
						const std::string lbl = k + "##pk" + std::to_string(i);
						if (ImGui::SmallButton(lbl.c_str()))
						{
							bool jumped = false;
							for (const auto& c : m_Regions.All())
								if (c.Name == k) { NavigateTo(c, m_Year); jumped = true; break; }
							if (!jumped)
								OpenReader(k);   // Wikipedia-style read, then back to the globe
						}
						ImGui::PopStyleColor(3);
						if ((i + 1) % 3 != 0 && i + 1 < p->Keywords.size())
							ImGui::SameLine();
					}
				}

				ImGui::Separator();
				if (ImGui::Button(T("Close##bio"))) m_SelectedPersonName.clear();
				ImGui::End();
			}
		}

		// ============================================================
		//  Notes window (M44) — study notes with year/selection context.
		// ============================================================
		if (m_ShowNotes)
		{
			ImGui::SetNextWindowSize(ImVec2(480.0f, 380.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Notes"), &m_ShowNotes);

			// New note captures the current year + whatever is selected.
			if (ImGui::Button(T("New note")))
			{
				std::string ctx;
				if (m_SelectedEventIndex >= 0 &&
				    m_SelectedEventIndex < (int)m_Events.All().size())
					ctx = m_Events.All()[m_SelectedEventIndex].Name;
				else if (!m_SelectedPersonName.empty()) ctx = m_SelectedPersonName;
				else if (!m_SelectedCityName.empty())   ctx = m_SelectedCityName;
				else if (m_Selected.has_value())        ctx = m_Selected->Civ.Name;

				const std::string title = ctx.empty()
					? FormatYear(m_Year)
					: ctx + "  (" + FormatYear(m_Year) + ")";
				m_NoteSel       = m_NotesStore.Add(title, m_Year, ctx);
				m_NoteLoadedSel = -1;   // force buffer reload below
				m_NotesStore.Save(kNotesPath);
			}

			// Left: note list.
			if (ImGui::BeginChild("##notelist", ImVec2(170.0f, 0.0f), true))
			{
				auto& notes = m_NotesStore.All();
				for (int i = 0; i < (int)notes.size(); ++i)
				{
					char lbl[160];
					std::snprintf(lbl, sizeof(lbl), "%s##note%d", notes[i].Title.c_str(), i);
					if (ImGui::Selectable(lbl, i == m_NoteSel))
						m_NoteSel = i;
				}
				if (notes.empty())
					ImGui::TextDisabled("%s", T("(no notes yet)"));
			}
			ImGui::EndChild();
			ImGui::SameLine();

			// Right: editor for the selected note.
			if (ImGui::BeginChild("##noteedit", ImVec2(0.0f, 0.0f), true))
			{
				auto& notes = m_NotesStore.All();
				if (m_NoteSel >= 0 && m_NoteSel < (int)notes.size())
				{
					Note& note = notes[m_NoteSel];
					if (m_NoteLoadedSel != m_NoteSel)
					{
						std::snprintf(m_NoteTitleBuf, sizeof(m_NoteTitleBuf), "%s", note.Title.c_str());
						std::snprintf(m_NoteTextBuf,  sizeof(m_NoteTextBuf),  "%s", note.Text.c_str());
						m_NoteLoadedSel = m_NoteSel;
					}

					ImGui::PushItemWidth(-1.0f);
					if (ImGui::InputText("##ntitle", m_NoteTitleBuf, sizeof(m_NoteTitleBuf)))
						note.Title = m_NoteTitleBuf;
					ImGui::PopItemWidth();

					if (!note.Context.empty())
						ImGui::TextDisabled("%s - %s", note.Context.c_str(), FormatYear(note.Year).c_str());
					else
						ImGui::TextDisabled("%s", FormatYear(note.Year).c_str());
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Jump to year")))
						m_Year = glm::clamp(note.Year, m_YearMin, m_YearMax);

					if (ImGui::InputTextMultiline("##ntext", m_NoteTextBuf, sizeof(m_NoteTextBuf),
							ImVec2(-1.0f, -30.0f)))
						note.Text = m_NoteTextBuf;

					if (ImGui::SmallButton(T("Delete")))
					{
						m_NotesStore.Remove(m_NoteSel);
						m_NoteSel = m_NoteLoadedSel = -1;
						m_NotesStore.Save(kNotesPath);
					}
				}
				else
					ImGui::TextDisabled("%s", T("Select or create a note."));
			}
			ImGui::EndChild();
			ImGui::End();
		}

		// M102: the AI-key prompt, and the deferred ingest deletion. Both must
		// run after every window has drawn — the modal so it layers on top, the
		// removal so it never erases a record another window still references.
		DrawAiKeyModal();
		ApplyPendingRemove();

		// Click-point placement is a one-frame directive (M51).
		m_PlaceAtClick = false;

		// Loading splash (M69) — drawn last so it sits above everything and
		// blocks input until the world data is ready, then fades out.
		DrawLoadingOverlay();
	}

	void HistoricalMapLayer::OnEvent(Hazel::Event& e)
	{
		// Ignore input while the loading splash is up and data isn't loaded yet
		// (M69) — the handlers below assume the databases exist.
		if (!m_Initialized)
			return;

		// With ImGuiLayer blocking disabled (M57), guard the flat-map camera
		// ourselves: don't zoom it while the mouse is over UI (resize events
		// always pass through).
		if (!ImGui::GetIO().WantCaptureMouse ||
		    e.GetEventType() == Hazel::EventType::WindowResize)
			m_CameraController.OnEvent(e);

		Hazel::EventDispatcher dispatcher(e);
		dispatcher.Dispatch<Hazel::MouseButtonPressedEvent>(
			HZ_BIND_EVENT_FN(HistoricalMapLayer::OnMouseButtonPressed));
		dispatcher.Dispatch<Hazel::MouseScrolledEvent>(
			HZ_BIND_EVENT_FN(HistoricalMapLayer::OnMouseScrolled));
		dispatcher.Dispatch<Hazel::WindowResizeEvent>(
			HZ_BIND_EVENT_FN(HistoricalMapLayer::OnWindowResize));
		dispatcher.Dispatch<Hazel::KeyPressedEvent>(
			HZ_BIND_EVENT_FN(HistoricalMapLayer::OnKeyPressed));
	}

	bool HistoricalMapLayer::OnKeyPressed(Hazel::KeyPressedEvent& e)
	{
		// ESC walks back one layer at a time, game-style (M57):
		// menu sub-page → menu root → close menu; otherwise close the
		// topmost open thing (credits, selection, Reader, Ask AI, Event,
		// Biography, City, Notes, Event tree, Comparison) — and only when
		// nothing is left to close does ESC open the Game Menu.
		if (e.GetKeyCode() == Hazel::Key::Escape)
		{
			if (m_ShowGameMenu)
			{
				// Walk back exactly one level in the menu hierarchy.
				switch (m_MenuPage)
				{
					case MenuPage::SettingsLanguage:
					case MenuPage::SettingsDisplay:
					case MenuPage::SettingsData:
					case MenuPage::SettingsAI:
						m_MenuPage = MenuPage::Settings;   // sub-page → Settings
						break;
					case MenuPage::Settings:
					case MenuPage::Soundtrack:
						m_MenuPage = MenuPage::Root;        // category → root
						break;
					case MenuPage::Root:
					default:
						m_ShowGameMenu = false;             // root → close
						break;
				}
			}
			else if (m_ShowCredits)                  m_ShowCredits = false;
			else if (m_LinkSelHasSelection)
			{
				m_LinkSelHasSelection = false;
				m_LinkSelId.clear();
				m_LinkSelAnchor = m_LinkSelEnd = -1;
			}
			else if (m_ShowReader)
			{
				// ESC retraces the reading trail before closing (M58).
				if (!m_ReaderHistory.empty()) ReaderBack();
				else                          m_ShowReader = false;
			}
			else if (m_ShowAskAI)                    m_ShowAskAI = false;
			else if (m_ShowAnalysisWin)              m_ShowAnalysisWin = false;    // M134
			else if (m_ShowAnalyzeBracket)           m_ShowAnalyzeBracket = false; // M137
			else if (m_SelectedEventIndex >= 0)      m_SelectedEventIndex = -1;
			else if (!m_SelectedHitName.empty())     m_SelectedHitName.clear();
			else if (!m_SelectedPersonName.empty())  m_SelectedPersonName.clear();
			else if (!m_SelectedCityName.empty())    m_SelectedCityName.clear();
			else if (!m_SelectedCountryName.empty()) m_SelectedCountryName.clear();
			else if (m_ShowNotes)                    m_ShowNotes = false;
			else
			{
				m_ShowGameMenu = true;
				m_MenuPage = MenuPage::Root;
			}
			return false;
		}

		// Don't steal other keys while an ImGui text input has focus.
		if (ImGui::GetIO().WantCaptureKeyboard)
			return false;

		if (e.GetKeyCode() == Hazel::Key::Space)
		{
			m_Playing = !m_Playing;
			m_FractionalYear = 0.0f;
			return false;
		}
		return false;
	}

	bool HistoricalMapLayer::OnMouseButtonPressed(Hazel::MouseButtonPressedEvent& e)
	{
		if (e.GetMouseButton() != Hazel::Mouse::ButtonLeft)
			return false;

		// Don't consume clicks that ImGui wants (panel interactions).
		if (ImGui::GetIO().WantCaptureMouse)
			return false;

		// Globe mode uses a real ray-sphere intersection from the perspective
		// camera; flat mode uses inverse VP of the orthographic camera.
		if (m_GlobeMode)
		{
			// Build NDC from screen-space mouse position.
			float mx = Hazel::Input::GetMouseX();
			float my = Hazel::Input::GetMouseY();
			Hazel::Window& win = Hazel::Application::Get().GetWindow();
			float w = (float)win.GetWidth();
			float h = (float)win.GetHeight();
			float ndcX = (mx / w) * 2.0f - 1.0f;
			float ndcY = 1.0f - (my / h) * 2.0f;

			glm::vec3 hit;
			if (!m_OrbitCamera.RaySphereHit(ndcX, ndcY, GlobeView::kRadius, hit))
			{
				m_HasLastClick = false;
				m_Selected.reset();
				CancelFetch();
				CancelAIBriefing();
				return false;
			}
			// hit is on the sphere; back-out lat/lon (our ToSphere convention).
			const float R = GlobeView::kRadius;
			LatLon ll;
			ll.Latitude  = glm::degrees(std::asin(glm::clamp(hit.y / R, -1.0f, 1.0f)));
			ll.Longitude = glm::degrees(std::atan2(hit.x, hit.z));
			m_LastClickLatLon = ll;
		}
		else
		{
			glm::vec2 world = MouseToWorld();
			if (!MapProjection::IsOnMap(world))
			{
				m_HasLastClick = false;
				m_Selected.reset();
				CancelFetch();
				CancelAIBriefing();
				return false;
			}
			m_LastClickLatLon = MapProjection::WorldToLatLon(world);
		}

		m_HasLastClick = true;
		// Clicking a place to inspect it should hold time still — otherwise
		// auto-play keeps advancing the year under the user and it looks like
		// the click "jumped" the timeline. Stop playback on any inspect-click.
		m_Playing = false;
		PushNav();   // M117: <- Back returns to the pre-click selection
		// M97: a fresh click refreshes EVERY info window (except the Reader), so
		// nothing stale lingers. Clear the event/biography popups here; the
		// civ/city/country/person selections are recomputed just below.
		m_SelectedEventIndex = -1;
		m_SelectedHitName.clear();   // M101: drop any web entity too
		m_AnalysisSelected = false;   // M108: analysis yields the window
		m_SelectedPersonName.clear(); // M114: the civ takes the Information window
		m_Selected     = m_Regions.Lookup(m_LastClickLatLon, m_Year);
		// Spatial popup (M51): remember where on screen the user clicked so
		// the info windows can cascade from that exact point.
		m_ClickScreenX = Hazel::Input::GetMouseX();
		m_ClickScreenY = Hazel::Input::GetMouseY();
		m_PlaceAtClick = true;
		// Nearest city within 6° of the click (a "pin snap").
		const City* nearCity = m_Cities.NearestAt(m_LastClickLatLon, m_Year, 6.0f);
		m_SelectedCityName = nearCity ? nearCity->Name : std::string();
		// Present-day country (M98 fix): PREFER the clicked city's own country
		// field — exact and correct. Country *centroids* are too coarse for
		// nearest-match (e.g. Beijing sits closer to North Korea's centroid than
		// to China's interior centroid). Only fall back to nearest-centroid when
		// no city was hit.
		m_SelectedCountryName.clear();
		if (nearCity && !nearCity->Country.empty() &&
		    m_Countries.Find(nearCity->Country))
			m_SelectedCountryName = nearCity->Country;
		else if (const Country* co = m_Countries.Nearest(m_LastClickLatLon, 16.0f))
			m_SelectedCountryName = co->Name;
		// Nearest person within 4° whose lifetime includes the current year.
		m_SelectedPersonName.clear();
		if (const HistoricalPerson* pr = m_People.Nearest(m_LastClickLatLon, 4.0f))
			if (pr->AliveAt(m_Year))
				m_SelectedPersonName = pr->Name;
		// Any pending fetch was for the previous selection.
		CancelFetch();
		CancelAIBriefing();

		HZ_INFO("Click: lat={:.2f} lon={:.2f} year={} hit={}",
			m_LastClickLatLon.Latitude, m_LastClickLatLon.Longitude, m_Year,
			m_Selected.has_value() ? m_Selected->Civ.Name : std::string("(none)"));

		return false; // don't swallow — other layers may want it too
	}

	bool HistoricalMapLayer::OnWindowResize(Hazel::WindowResizeEvent& e)
	{
		m_OrbitCamera.SetViewport((float)e.GetWidth(), (float)e.GetHeight());
		return false;
	}

	bool HistoricalMapLayer::OnMouseScrolled(Hazel::MouseScrolledEvent& e)
	{
		if (!m_GlobeMode) return false;
		if (ImGui::GetIO().WantCaptureMouse) return false;
		// e.GetYOffset() = +1 per notch up. Zoom in = move closer.
		m_OrbitCamera.ZoomBy(-e.GetYOffset() * 12.0f);
		m_OrbitCamera.CancelTarget();
		m_IdleSeconds = 0.0f;
		return false;
	}

	glm::vec2 HistoricalMapLayer::MouseToWorld() const
	{
		// 1. Mouse in window pixels.
		// Note: GetMousePosition() returns glm::vec2 in current Hazel and
		// std::pair<float,float> in older builds; on MSVC structured bindings
		// don't work on glm::vec because of its anonymous union, so go
		// through the accessor helpers instead.
		float mx = Hazel::Input::GetMouseX();
		float my = Hazel::Input::GetMouseY();
		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		float w = (float)win.GetWidth();
		float h = (float)win.GetHeight();

		// 2. Pixels → NDC ([-1, 1], y-up).
		float ndcX = (mx / w) * 2.0f - 1.0f;
		float ndcY = 1.0f - (my / h) * 2.0f;

		// 3. NDC → world: invert the camera's view-projection.
		glm::mat4 invVP = glm::inverse(m_CameraController.GetCamera().GetViewProjectionMatrix());
		glm::vec4 worldH = invVP * glm::vec4(ndcX, ndcY, 0.0f, 1.0f);
		return glm::vec2(worldH.x, worldH.y);
	}












	// ======================= M100: the live-search channel ===================




	const SearchHit* HistoricalMapLayer::FindPinnedHit(const std::string& name) const
	{
		if (name.empty()) return nullptr;
		for (const auto& h : m_PinnedHits)
			if (h.Title == name) return &h;
		return nullptr;
	}





	// ======================= M106: the analysis loop =========================
	//
	// One affair in, two structures out: the countries involved now (with the
	// model's judgement of role + strength) and, per country, the historical
	// cause-and-effect chain that led it in. Every node has been through the
	// M104 Wikidata funnel, so every node can be saved, compared, read — and
	// fed back in as the next topic. That feedback is the loop: with Save to
	// disk ticked, each analysis grows the on-disk knowledge graph that the
	// local channel of the NEXT search/analysis draws on.




	// ================= M108: dedup / conflict gate before every save =========

	// Is this hit already in the live databases (curated or ingested), and if
	// so, does it AGREE with what we have? Name is the identity key (same rule
	// the ingest layer and the loaders use); agreement is judged on year
	// (±2 — sources disagree about exact dates) and position (±0.75°).
	HistoricalMapLayer::DedupVerdict HistoricalMapLayer::CheckExisting(const SearchHit& h) const
	{
		auto nearDeg = [](float a, float b) { return std::fabs(a - b) <= 0.75f; };

		switch (h.Kind)
		{
			case HitKind::City:
				for (const auto& c : m_Cities.All())
				{
					if (c.Name != h.Title) continue;
					const bool posOk = !h.HasCoords ||
						(nearDeg(c.Location.Latitude, h.Lat) && nearDeg(c.Location.Longitude, h.Lon));
					return posOk ? DedupVerdict::Exists : DedupVerdict::Conflict;
				}
				return DedupVerdict::New;

			case HitKind::Event:
			case HitKind::Policy:
				for (const auto& e : m_Events.All())
				{
					if (e.Name != h.Title) continue;
					const bool yearOk = (h.Year == INT_MIN) || (e.Year == 0) ||
						std::abs(e.Year - h.Year) <= 2;
					const bool posOk = !h.HasCoords ||
						(nearDeg(e.Location.Latitude, h.Lat) && nearDeg(e.Location.Longitude, h.Lon));
					return (yearOk && posOk) ? DedupVerdict::Exists : DedupVerdict::Conflict;
				}
				return DedupVerdict::New;

			case HitKind::Person:
				for (const auto& p : m_People.All())
				{
					if (p.Name != h.Title) continue;
					const bool yearOk = (h.Year == INT_MIN) || (p.BirthYear == 0) ||
						std::abs(p.BirthYear - h.Year) <= 2;
					return yearOk ? DedupVerdict::Exists : DedupVerdict::Conflict;
				}
				return DedupVerdict::New;

			default:
				return DedupVerdict::New;
		}
	}

	// The one funnel every persist goes through now. Fresh records are
	// written (owner-stamped) and hot-merged; known-consistent ones are just
	// marked Saved; conflicting ones are LEFT ALONE — existing data wins, and
	// the caller reports the count so the refusal never looks like a bug.
	HistoricalMapLayer::SaveOutcome HistoricalMapLayer::SaveHitsChecked(std::vector<SearchHit>& hits)
	{
		SaveOutcome o;
		std::vector<SearchHit> fresh;
		for (auto& h : hits)
		{
			if (!h.Persistable() || h.Saved) continue;
			switch (CheckExisting(h))
			{
				case DedupVerdict::New:      fresh.push_back(h); break;
				case DedupVerdict::Exists:   h.Saved = true; ++o.Existed; break;
				case DedupVerdict::Conflict: ++o.Conflicts;
					HZ_WARN("Save refused: '{}' conflicts with existing data (kept existing).", h.Title);
					break;
			}
		}
		if (!fresh.empty())
		{
			o.Written = SearchIngest::Save(fresh, m_ProfileName);
			if (o.Written > 0)
			{
				SearchIngest::LoadAll(m_Cities, m_Events, m_People);
				m_IngestCount = SearchIngest::Count();
				// Mark the ones we just wrote (idempotent by name, so all of
				// `fresh` is now on disk whether written now or found there).
				for (auto& h : hits)
					for (const auto& f : fresh)
						if (h.Title == f.Title) { h.Saved = true; break; }
			}
		}

		// M142: everything acquired is ARCHIVED. A hit that cannot be
		// persisted yet (unclassified kind, or no coordinates) is filed in
		// the pending queue for the AI tidy pass instead of being dropped.
		{
			std::vector<SearchHit> pend;
			for (const auto& h : hits)
				if (!h.Persistable() && !h.Saved && !h.Title.empty())
					pend.push_back(h);
			if (!pend.empty())
			{
				o.Pending = SearchIngest::SavePending(pend);
				if (o.Pending > 0)
					m_PendingCount = SearchIngest::PendingCount();
			}
		}
		return o;
	}


	// ================== M142: the AI tidy pass ================================
	// The classification pipeline's janitor: ground every pending hit via the
	// Wikidata funnel, let the AI pick a CATEGORY for what the ontology could
	// not type (judgement only — every fact still comes from Wikidata or
	// stays honestly absent), then promote whatever became persistable into
	// the four category files. Standard background-task quartet.



	// ================== M107: the pure-data Web pipeline ======================








	// ---- Reader annotation (M107): the same pipeline, aimed at the article
	// the user is reading; the result becomes a colour index for DrawLinkedText.






























	// ---------------- M130: the AI's globe tool -------------------------
	// Tolerant JSON scanners (same defensive style as EventAnalysis's).























	// M117: snapshot whatever the Information window currently shows, in the
	// same priority order the window itself uses (analysis > person > civ >
	// web hit > event > country > city).
	// ================== M142: ambient horizontal / vertical relations =========
	// The data layer's own association: no analysis run needed. Whatever is
	// selected, its same-era neighbours across the four categories (weighted
	// by time + distance + similarity) and its own timeline (before / after)
	// are always available — listed in the Information window, drawn on the
	// globe as category-coloured spokes and a gold time chain.





	HistoricalMapLayer::NavEntry HistoricalMapLayer::CaptureNav() const
	{
		NavEntry e;
		e.Year = m_Year;
		if (m_AnalysisSelected && m_AnalysisResult.Ok)
		{
			e.Kind = NavEntry::Target::Analysis;
			e.Name = m_AnalysisResult.Topic;
		}
		else if (!m_SelectedPersonName.empty())
		{
			e.Kind = NavEntry::Target::Person;
			e.Name = m_SelectedPersonName;
		}
		else if (m_Selected.has_value())
		{
			e.Kind = NavEntry::Target::Civ;
			e.Name = m_Selected->Civ.Name;
		}
		else if (!m_SelectedHitName.empty())
		{
			e.Kind = NavEntry::Target::Hit;
			e.Name = m_SelectedHitName;
		}
		else if (m_SelectedEventIndex >= 0 &&
		         m_SelectedEventIndex < (int)m_Events.All().size())
		{
			e.Kind       = NavEntry::Target::Event;
			e.EventIndex = m_SelectedEventIndex;
			e.Name       = m_Events.All()[m_SelectedEventIndex].Name;
		}
		else if (!m_SelectedCountryName.empty())
		{
			e.Kind = NavEntry::Target::Country;
			e.Name = m_SelectedCountryName;
			e.Aux  = m_SelectedCityName;
		}
		else if (!m_SelectedCityName.empty())
		{
			e.Kind = NavEntry::Target::City;
			e.Name = m_SelectedCityName;
		}
		return e;   // Kind == None when nothing is selected
	}



} // namespace HistoricalMap
                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                     