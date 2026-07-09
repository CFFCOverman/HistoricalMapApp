#include "HistoricalMapLayer.h"

#include <imgui.h>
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
#include <cmath>
#include <algorithm>
#include <unordered_set>

#include "RegionLoader.h"
#include "EventLoader.h"
#include "CityLoader.h"
#include "CountryLoader.h"
#include "PersonLoader.h"
#include "StubWikipediaClient.h"
#include "HttpsWikipediaClient.h"
#include "StubAIEventClient.h"
#include "LocalAIEventClient.h"
#include "YearFormat.h"
#include "SessionState.h"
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

namespace {
	constexpr const char* kSessionPath = "assets/data/session.yaml";
	constexpr const char* kNotesPath   = "assets/data/notes.yaml";
	constexpr const char* kMusicFolder = "assets/music";
}

namespace HistoricalMap {

	// Stable per-civilization colour. We want successive civs in the panel /
	// on the map to be distinguishable, so we hash the name into a hue and
	// dial saturation/value to land in a saturated mid-tone that reads on the
	// dark blue basemap fallback.
	static glm::vec3 HSVtoRGB(float h, float s, float v)
	{
		const float c = v * s;
		const float hh = h * 6.0f;
		const float x = c * (1.0f - std::fabs(std::fmod(hh, 2.0f) - 1.0f));
		float r = 0, g = 0, b = 0;
		if      (hh < 1.0f) { r = c; g = x; }
		else if (hh < 2.0f) { r = x; g = c; }
		else if (hh < 3.0f) { g = c; b = x; }
		else if (hh < 4.0f) { g = x; b = c; }
		else if (hh < 5.0f) { r = x; b = c; }
		else                { r = c; b = x; }
		const float m = v - c;
		return { r + m, g + m, b + m };
	}
	static glm::vec3 ColorForCiv(const std::string& name)
	{
		// FNV-1a-ish hash → hue in [0,1).
		uint32_t h = 2166136261u;
		for (char c : name) { h ^= (uint8_t)c; h *= 16777619u; }
		const float hue = (h % 1000) / 1000.0f;
		return HSVtoRGB(hue, 0.65f, 1.0f);
	}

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

		// Load tectonic plates.
		if (!PlateLoader::LoadGeoJsonFile("assets/data/plates.geojson", m_Plates))
			HZ_WARN("HistoricalMapLayer: no tectonic plates loaded.");

		// Data-content translations (M48): event/civ/city names + descriptions.
		DataLocalization::Load("assets/data/lang_zh.json");

		// Soundtrack (M43) + Notes (M44).
		m_Music = MusicPlayer::Create();
		m_Music->ScanFolder(kMusicFolder);
		m_NotesStore.Load(kNotesPath);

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
				HZ_INFO("Ask AI: no API key - using offline synthesis.");
		}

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
		if (m_Music) m_Music->Stop();
		// Abort any in-flight HTTP and join the download threads cleanly. The
		// abort makes join near-instant even mid-request, so Exit doesn't freeze.
		m_Enrichment.Stop();
		m_Bootstrap.Stop();
		StopCurrentEvents();
		if (m_LlmAsk) m_LlmAsk->Stop();
	}

	void HistoricalMapLayer::OnUpdate(Hazel::Timestep ts)
	{
		HZ_PROFILE_FUNCTION();

		// Deferred init (M69): paint a loading frame first, then load on the next
		// frame. Until then, just clear to a parchment tone (never white) and let
		// OnImGuiRender draw the loading splash on top.
		if (!m_Initialized)
		{
			Hazel::Renderer2D::ResetStats();
			Hazel::RenderCommand::SetClearColor(glm::vec4{ 0.803f, 0.721f, 0.521f, 1.0f });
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
				const float W = vp->Size.x, H = vp->Size.y;
				float x = W - 380.0f, y = 50.0f, h = H * 0.36f;
				switch (slot)
				{
					case 0: break;                                                  // Information: right-top
					case 3: y = 54.0f + H * 0.36f; h = H * 0.30f;            break; // Event: below it
					case 1: y = 58.0f + H * 0.66f; h = H - y - 14.0f;        break; // City: bottom
					case 2: x = W - 760.0f; h = H * 0.55f;                   break; // Biography: 2nd column
				}
				if (x < 8.0f) x = 8.0f;
				if (h < 120.0f) h = 120.0f;
				ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + x, vp->Pos.y + y), ImGuiCond_Always);
				ImGui::SetNextWindowSize(ImVec2(370.0f, h), ImGuiCond_Always);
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
			}
			else if (m_MenuPage == MenuPage::SettingsAI)
			{
				if (ImGui::Button(T("<- Back"), ImVec2(-1.0f, 0.0f)))
					m_MenuPage = MenuPage::Settings;
				ImGui::Separator();
				ImGui::TextDisabled("%s", T("AI (Ask AI)"));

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
				if (ImGui::Button(T("Simiducer")))
					m_ShowComparison = !m_ShowComparison;
				if (!m_Basket.empty())
				{
					ImGui::SameLine();
					ImGui::TextDisabled("%d", (int)m_Basket.size());
				}
				ImGui::SameLine();
				if (ImGui::Button(T("Notes")))
					m_ShowNotes = !m_ShowNotes;
				ImGui::SameLine();
				if (ImGui::Button(T("Ask AI")))
					OpenAskAI(m_SearchBuffer);
				ImGui::SameLine();
				if (ImGui::Button(T("Event tree")))
					m_ShowChronicle = !m_ShowChronicle;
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

		// Global search.
		ImGui::PushItemWidth(-90.0f);
		if (ImGui::InputTextWithHint("##search", T("search civilizations / events / cities..."),
		                             m_SearchBuffer, sizeof(m_SearchBuffer)))
		{
			// no-op — matches recomputed below
		}
		ImGui::PopItemWidth();
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Clear##sr"))) m_SearchBuffer[0] = '\0';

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

		if (!q.empty())
		{
			ImGui::Text(T("Matches:"));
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
							m_SelectedCityName = city.Name;
							m_LastClickLatLon  = city.Location;
							m_HasLastClick     = true;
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

		ImGui::Separator();

		ImGui::Text(T("Year"));
		ImGui::SliderInt("##year", &m_Year, m_YearMin, m_YearMax);
		ImGui::SameLine();
		if (ImGui::SmallButton("-100")) m_Year = std::max(m_YearMin, m_Year - 100);
		ImGui::SameLine();
		if (ImGui::SmallButton("+100")) m_Year = std::min(m_YearMax, m_Year + 100);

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
		ImGui::Text(T("Active civilizations: %zu"), active.size());
		if (ImGui::BeginChild("##active", ImVec2(0.0f, 160.0f), true))
		{
			for (const auto& a : active)
			{
				const Civilization& c = *a.Civ;
				const RegionSnapshot& s = *a.Snap;
				const bool isSel = m_Selected.has_value() && m_Selected->Civ.Name == c.Name;
				// Color swatch matches the map outline.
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
					(void)s;                      // snapshot is implicit in m_Year
					CancelFetch();
			CancelAIBriefing();
				}
			}
		}
		ImGui::EndChild();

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

		if (m_Selected.has_value())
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
			if (ImGui::SmallButton(T("Ask AI##civ")))
				OpenAskAI(civ.Name);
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
				if (ImGui::SmallButton(T("Generate events (AI)##civ")))
					GenerateEventsFor(civ);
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

				if (ImGui::SmallButton(T("Generate people (AI)##civ")))
					GeneratePersonsFor(civ);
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
							m_SelectedPersonName = pr->Name;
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
				const bool aiBusy = (m_AIState == FetchState::Loading);
				if (!aiBusy && ImGui::Button(T("Ask AI for events here, then")))
					StartAIBriefing(civ);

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
				if (inBasket) ImGui::TextDisabled(T("In comparison basket"));
				else if (ImGui::Button(T("Add to comparison")))
					m_Basket.push_back({ BasketKind::Civ, civ.Name });

				bool fav = false;
				for (const auto& f : m_Favorites)
					if (f == civ.Name) { fav = true; break; }
				ImGui::SameLine();
				if (fav)
				{
					if (ImGui::SmallButton(T("Unfavorite")))
					{
						auto it = std::find(m_Favorites.begin(), m_Favorites.end(), civ.Name);
						if (it != m_Favorites.end()) m_Favorites.erase(it);
					}
				}
				else if (ImGui::SmallButton(T("Favorite")))
				{
					m_Favorites.push_back(civ.Name);
				}
			}

			ImGui::Separator();
			// Live fetch button. (ImGui::BeginDisabled was added in 1.86; some
			// Hazel checkouts ship an older ImGui, so just hide the button
			// while a request is in flight.)
			const bool busy = (m_FetchState == FetchState::Loading);
			if (!busy && ImGui::Button(T("Fetch from Wikipedia")))
				StartFetch(civ);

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
		else if (m_HasLastClick)
		{
			ImGui::TextWrapped(T("No civilization in the database matches this point at year %d."), m_Year);
		}
		else
		{
			ImGui::TextDisabled(T("Click a civilization on the map (or in the Active list)"));
			ImGui::TextDisabled(T("to see its details."));
		}

		ImGui::End();   // end Information

		// ============================================================
		//  Comparison window (M23) — Excel-like side-by-side table
		//  of everything in the basket.
		// ============================================================
		if (m_ShowComparison)
		{
			ImGui::Begin(T("Simiducer"), &m_ShowComparison);
			ImGui::TextDisabled(T("basket: %zu"), m_Basket.size());
			if (!m_Basket.empty())
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Empty##bk"))) m_Basket.clear();
			}
			ImGui::Separator();
			if (m_Basket.empty())
			{
				ImGui::TextDisabled(T("Basket empty. Click 'Add to comparison' on a"));
				ImGui::TextDisabled(T("civilization / event / city to add it here."));
			}
			else
			{
				// Header row.
				ImGui::Columns(1 + (int)m_Basket.size(), "cmp", true);
				ImGui::Text(T("Attribute")); ImGui::NextColumn();
				for (size_t i = 0; i < m_Basket.size(); ++i)
				{
					const auto& b = m_Basket[i];
					const glm::vec3 col = ColorForCiv(b.Name);
					ImGui::ColorButton(("##cmc" + std::to_string(i)).c_str(),
						ImVec4(col.r, col.g, col.b, 1.0f),
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
						ImVec2(8, 8));
					ImGui::SameLine();
					ImGui::TextWrapped("%s", LD(b.Name).c_str());
					if (ImGui::SmallButton((T("Remove##r") + std::to_string(i)).c_str()))
					{
						m_Basket.erase(m_Basket.begin() + (long)i);
						ImGui::NextColumn(); continue;
					}
					ImGui::NextColumn();
				}
				ImGui::Separator();

				// Row: Kind
				ImGui::Text(T("Type")); ImGui::NextColumn();
				for (const auto& b : m_Basket)
				{
					const char* k = "?";
					switch (b.Kind)
					{
						case BasketKind::Civ: k = T("civilization"); break;
						case BasketKind::Evt:        k = T("event");        break;
						case BasketKind::Cty:         k = T("city");         break;
					}
					ImGui::Text("%s", k); ImGui::NextColumn();
				}
				ImGui::Separator();

				// Row: Time range
				ImGui::Text(T("Time")); ImGui::NextColumn();
				for (const auto& b : m_Basket)
				{
					if (b.Kind == BasketKind::Civ)
					{
						for (const auto& c : m_Regions.All())
							if (c.Name == b.Name)
							{
								ImGui::TextWrapped("%s",
									FormatYearRange(c.FirstYear(), c.LastYear()).c_str());
								break;
							}
					}
					else if (b.Kind == BasketKind::Evt)
					{
						for (const auto& e : m_Events.All())
							if (e.Name == b.Name)
							{
								ImGui::TextWrapped("%s", FormatYear(e.Year).c_str());
								break;
							}
					}
					else
					{
						for (const auto& c : m_Cities.All())
							if (c.Name == b.Name)
							{
								if (c.FoundedYear != 0)
									ImGui::TextWrapped(T("founded %s"), FormatYear(c.FoundedYear).c_str());
								else
									ImGui::TextWrapped(T("ancient / unknown"));
								break;
							}
					}
					ImGui::NextColumn();
				}
				ImGui::Separator();

				// Row: Description
				ImGui::Text(T("Description")); ImGui::NextColumn();
				for (const auto& b : m_Basket)
				{
					std::string desc;
					if (b.Kind == BasketKind::Civ)
					{
						for (const auto& c : m_Regions.All())
							if (c.Name == b.Name) { desc = c.Summary; break; }
					}
					else if (b.Kind == BasketKind::Evt)
					{
						for (const auto& e : m_Events.All())
							if (e.Name == b.Name) { desc = e.Description; break; }
					}
					else
					{
						for (const auto& c : m_Cities.All())
							if (c.Name == b.Name) { desc = c.Description; break; }
					}
					ImGui::TextWrapped("%s", LD(desc).c_str());
					ImGui::NextColumn();
				}
				ImGui::Separator();

				// Row: Keywords / related
				ImGui::Text(T("Keywords / mentions")); ImGui::NextColumn();
				for (const auto& b : m_Basket)
				{
					std::vector<std::string> kws;
					if (b.Kind == BasketKind::Civ)
					{
						for (const auto& c : m_Regions.All())
							if (c.Name == b.Name) { kws = c.Mentions; break; }
					}
					else if (b.Kind == BasketKind::Cty)
					{
						for (const auto& c : m_Cities.All())
							if (c.Name == b.Name) { kws = c.Keywords; break; }
					}
					if (kws.empty()) ImGui::TextDisabled("--");
					else
					{
						std::string joined;
						for (size_t i = 0; i < kws.size(); ++i)
							joined += (i ? ", " : "") + kws[i];
						ImGui::TextWrapped("%s", joined.c_str());
					}
					ImGui::NextColumn();
				}
				ImGui::Columns(1);

				// === AI comparison (M37) — similarities & differences report.
				ImGui::Separator();
				if (ImGui::Button(T("Analyze similarities & differences")))
					m_ComparisonAnalysis = ComposeComparisonAnalysis();
				if (!m_ComparisonAnalysis.empty())
				{
					ImGui::Spacing();
					DrawLinkedText(m_ComparisonAnalysis, "cmpai");
					ImGui::Spacing();
					if (ImGui::SmallButton(T("Clear analysis##cmpai")))
						m_ComparisonAnalysis.clear();
				}

				// === Simiducer → Notes (M60): saves the basket + analysis
				// automatically, with the user's own thoughts attached.
				ImGui::Separator();
				ImGui::PushItemWidth(-1.0f);
				ImGui::InputTextWithHint("##cmpnote", T("Your thoughts..."),
					m_CmpNoteBuf, sizeof(m_CmpNoteBuf));
				ImGui::PopItemWidth();
				if (ImGui::Button(T("Add to notes##cmp")))
				{
					if (m_ComparisonAnalysis.empty())
						m_ComparisonAnalysis = ComposeComparisonAnalysis();

					std::string title = "Simiducer";
					for (size_t i = 0; i < m_Basket.size() && i < 2; ++i)
						title += (i ? " vs " : ": ") + m_Basket[i].Name;
					if (title.size() > 80) { title.resize(80); title += "..."; }

					std::string body = m_ComparisonAnalysis;
					if (m_CmpNoteBuf[0] != '\0')
					{
						body += "\n\n";
						body += T("My thoughts:");
						body += "\n";
						body += m_CmpNoteBuf;
					}

					m_NoteSel = m_NotesStore.Add(title, m_Year, "Simiducer");
					m_NotesStore.All()[m_NoteSel].Text = body;
					m_NoteLoadedSel = -1;
					m_ShowNotes = true;
					m_NotesStore.Save(kNotesPath);
					m_CmpNoteBuf[0] = '\0';
				}
			}
			ImGui::End();
		}

		// ============================================================
		//  City info window (M21) — shown when a city is selected.
		// ============================================================
		if (!m_SelectedCityName.empty())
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
				if (ImGui::Button(T("Ask AI##city")))
					OpenAskAI(city->Name);
				ImGui::SameLine();
				if (ImGui::Button(T("Open Wikipedia##city")))
					OpenUrl(WikipediaSearchUrl(city->Name));
				ImGui::Separator();
				if (inBasket) ImGui::TextDisabled(T("In comparison basket"));
				else if (ImGui::Button(T("Add to comparison")))
					m_Basket.push_back({ BasketKind::Cty, city->Name });
				ImGui::SameLine();
				if (ImGui::Button(T("Close"))) m_SelectedCityName.clear();
				ImGui::End();
			}
		}

		// ============================================================
		//  Event window (M28) — event details + "most similar events".
		//  The similarity list is the compare-similarities-and-differences
		//  core: TF-IDF cosine over name/description/civ, top-5, clickable.
		// ============================================================
		if (m_SelectedEventIndex >= 0 && m_SelectedEventIndex < (int)m_Events.All().size())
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
							m_SelectedPersonName = pr->Name;   // opens Biography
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
			if (ImGui::SmallButton(T("Ask AI##ev")))
				OpenAskAI(ev.Name);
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
				if (inBasket) ImGui::TextDisabled(T("In comparison basket"));
				else if (ImGui::Button(T("Add to comparison##ev")))
					m_Basket.push_back({ BasketKind::Evt, ev.Name });
			}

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
		//  Ask AI window (M50) — free-form questions from anywhere.
		// ============================================================
		if (m_ShowAskAI)
		{
			ImGui::SetNextWindowSize(ImVec2(460.0f, 380.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Ask AI"), &m_ShowAskAI);

			ImGui::PushItemWidth(-70.0f);
			const bool go = ImGui::InputTextWithHint("##aiq",
				T("Ask anything about the historical database."),
				m_AskAIBuf, sizeof(m_AskAIBuf), ImGuiInputTextFlags_EnterReturnsTrue);
			ImGui::PopItemWidth();
			ImGui::SameLine();
			if (ImGui::Button(T("Ask")) || go)
				RunAsk(m_AskAIBuf);
			ImGui::Separator();

			if (m_AskState == FetchState::Loading)
				ImGui::TextDisabled("%s", T("Thinking..."));
			else if (m_AskState == FetchState::Loaded)
				ImGui::TextDisabled("%s", m_AskFromCache ? T("AI answer (cached)") : T("AI answer"));

			if (ImGui::BeginChild("##aians", ImVec2(0.0f, 0.0f), false))
			{
				if (m_AskAIAnswer.Ok)
				{
					DrawLinkedText(m_AskAIAnswer.Text, "aians");
					if (!m_AskAIAnswer.EventRefs.empty())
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
				}
				else
					ImGui::TextDisabled("%s", T("Ask anything about the historical database."));
			}
			ImGui::EndChild();
			ImGui::End();
		}

		// ============================================================
		//  Event tree (M55) — this slice of the timeline as a tree:
		//  civilization → its events now → similar events + the people
		//  involved. Every node is clickable.
		// ============================================================
		if (m_ShowChronicle)
		{
			ImGui::SetNextWindowSize(ImVec2(450.0f, 480.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Event tree"), &m_ShowChronicle);

			ImGui::Text(T("Year: %s"), FormatYear(m_Year).c_str());
			ImGui::SameLine();
			ImGui::PushItemWidth(-1.0f);
			ImGui::SliderInt(T("Range (years)"), &m_ChronicleTol, 25, 500);
			ImGui::PopItemWidth();

			// View: high-level relationship network (default) or drill-down
			// tree. Focus picks the goal: empires, people, events, or all.
			ImGui::RadioButton(T("Network"), &m_ChronicleView, 1);
			ImGui::SameLine();
			ImGui::RadioButton(T("Tree"), &m_ChronicleView, 0);
			if (m_ChronicleView == 1)
			{
				ImGui::SameLine();
				ImGui::PushItemWidth(-1.0f);
				const char* kFocus[4] =
					{ T("Empires"), T("People"), T("Events"), T("Everything") };
				ImGui::Combo("##relfocus", &m_RelFocus, kFocus, 4);
				ImGui::PopItemWidth();
			}
			ImGui::Separator();

			if (m_ChronicleView == 1)
			{
				DrawRelationNetwork();
			}
			else
			{
			ImGui::BeginChild("##evtree", ImVec2(0.0f, 0.0f), false);
			{
				const auto& all = m_Events.All();

				// One event as a tree node with its relationships inside.
				auto eventNode = [&](int idx, int tag)
				{
					const auto& e = all[idx];
					char nodeLbl[288];
					std::snprintf(nodeLbl, sizeof(nodeLbl), "%s  %s##en%d_%d",
						FormatYear(e.Year).c_str(), LD(e.Name).c_str(), tag, idx);
					if (!ImGui::TreeNode(nodeLbl)) return;

					ImGui::PushStyleColor(ImGuiCol_Text,
						ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
					ImGui::TextWrapped("%s", LD(e.Description).c_str());
					ImGui::PopStyleColor();

					char goLbl[64];
					std::snprintf(goLbl, sizeof(goLbl), "%s##go%d_%d", T("Go to event"), tag, idx);
					if (ImGui::Selectable(goLbl))
						SelectEvent(idx);

					// Relationship: most similar events across the database.
					const auto sims = m_Similarity.TopSimilar(idx, 3);
					for (size_t s = 0; s < sims.size(); ++s)
					{
						const auto& se = all[sims[s].EventIndex];
						char simLbl[288];
						std::snprintf(simLbl, sizeof(simLbl), "~ %d%%  %s (%s)##sim%d_%d_%zu",
							(int)(sims[s].Score * 100.0f), LD(se.Name).c_str(),
							FormatYear(se.Year).c_str(), tag, idx, s);
						if (ImGui::Selectable(simLbl))
							SelectEvent(sims[s].EventIndex);
					}

					// Relationship: people involved in this event.
					const auto mentioned = PersonsMentionedIn(e.Name + " " + e.Description);
					for (size_t pi = 0; pi < mentioned.size(); ++pi)
					{
						char pLbl[224];
						std::snprintf(pLbl, sizeof(pLbl), "@ %s##pp%d_%d_%zu",
							mentioned[pi]->Name.c_str(), tag, idx, pi);
						if (ImGui::Selectable(pLbl))
							m_SelectedPersonName = mentioned[pi]->Name;
					}

					ImGui::TreePop();
				};

				int civTag = 0;
				for (const auto& a : m_Regions.ActiveAt(m_Year))
				{
					const Civilization& c = *a.Civ;

					std::vector<int> idxs;
					for (int i = 0; i < (int)all.size(); ++i)
						if (all[i].CivName == c.Name &&
						    std::abs(all[i].Year - m_Year) <= m_ChronicleTol)
							idxs.push_back(i);
					std::sort(idxs.begin(), idxs.end(),
						[&](int x, int y) { return all[x].Year < all[y].Year; });

					std::vector<const HistoricalPerson*> alive;
					for (const auto& pr : m_People.All())
						if (pr.CivName == c.Name && pr.AliveAt(m_Year))
							alive.push_back(&pr);

					const glm::vec3 col = ColorForCiv(c.Name);
					ImGui::PushStyleColor(ImGuiCol_Text,
						ImVec4(col.r * 0.6f + 0.4f, col.g * 0.6f + 0.4f, col.b * 0.6f + 0.4f, 1.0f));
					char civLbl[224];
					std::snprintf(civLbl, sizeof(civLbl), "%s  (%d)##cv%d",
						LD(c.Name).c_str(), (int)(idxs.size() + alive.size()), civTag);
					const bool open = ImGui::TreeNodeEx(civLbl,
						(idxs.empty() && alive.empty()) ? ImGuiTreeNodeFlags_Leaf : 0);
					ImGui::PopStyleColor();
					if (open)
					{
						for (int idx : idxs)
							eventNode(idx, civTag);
						if (!alive.empty())
						{
							ImGui::TextDisabled("%s", T("People alive:"));
							for (size_t pi = 0; pi < alive.size(); ++pi)
							{
								std::string pl = "  " + alive[pi]->Name;
								if (!alive[pi]->AlternateName.empty())
									pl += "  " + alive[pi]->AlternateName;
								pl += "##al" + std::to_string(civTag) + "_" + std::to_string(pi);
								if (ImGui::Selectable(pl.c_str()))
									m_SelectedPersonName = alive[pi]->Name;
							}
						}
						ImGui::TreePop();
					}
					++civTag;
				}

				// Events not tied to any civilization.
				std::vector<int> loose;
				for (int i = 0; i < (int)all.size(); ++i)
					if (all[i].CivName.empty() &&
					    std::abs(all[i].Year - m_Year) <= m_ChronicleTol)
						loose.push_back(i);
				if (!loose.empty())
				{
					std::sort(loose.begin(), loose.end(),
						[&](int x, int y) { return all[x].Year < all[y].Year; });
					if (ImGui::TreeNode(T("Unaffiliated events")))
					{
						for (int idx : loose)
							eventNode(idx, 9999);
						ImGui::TreePop();
					}
				}
			}
			ImGui::EndChild();
			}   // end tree view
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
				if (ImGui::SmallButton(T("Ask AI##bio")))
					OpenAskAI(p->Name);
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Open Wikipedia##bio")))
					OpenUrl(p->WikipediaUrl.empty() ? WikipediaSearchUrl(p->Name) : p->WikipediaUrl);
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Birthplace on Maps")))
					OpenUrl(GoogleMapsUrl(p->BirthPlace.Latitude, p->BirthPlace.Longitude));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Street View birthplace")))
					OpenUrl(StreetViewUrl(p->BirthPlace.Latitude, p->BirthPlace.Longitude));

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
			else if (m_SelectedEventIndex >= 0)      m_SelectedEventIndex = -1;
			else if (!m_SelectedPersonName.empty())  m_SelectedPersonName.clear();
			else if (!m_SelectedCityName.empty())    m_SelectedCityName.clear();
			else if (m_ShowNotes)                    m_ShowNotes = false;
			else if (m_ShowChronicle)                m_ShowChronicle = false;
			else if (m_ShowComparison)               m_ShowComparison = false;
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
		m_Selected     = m_Regions.Lookup(m_LastClickLatLon, m_Year);
		// Spatial popup (M51): remember where on screen the user clicked so
		// the info windows can cascade from that exact point.
		m_ClickScreenX = Hazel::Input::GetMouseX();
		m_ClickScreenY = Hazel::Input::GetMouseY();
		m_PlaceAtClick = true;
		// Nearest city within 6° of the click (a "pin snap").
		if (const City* c = m_Cities.Nearest(m_LastClickLatLon, 6.0f))
			m_SelectedCityName = c->Name;
		else
			m_SelectedCityName.clear();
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
		m_AiTestState = FetchState::Idle;
		m_AiTestMsg.clear();
	}

	void HistoricalMapLayer::SaveAiSettings()
	{
		AiConfig c;
		c.Provider = (m_AiProviderIdx == 1) ? "openai"
		           : (m_AiProviderIdx == 2) ? "openai-compat" : "anthropic";
		c.ApiKey  = m_AiKeyBuf;
		c.Model   = m_AiModelBuf;     // empty is fine — EffectiveModel() picks a default
		c.BaseUrl = m_AiBaseUrlBuf;
		SaveAiConfig(c);
		// Stop any in-flight work that references the current client, then
		// recreate it so the new key takes effect immediately (env still wins at
		// load time, which LoadAiConfig() reflects).
		StopCurrentEvents();
		m_LlmAsk = Hazel::CreateScope<LlmAskClient>(LoadAiConfig());
		m_AiTestState = FetchState::Idle;
		m_AiTestMsg.clear();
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

	// Present-day country facts, grouped by category. Shown in the selection
	// panel when the selected polity's name matches a modern country (M85).
	void HistoricalMapLayer::DrawCountryFacts(const Country& c)
	{
		if (!ImGui::CollapsingHeader(T("Country facts (present day)"),
			ImGuiTreeNodeFlags_DefaultOpen))
			return;

		// Group digits with thousands separators, e.g. 1410000000 -> 1,410,000,000.
		auto human = [](long long n) {
			std::string s = std::to_string(n), out;
			int cnt = 0;
			for (int i = (int)s.size() - 1; i >= 0; --i) {
				out.push_back(s[i]);
				if (++cnt % 3 == 0 && i > 0) out.push_back(',');
			}
			std::reverse(out.begin(), out.end());
			return out;
		};

		ImGui::TextDisabled("%s", T("Geography"));
		if (!c.Capital.empty()) ImGui::BulletText(T("Capital: %s"), LD(c.Capital).c_str());
		if (!c.Region.empty())  ImGui::BulletText(T("Region: %s"),  LD(c.Region).c_str());
		if (c.AreaKm2 > 0)      ImGui::BulletText(T("Area: %s km^2"), human(c.AreaKm2).c_str());

		ImGui::TextDisabled("%s", T("People"));
		if (c.Population > 0)   ImGui::BulletText(T("Population: %s"), human(c.Population).c_str());
		if (!c.Languages.empty()) {
			std::string langs;
			for (size_t i = 0; i < c.Languages.size(); ++i) {
				if (i) langs += ", ";
				langs += LD(c.Languages[i]);
			}
			ImGui::BulletText(T("Languages: %s"), langs.c_str());
		}

		ImGui::TextDisabled("%s", T("Politics & economy"));
		if (!c.Government.empty()) ImGui::BulletText(T("Government: %s"), LD(c.Government).c_str());
		if (!c.Currency.empty())   ImGui::BulletText(T("Currency: %s"),   LD(c.Currency).c_str());

		ImGui::TextDisabled("%s", T("Approximate reference values; AI can add depth."));

		// --- AI enrichment (M86): deeper categorized facts on demand. ---------
		const bool haveFacts = m_CountryFactsCache.count(c.Name) != 0;
		const bool busy = (m_FactsState == FetchState::Loading && m_FactsCountry == c.Name);

		if (m_LlmAsk && m_LlmAsk->Configured())
		{
			if (busy)
				ImGui::TextDisabled("%s", T("Generating deeper facts..."));
			else if (ImGui::SmallButton(haveFacts ? T("Regenerate with AI##cf")
			                                       : T("Generate deeper facts (AI)##cf")))
				GenerateCountryFacts(c);
			if (m_FactsState == FetchState::Failed && m_FactsCountry == c.Name)
				ImGui::TextDisabled("%s", T("AI request failed."));
		}

		auto it = m_CountryFactsCache.find(c.Name);
		if (it != m_CountryFactsCache.end() && !it->second.empty())
		{
			ImGui::Spacing();
			// Group by category, in a stable order.
			const char* order[] = { "Geography", "Politics", "Culture", "Economy", "History", "Other" };
			for (const char* cat : order)
			{
				bool header = false;
				for (const auto& f : it->second)
				{
					if (f.Category != cat) continue;
					if (!header) { ImGui::TextDisabled("%s (AI)", T(cat)); header = true; }
					ImGui::Bullet();
					ImGui::TextWrapped("%s", LD(f.Text).c_str());
				}
			}
			ImGui::TextDisabled("%s", T("AI-generated; verify important details."));
		}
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

	// Importance score: population, with capitals given a floor so they surface
	// early, and unknown-population (historical-only) cities a modest baseline.
	int HistoricalMapLayer::CityScore(const City& c)
	{
		if (c.Capital) return std::max(c.Population, 3000000);
		return c.Population > 0 ? c.Population : 400000;
	}

	// The minimum score a city needs to be drawn, rising as the camera pulls
	// back — zoomed out shows only capitals / megacities, zoomed in shows all.
	int HistoricalMapLayer::CityMinScore() const
	{
		const float dist = glm::length(m_OrbitCamera.GetPosition());
		const float t = glm::clamp((dist - 135.0f) / (360.0f - 135.0f), 0.0f, 1.0f);
		return (int)(t * t * 9000000.0f);
	}

	void HistoricalMapLayer::DrawGlobeLabels()
	{
		if (m_Cities.All().empty()) return;

		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		const float w = (float)win.GetWidth();
		const float h = (float)win.GetHeight();
		if (w < 1.0f || h < 1.0f) return;

		const glm::vec3 camPos = m_OrbitCamera.GetPosition();
		const float     R  = GlobeView::kRadius;
		const float     R2 = R * R;
		const glm::mat4 vp = m_OrbitCamera.GetViewProjection();

		// 1. Project every near-hemisphere city that clears the zoom tier to
		//    screen. `rank` (importance) drives who wins overlaps; capitals get
		//    a gold tint.
		const int minScore = CityMinScore();
		struct Lbl { ImVec2 pos; int rank; bool capital; std::string name; };
		std::vector<Lbl> labels;
		labels.reserve(m_Cities.All().size());
		for (const auto& city : m_Cities.All())
		{
			const int score = CityScore(city);
			if (score < minScore) continue;                   // below zoom tier
			const glm::vec3 sp = GlobeView::ToSphere(city.Location);
			if (glm::dot(sp, camPos) <= R2) continue;         // far hemisphere
			const glm::vec4 clip = vp * glm::vec4(sp * 1.01f, 1.0f);
			if (clip.w <= 1e-4f) continue;
			const float ndcX = clip.x / clip.w;
			const float ndcY = clip.y / clip.w;
			if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f) continue;
			const float sx = (ndcX * 0.5f + 0.5f) * w;
			const float sy = (1.0f - (ndcY * 0.5f + 0.5f)) * h;
			labels.push_back({ ImVec2(sx + 7.0f, sy - 7.0f), score, city.Capital, LD(city.Name) });
		}

		// 2. Most important cities first, so they win overlaps.
		std::sort(labels.begin(), labels.end(),
			[](const Lbl& a, const Lbl& b) { return a.rank > b.rank; });

		// 3. Draw, skipping any label whose box overlaps one already placed —
		//    de-clutters dense clusters without hiding isolated cities.
		//    Use the BACKGROUND draw list so labels sit above the globe but
		//    BELOW every ImGui window/menu (the foreground list bled through
		//    panels). Opening a window now correctly occludes the labels.
		ImDrawList* dl = ImGui::GetBackgroundDrawList();
		std::vector<ImVec4> taken;   // occupied boxes: (minX, minY, maxX, maxY)
		taken.reserve(labels.size());
		for (const auto& L : labels)
		{
			const ImVec2 sz = ImGui::CalcTextSize(L.name.c_str());
			const ImVec4 box(L.pos.x - 2.0f, L.pos.y - 1.0f,
			                 L.pos.x + sz.x + 2.0f, L.pos.y + sz.y + 1.0f);
			bool overlaps = false;
			for (const auto& t : taken)
				if (box.x < t.z && box.z > t.x && box.y < t.w && box.w > t.y)
				{ overlaps = true; break; }
			if (overlaps) continue;
			taken.push_back(box);
			const ImU32 col = L.capital ? IM_COL32(255, 226, 148, 245)   // gold
			                            : IM_COL32(255, 255, 255, 240);  // white
			dl->AddText(ImVec2(L.pos.x + 1.0f, L.pos.y + 1.0f), IM_COL32(0, 0, 0, 210), L.name.c_str());
			dl->AddText(L.pos, col, L.name.c_str());
		}
	}

	void HistoricalMapLayer::DrawLoadingOverlay()
	{
		if (!m_ShowLoading) return;

		ImGuiIO& io = ImGui::GetIO();
		m_LoadingTime += io.DeltaTime;

		// The splash covers the synchronous asset/data load (LazyInit). Hold just
		// under full until that finishes, then complete and fade. The background
		// world-data bootstrap keeps its own top-left progress overlay after the
		// splash is gone, so we don't block the app for the whole download.
		const float target = m_Initialized ? 1.0f : 0.85f;
		const float paced  = std::min(target, m_LoadingTime / 1.6f);
		m_LoadingProgress  = std::min(1.0f, std::max(m_LoadingProgress, paced));

		if (m_Initialized && m_LoadingProgress >= 0.999f && m_LoadingTime > 1.2f)
		{
			m_LoadingFade -= io.DeltaTime / 0.6f;
			if (m_LoadingFade <= 0.0f) { m_ShowLoading = false; return; }
		}

		DrawLoadingScreen(m_LoadingTime, m_LoadingProgress, m_LoadingFade,
			"CHRONICLE", "Charting the world as it was");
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
		// Push the *current* selection onto the back stack before changing it.
		if (pushHistory && m_Selected.has_value())
			m_NavHistory.push_back({ m_Selected->Civ.Name, m_Year });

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

	void HistoricalMapLayer::RenderGlobe()
	{
		// True 3D path: every vertex is a real world-space position; the
		// OrbitCamera handles all rotation and perspective. Back-face cull
		// is dot(vertex, cameraPos) > R^2 (the vertex normal at a sphere
		// point is the position direction).
		const glm::vec3 camPos = m_OrbitCamera.GetPosition();
		const float     R      = GlobeView::kRadius;
		const float     R2     = R * R;
		auto isFront = [&](const glm::vec3& v) { return glm::dot(v, camPos) > R2; };

		const glm::vec4 kGridCol   { 1.0f,  1.0f,  1.0f,  0.12f };
		const glm::vec4 kEquatorCol{ 1.0f,  0.95f, 0.6f,  0.55f };
		const glm::vec4 kTropicCol { 0.7f,  0.9f,  1.0f,  0.32f };
		const glm::vec4 kPolarCol  { 0.6f,  0.8f,  1.0f,  0.27f };
		const glm::vec4 kCoastCol  { 0.85f, 0.92f, 1.0f,  0.85f };

		// Moving sun, shared by the lit-globe shader and the fallback shading.
		const glm::vec3 sunDir = glm::normalize(glm::vec3(
			std::cos(m_Time * 0.05f) * 0.75f, 0.35f, std::sin(m_Time * 0.05f) * 0.75f));

		// M78: custom-shader lit globe (per-pixel lighting + Fresnel atmosphere).
		// Drawn first so it writes depth; the Renderer2D overlays composite on
		// top. Falls back to the textured-patch path below when not ready.
		const bool litGlobe = (m_ShowTerrain && m_UseGpuGlobe && m_EarthTexture && m_Globe.Ready());
		if (litGlobe)
		{
			// Clouds drift slowly westward; wrap the scroll offset to [0,1).
			const float cloudScroll = m_ShowClouds
				? (m_Time * 0.004f - std::floor(m_Time * 0.004f)) : 0.0f;
			m_Globe.Render(m_OrbitCamera.GetViewProjection(), camPos, sunDir,
				m_EarthTexture, m_NightTexture,
				m_ShowClouds ? m_CloudTexture : nullptr, cloudScroll);
		}

		// 0. Starfield — pseudo-random stars fixed on a distant sphere, gently
		//    twinkling. Positions are generated once (xorshift-seeded) and
		//    billboarded toward the camera every frame.
		{
			struct Star { glm::vec3 Pos; float Size; float Phase; };
			static const std::vector<Star> kStars = []()
			{
				std::vector<Star> v;
				v.reserve(220);
				uint32_t h = 0x9E3779B9u;
				auto rnd = [&h]()
				{
					h ^= h << 13; h ^= h >> 17; h ^= h << 5;
					return (float)(h % 10000u) / 10000.0f;
				};
				for (int i = 0; i < 220; ++i)
				{
					const float lat = glm::degrees(std::asin(rnd() * 2.0f - 1.0f));
					const float lon = rnd() * 360.0f - 180.0f;
					const glm::vec3 p =
						GlobeView::ToSphere({ lat, lon }) / GlobeView::kRadius * 1600.0f;
					v.push_back({ p, 1.6f + 3.2f * rnd(), rnd() * 6.2832f });
				}
				return v;
			}();

			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			for (const auto& st : kStars)
			{
				const glm::vec3 z = glm::normalize(camPos - st.Pos);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const float twinkle = 0.55f + 0.45f * std::sin(m_Time * 1.3f + st.Phase);
				glm::mat4 m(1.0f);
				m[0] = glm::vec4(x * st.Size, 0.0f);
				m[1] = glm::vec4(y * st.Size, 0.0f);
				m[2] = glm::vec4(z * st.Size, 0.0f);
				m[3] = glm::vec4(st.Pos, 1.0f);
				Hazel::Renderer2D::DrawQuad(m,
					glm::vec4{ 0.80f, 0.87f, 1.0f, 0.30f + 0.45f * twinkle });
			}
		}

		// 0b. Ocean planet (M79): a procedural shaded sphere — no photo texture,
		//     no custom shader. Sun-lit day/night, cool night side, icy poles,
		//     and a soft sub-solar sheen. Continents read from the coastline +
		//     border overlays drawn on top. Inset 0.995R so those float above.
		if (m_ShowTerrain && !litGlobe)
		{
			constexpr int kLonSteps = 128, kLatSteps = 64;
			const glm::vec3 camDir = glm::normalize(camPos);
			const glm::vec3 deepC(0.02f, 0.07f, 0.16f);   // night ocean
			const glm::vec3 dayC (0.10f, 0.34f, 0.60f);   // day ocean
			const glm::vec3 iceC (0.80f, 0.86f, 0.92f);   // polar ice
			for (int la = 0; la < kLatSteps; ++la)
			{
				const float lat0 = -90.0f + 180.0f * (float)la / (float)kLatSteps;
				const float lat1 = -90.0f + 180.0f * (float)(la + 1) / (float)kLatSteps;
				const float latMid = 0.5f * (lat0 + lat1);
				const float ice = std::min(1.0f, std::max(0.0f, (std::fabs(latMid) - 66.0f) / 24.0f));
				for (int lo = 0; lo < kLonSteps; ++lo)
				{
					const float lon0 = -180.0f + 360.0f * (float)lo / (float)kLonSteps;
					const float lon1 = -180.0f + 360.0f * (float)(lo + 1) / (float)kLonSteps;
					const glm::vec3 a = GlobeView::ToSphere({ lat0, lon0 }) * 0.995f;
					const glm::vec3 b = GlobeView::ToSphere({ lat0, lon1 }) * 0.995f;
					const glm::vec3 cc = GlobeView::ToSphere({ lat1, lon1 }) * 0.995f;
					const glm::vec3 d = GlobeView::ToSphere({ lat1, lon0 }) * 0.995f;
					const glm::vec3 nrm = glm::normalize(a + b + cc + d);
					if (glm::dot(nrm, camDir) < -0.25f) continue;   // far-side cull

					const float dsun = std::max(0.0f, glm::dot(nrm, sunDir));
					glm::vec3 col = deepC + (dayC - deepC) * dsun;                 // day/night
					col = glm::mix(col, iceC * (0.35f + 0.65f * dsun), ice);       // icy poles
					col += glm::vec3(1.0f) * (std::pow(dsun, 8.0f) * 0.12f);       // sub-solar sheen
					const float warm = std::exp(-std::pow((dsun - 0.06f) / 0.10f, 2.0f));
					col += glm::vec3(0.35f, 0.15f, 0.05f) * warm * 0.22f;          // sunset band
					const glm::vec4 c4{ std::min(1.0f, col.r), std::min(1.0f, col.g),
					                    std::min(1.0f, col.b), 1.0f };
					Hazel::Renderer2D::DrawTriangle(a, b, cc, c4);
					Hazel::Renderer2D::DrawTriangle(a, cc, d, c4);
				}
			}
		}

		// Stroke a great-circle arc between two lat/lon points; each sub-segment
		// is drawn only if BOTH endpoints face the camera (back-face cull).
		auto strokeArc = [&](LatLon start, LatLon end, int segments, const glm::vec4& col)
		{
			const glm::vec3 sA = GlobeView::ToSphere(start);
			const glm::vec3 sB = GlobeView::ToSphere(end);
			glm::vec3 prev = GlobeView::Slerp(sA, sB, 0.0f);
			bool prevFront = isFront(prev);
			for (int i = 1; i <= segments; ++i)
			{
				const float t = (float)i / (float)segments;
				glm::vec3 next = GlobeView::Slerp(sA, sB, t);
				bool nextFront = isFront(next);
				if (prevFront && nextFront)
				{
					// Pass real 3D world positions — the perspective camera does the rest.
					glm::vec3 a = prev;
					glm::vec3 b = next;
					Hazel::Renderer2D::DrawLine(a, b, col);
				}
				prev = next;
				prevFront = nextFront;
			}
		};

		// 1. Globe body — a camera-facing disc placed at the *back* of the
		//    sphere so depth-test occludes any wires that would otherwise
		//    bleed through from behind. Uses Renderer2D::DrawQuad(transform).
		{
			const glm::vec3 toCam = glm::normalize(camPos);   // origin → camera
			const glm::vec3 discCenter = -toCam * R * 0.999f; // just inside the back hemisphere
			// Build an orthonormal basis with z (the disc's normal) facing the camera.
			const glm::vec3 zAxis = toCam;
			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			glm::vec3 xAxis = glm::cross(worldUp, zAxis);
			if (glm::length(xAxis) < 1e-3f) xAxis = glm::vec3(1.0f, 0.0f, 0.0f);
			xAxis = glm::normalize(xAxis);
			const glm::vec3 yAxis = glm::cross(zAxis, xAxis);

			// Backdrop as a *filled circle* (not a quad) — a square quad's four
			// corners poked out past the round globe silhouette. DrawCircle with
			// thickness 1.0 fills the whole disc; sized just inside the ocean
			// limb (0.993R) so no dark rim shows.
			const float discSize = 2.0f * R * 0.993f;
			glm::mat4 m(1.0f);
			m[0] = glm::vec4(xAxis * discSize, 0.0f);
			m[1] = glm::vec4(yAxis * discSize, 0.0f);
			m[2] = glm::vec4(zAxis * discSize, 0.0f);
			m[3] = glm::vec4(discCenter,       1.0f);
			// The lit-globe shader already fills the sphere; only the fallback
			// needs this dark base disc behind the wireframe.
			if (!litGlobe)
				Hazel::Renderer2D::DrawCircle(m, glm::vec4{ 0.05f, 0.08f, 0.14f, 1.0f }, 1.0f, 0.01f);

			// 1b. Atmosphere glow — soft camera-facing rings hugging the
			//     silhouette (Renderer2D::DrawCircle with a wide fade). Two
			//     layers: a bright inner rim and a faint outer halo.
			auto glowRing = [&](float scale, float thickness, float fade, const glm::vec4& col)
			{
				glm::mat4 gm(1.0f);
				gm[0] = glm::vec4(xAxis * scale, 0.0f);
				gm[1] = glm::vec4(yAxis * scale, 0.0f);
				gm[2] = glm::vec4(zAxis * scale, 0.0f);
				gm[3] = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
				Hazel::Renderer2D::DrawCircle(gm, col, thickness, fade);
			};
			glowRing(2.0f * R * 1.035f, 0.09f, 0.30f, { 0.35f, 0.60f, 1.00f, 0.40f });
			glowRing(2.0f * R * 1.120f, 0.15f, 0.60f, { 0.22f, 0.42f, 0.90f, 0.16f });
		}

		// 2. Graticule + Tropics + polar circles. These crisscross lines look
		//    cluttered over a real satellite texture, so only draw them for the
		//    procedural globe (photoreal Earth already reads as a planet).
		if (!litGlobe)
		{
			for (int lon = -180; lon < 180; lon += 30)
			{
				const bool isPrime = (lon == 0);
				strokeArc({ -89.0f, (float)lon }, { 89.0f, (float)lon }, 36,
					isPrime ? kEquatorCol : kGridCol);
			}
			for (int lat = -60; lat <= 60; lat += 30)
			{
				const bool isEquator = (lat == 0);
				const glm::vec4& col = isEquator ? kEquatorCol : kGridCol;
				for (int lon = -180; lon < 180; lon += 30)
					strokeArc({ (float)lat, (float)lon }, { (float)lat, (float)(lon + 30) }, 6, col);
			}
			for (float latF : { 23.44f, -23.44f })
				for (int lon = -180; lon < 180; lon += 30)
					strokeArc({ latF, (float)lon }, { latF, (float)(lon + 30) }, 6, kTropicCol);
			for (float latF : { 66.56f, -66.56f })
				for (int lon = -180; lon < 180; lon += 30)
					strokeArc({ latF, (float)lon }, { latF, (float)(lon + 30) }, 6, kPolarCol);
		}

		// 2b. Land fill (M80) — the continents, filled as shaded triangles just
		//     above the ocean sphere so the globe reads as Earth, not a blank
		//     water world. Each continent was ear-clipped once in LazyInit; here
		//     we sun-shade every front-facing triangle (day/night), tinting the
		//     ice continents (Greenland / Antarctica) toward white.
		//     Skipped under the photoreal globe — the real texture is the land.
		if (m_ShowTerrain && !litGlobe)
		{
			const glm::vec3 landNight(0.05f, 0.08f, 0.07f);   // dark night land
			const glm::vec3 iceDay   (0.82f, 0.87f, 0.92f);   // sunlit ice
			const glm::vec3 iceNight (0.12f, 0.16f, 0.22f);   // night ice
			constexpr float kLandR = 0.997f;

			// Latitude-based biome color — rough Earth banding so the land isn't
			// one flat green: rainforest → desert → temperate → boreal → tundra.
			auto biome = [](float lat) -> glm::vec3
			{
				const float a = std::fabs(lat);
				const glm::vec3 trop(0.20f, 0.40f, 0.16f);   // equatorial rainforest
				const glm::vec3 arid(0.62f, 0.52f, 0.32f);   // subtropical desert
				const glm::vec3 temp(0.28f, 0.40f, 0.20f);   // temperate forest
				const glm::vec3 bor (0.34f, 0.37f, 0.26f);   // boreal olive
				const glm::vec3 tund(0.58f, 0.58f, 0.55f);   // tundra grey
				if (a < 18.0f) return glm::mix(trop, arid, (a / 18.0f) * 0.6f);
				if (a < 32.0f) return glm::mix(arid, temp, (a - 18.0f) / 14.0f);
				if (a < 50.0f) return temp;
				if (a < 62.0f) return glm::mix(temp, bor,  (a - 50.0f) / 12.0f);
				if (a < 72.0f) return glm::mix(bor,  tund, (a - 62.0f) / 10.0f);
				return tund;
			};

			// Draw one small land patch, sun-shaded. Vertices are lat/lon; each
			// is projected onto the sphere so the patch hugs the surface.
			auto drawPatch = [&](const LatLon& A, const LatLon& B, const LatLon& C,
			                     bool icy)
			{
				const glm::vec3 sa = GlobeView::ToSphere(A) * kLandR;
				const glm::vec3 sb = GlobeView::ToSphere(B) * kLandR;
				const glm::vec3 sc = GlobeView::ToSphere(C) * kLandR;
				if (!isFront(sa) || !isFront(sb) || !isFront(sc)) return;
				const float midLat = (A.Latitude + B.Latitude + C.Latitude) / 3.0f;
				const glm::vec3 dayC   = icy ? iceDay   : biome(midLat);
				const glm::vec3 nightC = icy ? iceNight : landNight;
				const glm::vec3 nrm = glm::normalize(sa + sb + sc);
				const float dsun = std::max(0.0f, glm::dot(nrm, sunDir));
				glm::vec3 col = nightC + (dayC - nightC) * dsun;
				col += glm::vec3(1.0f) * (std::pow(dsun, 10.0f) * 0.06f);         // faint sheen
				const float warm = std::exp(-std::pow((dsun - 0.06f) / 0.10f, 2.0f));
				col += glm::vec3(0.35f, 0.16f, 0.06f) * warm * 0.30f;             // sunset band
				Hazel::Renderer2D::DrawTriangle(sa, sb, sc,
					glm::vec4{ std::min(1.0f, col.r), std::min(1.0f, col.g),
					           std::min(1.0f, col.b), 1.0f });
			};

			// Uniformly subdivide a lat/lon triangle into n^2 sub-triangles so
			// large continent triangles don't chord below the ocean sphere.
			// Lattice L(i,j) = A + (B-A)*i/n + (C-A)*j/n, for i+j <= n.
			auto fillTri = [&](const LatLon& A, const LatLon& B, const LatLon& C, bool icy)
			{
				auto span = [](float a, float b, float c) {
					return std::max(a, std::max(b, c)) - std::min(a, std::min(b, c));
				};
				const float ext = std::max(span(A.Latitude, B.Latitude, C.Latitude),
				                           span(A.Longitude, B.Longitude, C.Longitude));
				const int n = std::max(1, std::min(10, (int)std::ceil(ext / 6.0f)));
				auto L = [&](int i, int j) {
					const float u = (float)i / n, v = (float)j / n;
					return LatLon{
						A.Latitude  + (B.Latitude  - A.Latitude)  * u + (C.Latitude  - A.Latitude)  * v,
						A.Longitude + (B.Longitude - A.Longitude) * u + (C.Longitude - A.Longitude) * v };
				};
				for (int i = 0; i < n; ++i)
					for (int j = 0; j < n - i; ++j)
					{
						drawPatch(L(i, j), L(i + 1, j), L(i, j + 1), icy);   // up
						if (i + j < n - 1)
							drawPatch(L(i + 1, j), L(i + 1, j + 1), L(i, j + 1), icy);   // down
					}
			};

			for (size_t ci = 0; ci < m_LandTris.size() && ci < m_Coastlines.size(); ++ci)
			{
				const std::string& name = m_Coastlines[ci].Name;
				// Antarctica's outline is an open ring spanning all longitudes;
				// lat/lon triangulation smears it, so skip it — the icy-pole
				// shading of the ocean sphere already covers the south pole.
				if (name == "Antarctica") continue;
				const bool icy = (name == "Greenland");
				const auto& tris = m_LandTris[ci];
				for (size_t i = 0; i + 2 < tris.size(); i += 3)
					fillTri(tris[i], tris[i + 1], tris[i + 2], icy);
			}
		}

		// 3. Coastlines — coarse outlines, only for the procedural globe. The
		//    photoreal texture already shows real coastlines, so drawing these
		//    on top just looks like ugly wireframe.
		if (!litGlobe)
			for (const auto& coast : m_Coastlines)
			{
				const auto& p = coast.Points;
				for (size_t i = 1; i < p.size(); ++i)
					strokeArc(p[i - 1], p[i], 6, kCoastCol);
			}

		// 3b. Tectonic plates (M39). Two layers, visually distinct:
		//     NOW   = bright solid boundary outline.
		//     PAST  = translucent tinted ghost fill + dimmer outline at the
		//             rewound position, plus a motion trail arc from past
		//             centroid to present centroid.
		if (m_ShowPlates)
		{
			const bool drift = m_DriftMa > 0.5f;
			for (const auto& plate : m_Plates)
			{
				const glm::vec3 pc = ColorForCiv(plate.Name);
				const glm::vec4 nowCol  { pc.r, pc.g, pc.b, 0.95f };
				const glm::vec4 pastCol { pc.r, pc.g, pc.b, 0.40f };
				const glm::vec4 fillCol { pc.r, pc.g, pc.b, 0.16f };

				const size_t n = plate.Ring.size();

				if (drift)
				{
					// Ghost fill at the rewound position.
					for (size_t i = 0; i + 2 < plate.Triangles.size(); i += 3)
					{
						const glm::vec3 sa = GlobeView::ToSphere(plate.RewindPoint(plate.Triangles[i],     m_DriftMa));
						const glm::vec3 sb = GlobeView::ToSphere(plate.RewindPoint(plate.Triangles[i + 1], m_DriftMa));
						const glm::vec3 sc = GlobeView::ToSphere(plate.RewindPoint(plate.Triangles[i + 2], m_DriftMa));
						if (!isFront(sa) || !isFront(sb) || !isFront(sc)) continue;
						Hazel::Renderer2D::DrawTriangle(sa * 1.001f, sb * 1.001f, sc * 1.001f, fillCol);
					}
					// Ghost outline.
					for (size_t i = 0; i < n; ++i)
						strokeArc(plate.RewindPoint(plate.Ring[i], m_DriftMa),
						          plate.RewindPoint(plate.Ring[(i + 1) % n], m_DriftMa),
						          6, pastCol);
					// Motion trail: past centroid → present centroid.
					if (n > 0)
					{
						LatLon centroid{ 0.0f, 0.0f };
						for (const auto& v : plate.Ring)
						{
							centroid.Latitude  += v.Latitude / (float)n;
							centroid.Longitude += v.Longitude / (float)n;
						}
						strokeArc(plate.RewindPoint(centroid, m_DriftMa), centroid, 16,
							glm::vec4{ 1.0f, 0.85f, 0.35f, 0.75f });
					}
				}

				// Present-day boundary — always the bright reference layer.
				for (size_t i = 0; i < n; ++i)
					strokeArc(plate.Ring[i], plate.Ring[(i + 1) % n], 6, nowCol);
			}
		}

		// 4. Region overlays.
		if (m_ShowOverlays)
		{
			const float pulse = 0.5f + 0.5f * std::sin(m_Time * 3.5f);
			const auto activeList = m_Regions.ActiveAt(m_Year);
			// Density guard (M63): with the country-level world layer there
			// can be 200+ polities at once — slim outlines, fill only the
			// selected one, so the frame rate survives.
			const bool dense   = activeList.size() > 30;
			const int  arcSegs = dense ? (litGlobe ? 4 : 2) : 6;
			for (const auto& active : activeList)
			{
				const Civilization&   civ  = *active.Civ;
				const RegionSnapshot& snap = *active.Snap;
				const bool isSelected = m_Selected.has_value() &&
				                        m_Selected->Civ.Name == civ.Name;
				// Over the photoreal texture, a wall of 200+ colored borders
				// looks messy. Show borders only for the selected polity there;
				// the procedural globe still shows them all for context.
				if (litGlobe && dense && !isSelected)
					continue;
				const glm::vec3 civColor = ColorForCiv(civ.Name);
				const float a = isSelected ? (0.6f + 0.4f * pulse) : 1.0f;
				const glm::vec4 outlineCol{ civColor.r, civColor.g, civColor.b, a };
				const float fillAlpha = isSelected ? 0.38f : 0.22f;
				const glm::vec4 fillCol{ civColor.r, civColor.g, civColor.b, fillAlpha };

				// Solid tinted fill on the sphere surface. Each cached
				// triangle's vertices go through ToSphere and are lifted
				// slightly along the surface normal so they sit above the
				// back-disc and below the outlines. Drawn only when all three
				// vertices face the camera.
				if (!dense || isSelected)
					for (size_t i = 0; i + 2 < snap.Triangles.size(); i += 3)
					{
						const glm::vec3 sa = GlobeView::ToSphere(snap.Triangles[i]);
						const glm::vec3 sb = GlobeView::ToSphere(snap.Triangles[i + 1]);
						const glm::vec3 sc = GlobeView::ToSphere(snap.Triangles[i + 2]);
						if (!isFront(sa) || !isFront(sb) || !isFront(sc)) continue;
						const float lift = 1.002f;
						Hazel::Renderer2D::DrawTriangle(sa * lift, sb * lift, sc * lift, fillCol);
					}

				for (const auto& ring : snap.Rings)
				{
					const size_t n = ring.size();
					for (size_t i = 0; i < n; ++i)
						strokeArc(ring[i], ring[(i + 1) % n], arcSegs, outlineCol);
				}
			}
		}

		// 4b. City markers (M80/M84) — the cities layer is the PRESENT-DAY world:
		//     every current city always shows at full strength, independent of
		//     the timeline. The year slider only drives the region/territory
		//     layer above; cities are the constant geographic reference.
		{
			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			const int minScore = CityMinScore();
			for (const auto& city : m_Cities.All())
			{
				if (CityScore(city) < minScore) continue;   // zoom tier

				const glm::vec3 surface = GlobeView::ToSphere(city.Location);
				if (!isFront(surface)) continue;

				const glm::vec3 z = glm::normalize(camPos - surface);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 pos = surface + z * 0.35f;

				auto billboard = [&](float s) {
					glm::mat4 m(1.0f);
					m[0] = glm::vec4(x * s, 0.0f);
					m[1] = glm::vec4(y * s, 0.0f);
					m[2] = glm::vec4(z * s, 0.0f);
					m[3] = glm::vec4(pos,   1.0f);
					return m;
				};

				// Bigger dots for bigger cities; capitals get a gold ring.
				const float pf = city.Population > 8000000 ? 1.35f
				               : city.Population > 2000000 ? 1.1f : 0.9f;
				if (city.Capital)
				{
					// Gold star-ish: outer ring + warm core.
					Hazel::Renderer2D::DrawQuad(billboard(3.1f * pf),
						glm::vec4{ 1.0f, 0.82f, 0.35f, 0.22f });
					Hazel::Renderer2D::DrawQuad(billboard(1.9f * pf),
						glm::vec4{ 1.0f, 0.86f, 0.42f, 0.95f });
					Hazel::Renderer2D::DrawQuad(billboard(0.8f * pf),
						glm::vec4{ 1.0f, 0.98f, 0.85f, 1.0f });
				}
				else
				{
					Hazel::Renderer2D::DrawQuad(billboard(2.4f * pf),
						glm::vec4{ 0.75f, 0.88f, 1.0f, 0.16f });
					Hazel::Renderer2D::DrawQuad(billboard(1.4f * pf),
						glm::vec4{ 0.90f, 0.96f, 1.0f, 0.95f });
				}
			}
		}

		// 4c. Person markers — purple diamonds at each person's birthplace,
		//     visible only when the person is alive at the current year.
		{
			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			for (const auto& pr : m_People.All())
			{
				if (!pr.AliveAt(m_Year)) continue;
				const glm::vec3 surface = GlobeView::ToSphere(pr.BirthPlace);
				if (!isFront(surface)) continue;
				const glm::vec3 z = glm::normalize(camPos - surface);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 pos = surface + z * 0.4f;
				glm::mat4 m(1.0f);
				const float s = 1.1f;
				m[0] = glm::vec4(x * s, 0.0f);
				m[1] = glm::vec4(y * s, 0.0f);
				m[2] = glm::vec4(z * s, 0.0f);
				m[3] = glm::vec4(pos,   1.0f);
				Hazel::Renderer2D::DrawQuad(m, glm::vec4{ 0.85f, 0.55f, 1.0f, 0.9f });
			}
		}

		// 5. Event markers — billboarded toward the camera so they always face you.
		{
			constexpr int   kEventWindow = 50;
			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			const float ringPulse = 0.5f + 0.5f * std::sin(m_Time * 5.0f);
			for (const auto& e : m_Events.ActiveNear(m_Year, kEventWindow))
			{
				const int dy = std::abs(e.Year - m_Year);
				const float closeness = 1.0f - (float)dy / (float)kEventWindow;
				const glm::vec3 surface = GlobeView::ToSphere(e.Location);
				if (!isFront(surface)) continue;

				// Billboard basis: z-axis points from surface point to camera.
				const glm::vec3 z = glm::normalize(camPos - surface);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 surfaceOut = surface + z * 0.5f;  // lifted slightly off the sphere

				const float ringR = 2.0f + 1.5f * ringPulse * closeness;
				// Marker hue by source: current affairs = red (M74), other AI =
				// amber (M72), curated = gold.
				const glm::vec3 hue = e.Current ? glm::vec3(0.90f, 0.32f, 0.28f)
				                    : e.FromAi  ? glm::vec3(0.93f, 0.58f, 0.28f)
				                                : glm::vec3(1.0f, 0.9f, 0.5f);
				const glm::vec4 dotCol { hue.r, hue.g, hue.b, 0.6f + 0.4f * closeness };
				const glm::vec4 ringCol{ hue.r, hue.g, hue.b, (0.5f + 0.5f * ringPulse) * closeness };

				// Solid dot quad (billboarded).
				{
					glm::mat4 m(1.0f);
					const float s = 1.2f;
					m[0] = glm::vec4(x * s, 0.0f);
					m[1] = glm::vec4(y * s, 0.0f);
					m[2] = glm::vec4(z * s, 0.0f);
					m[3] = glm::vec4(surfaceOut, 1.0f);
					Hazel::Renderer2D::DrawQuad(m, dotCol);
				}
				// Pulsing ring around it.
				constexpr int kRingSeg = 16;
				for (int i = 0; i < kRingSeg; ++i)
				{
					const float t0 = (float)i       / kRingSeg * glm::two_pi<float>();
					const float t1 = (float)(i + 1) / kRingSeg * glm::two_pi<float>();
					glm::vec3 a = surfaceOut + ringR * (std::cos(t0) * x + std::sin(t0) * y);
					glm::vec3 b = surfaceOut + ringR * (std::cos(t1) * x + std::sin(t1) * y);
					Hazel::Renderer2D::DrawLine(a, b, ringCol);
				}
			}
		}

		// 5b. Relationship web (M77): when a civilization is selected, draw
		//     great-circle arcs from its territory centre to its events, its
		//     people's birthplaces, and the related civs it mentions — so the
		//     "everything connected to this target" is visible on the globe.
		if (m_Selected.has_value())
		{
			const Civilization& sc = m_Selected->Civ;
			const RegionSnapshot* ss = sc.SnapshotAt(m_Year);
			const BoundingBox& bb = ss ? ss->BBox : m_Selected->Snapshot.BBox;
			const LatLon origin{ (bb.MinLat + bb.MaxLat) * 0.5f, (bb.MinLon + bb.MaxLon) * 0.5f };
			const float flow = 0.55f + 0.45f * std::sin(m_Time * 2.0f);

			// Events of this civ (gold).
			const glm::vec4 evCol{ 1.00f, 0.80f, 0.40f, 0.25f + 0.45f * flow };
			int ec = 0;
			for (const auto& e : m_Events.All())
			{
				if (e.CivName != sc.Name) continue;
				if (std::abs(e.Year - m_Year) > 500) continue;
				strokeArc(origin, e.Location, 24, evCol);
				if (++ec >= 16) break;
			}
			// People of this civ — birthplaces (purple).
			const glm::vec4 pCol{ 0.85f, 0.55f, 1.00f, 0.22f + 0.45f * flow };
			int pc = 0;
			for (const auto& pr : m_People.All())
			{
				if (pr.CivName != sc.Name) continue;
				strokeArc(origin, pr.BirthPlace, 24, pCol);
				if (++pc >= 14) break;
			}
			// Related civs it mentions — centre to centre (teal).
			const glm::vec4 mCol{ 0.35f, 0.90f, 0.80f, 0.28f + 0.45f * flow };
			for (const auto& mname : sc.Mentions)
			{
				for (const auto& c : m_Regions.All())
				{
					if (c.Name != mname) continue;
					const RegionSnapshot* ms = c.SnapshotAt(m_Year);
					if (!ms && c.Snapshots.empty()) break;
					const BoundingBox& mb = ms ? ms->BBox : c.Snapshots.front().BBox;
					const LatLon target{ (mb.MinLat + mb.MaxLat) * 0.5f,
					                     (mb.MinLon + mb.MaxLon) * 0.5f };
					strokeArc(origin, target, 32, mCol);
					break;
				}
			}

			// Pulsing highlight ring at the target's centre.
			const glm::vec3 surface = GlobeView::ToSphere(origin);
			if (isFront(surface))
			{
				const glm::vec3 z = glm::normalize(camPos - surface);
				const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 c0 = surface + z * 0.5f;
				const float ringR = 3.0f + 1.2f * flow;
				const glm::vec4 hc{ 1.0f, 0.92f, 0.55f, 0.9f };
				constexpr int seg = 24;
				for (int i = 0; i < seg; ++i)
				{
					const float t0 = (float)i       / seg * glm::two_pi<float>();
					const float t1 = (float)(i + 1) / seg * glm::two_pi<float>();
					glm::vec3 aa = c0 + ringR * (std::cos(t0) * x + std::sin(t0) * y);
					glm::vec3 bb2 = c0 + ringR * (std::cos(t1) * x + std::sin(t1) * y);
					Hazel::Renderer2D::DrawLine(aa, bb2, hc);
				}
			}
		}

		// 6. Last-click marker — small billboard at the clicked surface point.
		if (m_HasLastClick)
		{
			const glm::vec3 surface = GlobeView::ToSphere(m_LastClickLatLon);
			if (isFront(surface))
			{
				const glm::vec3 z = glm::normalize(camPos - surface);
				const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 pos = surface + z * 0.4f;

				glm::mat4 m(1.0f);
				const float s = 2.0f;
				m[0] = glm::vec4(x * s, 0.0f);
				m[1] = glm::vec4(y * s, 0.0f);
				m[2] = glm::vec4(z * s, 0.0f);
				m[3] = glm::vec4(pos,   1.0f);
				Hazel::Renderer2D::DrawQuad(m, glm::vec4{ 1.0f, 0.25f, 0.25f, 1.0f });
			}
		}
	}

	void HistoricalMapLayer::DrawTimelineRibbon()
	{
		// A horizontal strip spanning [m_YearMin, m_YearMax]. Every event in
		// the database is a colored tick; the current year is a bright cursor.
		// Click or drag anywhere on the strip to scrub time; hover to preview
		// the events under the mouse.
		const float height = 44.0f;
		const float width  = ImGui::GetContentRegionAvail().x;
		if (width < 60.0f) return;

		ImDrawList* dl = ImGui::GetWindowDrawList();
		const ImVec2 p0 = ImGui::GetCursorScreenPos();
		const ImVec2 p1 = ImVec2(p0.x + width, p0.y + height);

		ImGui::InvisibleButton("##timeline_ribbon", ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		const bool active  = ImGui::IsItemActive();

		// Background + border.
		dl->AddRectFilled(p0, p1, IM_COL32(24, 28, 40, 255), 4.0f);
		dl->AddRect(p0, p1, IM_COL32(72, 82, 104, 255), 4.0f);

		const float span = (float)(m_YearMax - m_YearMin);
		auto yearToX = [&](float y)
		{
			return p0.x + (y - (float)m_YearMin) / span * width;
		};
		auto xToYear = [&](float x)
		{
			const float t = glm::clamp((x - p0.x) / width, 0.0f, 1.0f);
			return m_YearMin + (int)(t * span + 0.5f);
		};

		// Millennium gridlines + labels.
		for (int y = -3000; y <= 2000; y += 1000)
		{
			if (y < m_YearMin || y > m_YearMax) continue;
			const float x = yearToX((float)y);
			dl->AddLine(ImVec2(x, p0.y + 2.0f), ImVec2(x, p1.y - 2.0f),
				IM_COL32(255, 255, 255, 26), 1.0f);
			char lbl[16];
			std::snprintf(lbl, sizeof(lbl), "%d", y);
			dl->AddText(ImVec2(x + 2.0f, p1.y - 15.0f), IM_COL32(160, 170, 190, 140), lbl);
		}

		// Event ticks, tinted by owning civ.
		const auto& all = m_Events.All();
		for (size_t i = 0; i < all.size(); ++i)
		{
			const auto& e = all[i];
			if (e.Year < m_YearMin || e.Year > m_YearMax) continue;
			const float x = yearToX((float)e.Year);
			glm::vec3 c = e.CivName.empty()
				? glm::vec3(1.0f, 0.85f, 0.45f)
				: ColorForCiv(e.CivName);
			const bool isSel = ((int)i == m_SelectedEventIndex);
			const ImU32 col = IM_COL32((int)(c.r * 255), (int)(c.g * 255), (int)(c.b * 255),
				isSel ? 255 : 190);
			const float top = isSel ? p0.y + 3.0f : p0.y + 8.0f;
			const float bot = isSel ? p1.y - 3.0f : p1.y - 8.0f;
			dl->AddLine(ImVec2(x, top), ImVec2(x, bot), col, isSel ? 3.0f : 1.5f);
		}

		// Current-year cursor.
		{
			const float cx = yearToX((float)m_Year);
			dl->AddLine(ImVec2(cx, p0.y), ImVec2(cx, p1.y), IM_COL32(255, 255, 255, 230), 2.0f);
			dl->AddTriangleFilled(
				ImVec2(cx - 5.0f, p0.y),
				ImVec2(cx + 5.0f, p0.y),
				ImVec2(cx, p0.y + 7.0f),
				IM_COL32(255, 255, 255, 230));
		}

		// Scrub: click or drag moves the year.
		if (active)
		{
			m_Year = xToYear(ImGui::GetIO().MousePos.x);
			m_FractionalYear = 0.0f;
		}

		// Hover preview: events within ~1% of the span around the mouse year.
		if (hovered && !active)
		{
			const int hoverYear = xToYear(ImGui::GetIO().MousePos.x);
			const int tol = std::max(5, (int)(span * 0.01f));
			int found = 0;
			std::string tip = FormatYear(hoverYear);
			for (const auto& e : all)
			{
				if (std::abs(e.Year - hoverYear) > tol) continue;
				tip += "\n" + FormatYear(e.Year) + "  " + LD(e.Name);
				if (++found >= 6) { tip += "\n..."; break; }
			}
			ImGui::SetTooltip("%s", tip.c_str());
		}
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
					       std::to_string((int)km) + " km apart.\n";
					++simCount;
				}
			}
			// Shared themes — intersection of token sets, longest words first.
			{
				std::vector<std::string> shared;
				for (const auto& t : A.Tokens)
					if (B.Tokens.count(t)) shared.push_back(t);
				std::sort(shared.begin(), shared.end(),
					[](const std::string& x, const std::string& y)
					{ return x.size() != y.size() ? x.size() > y.size() : x < y; });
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
					out += "- Geographically distant: about " +
					       std::to_string((int)km) + " km apart.\n";
			}
			// Distinctive themes on each side.
			{
				auto uniques = [](const Item& X, const Item& Y)
				{
					std::vector<std::string> u;
					for (const auto& t : X.Tokens)
						if (!Y.Tokens.count(t)) u.push_back(t);
					std::sort(u.begin(), u.end(),
						[](const std::string& x, const std::string& y)
						{ return x.size() != y.size() ? x.size() > y.size() : x < y; });
					if (u.size() > 4) u.resize(4);
					std::string joined;
					for (size_t i = 0; i < u.size(); ++i) joined += (i ? ", " : "") + u[i];
					return joined;
				};
				const std::string ua = uniques(A, B), ub = uniques(B, A);
				if (!ua.empty()) out += "- Distinctive to " + A.Name + ": " + ua + ".\n";
				if (!ub.empty()) out += "- Distinctive to " + B.Name + ": " + ub + ".\n";
			}
		}

		out += "\nTip: every word above is clickable - it opens the Reader.";
		return out;
	}

	void HistoricalMapLayer::DrawLinkedText(const std::string& text, const char* id)
	{
		// Lay the text out word by word so each word is its own ImGui item.
		// Hover underlines; PRESS on a word and RELEASE on the same word to
		// search it; press-DRAG across several words to select a phrase
		// (highlighted live) and search the whole phrase on release.
		ImGui::PushID(id);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f, 3.0f));

		// Stale-drag guard: the owning widget may have been closed while the
		// button was down; if the mouse is already up and no release event is
		// pending this frame, drop the in-progress drag (keep selections).
		if (m_LinkSelDragging && m_LinkSelId == id &&
		    !ImGui::IsMouseDown(0) && !ImGui::IsMouseReleased(0))
		{
			m_LinkSelDragging = false;
			m_LinkSelId.clear();
		}

		const bool mine = (m_LinkSelDragging || m_LinkSelHasSelection) &&
		                  m_LinkSelId == id;
		const int selLo = mine ? std::min(m_LinkSelAnchor, m_LinkSelEnd) : -1;
		const int selHi = mine ? std::max(m_LinkSelAnchor, m_LinkSelEnd) : -1;

		const float rightEdge = ImGui::GetWindowContentRegionMax().x;
		const size_t n = text.size();
		size_t i = 0;
		int wordIdx = 0;
		bool lineStart = true;

		// Words collected this frame while a drag is active, so the phrase
		// can be joined on release. NOTE: never call OpenReader mid-loop —
		// `text` may alias state OpenReader replaces (the Reader's own body).
		std::vector<std::string> dragWords;
		bool pendingConfirm = false;   // left-click on the active selection
		bool pendingMenu    = false;   // right-click → context menu
		std::string pendingWord;       // plain single-word click → search

		while (i < n)
		{
			const char c = text[i];
			if (c == '\n')
			{
				ImGui::NewLine();
				lineStart = true;
				++i;
				continue;
			}
			if (std::isspace((unsigned char)c)) { ++i; continue; }

			// Tokenize: an ASCII word runs to the next whitespace or the
			// start of a multi-byte sequence; a CJK character is ONE token,
			// so Chinese wraps at any character and selects char-by-char
			// (Chinese text has no spaces to split on).
			size_t j = i;
			if ((unsigned char)text[i] < 0x80)
			{
				while (j < n && (unsigned char)text[j] < 0x80 &&
				       !std::isspace((unsigned char)text[j])) ++j;
			}
			else
			{
				const unsigned char c0 = (unsigned char)text[i];
				const size_t len = (c0 >= 0xF0) ? 4 : (c0 >= 0xE0) ? 3 : 2;
				j = std::min(n, i + len);
			}
			const std::string word = text.substr(i, j - i);
			i = j;
			// Was there a real space after this token in the source text?
			const bool srcSpaceAfter =
				(i < n) && text[i] != '\n' && std::isspace((unsigned char)text[i]);

			const float w = ImGui::CalcTextSize(word.c_str()).x;
			if (!lineStart && ImGui::GetCursorPosX() + w > rightEdge)
				ImGui::NewLine();

			ImGui::TextUnformatted(word.c_str());

			// Selection highlight (uses last frame's range for words already
			// drawn — one frame of lag, visually fine).
			if (mine && wordIdx >= selLo && wordIdx <= selHi)
			{
				const ImVec2 mn = ImGui::GetItemRectMin();
				const ImVec2 mx = ImGui::GetItemRectMax();
				ImGui::GetWindowDrawList()->AddRectFilled(
					mn, mx, IM_COL32(50, 170, 255, 70), 2.0f);
			}
			if (m_LinkSelDragging && m_LinkSelId == id)
				dragWords.push_back(word);

			// Rect-based hover: unlike IsItemHovered(), this keeps working
			// while the mouse button is held mid-drag, which is exactly when
			// we need to extend the selection.
			{
				const ImVec2 mn = ImGui::GetItemRectMin();
				const ImVec2 mx = ImGui::GetItemRectMax();
				const bool overWord =
					ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
					ImGui::IsMouseHoveringRect(mn, mx);
				if (overWord)
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::GetWindowDrawList()->AddLine(
						ImVec2(mn.x, mx.y), ImVec2(mx.x, mx.y),
						IM_COL32(120, 180, 255, 220), 1.0f);

					const bool inSelection = m_LinkSelHasSelection &&
						m_LinkSelId == id && wordIdx >= selLo && wordIdx <= selHi;

					if (ImGui::IsMouseClicked(0))
					{
						if (inSelection)
						{
							// Left-click ON the highlighted phrase = confirm.
							pendingConfirm = true;
						}
						else
						{
							// Start a (potential) new selection at this word.
							m_LinkSelHasSelection = false;
							m_LinkSelDragging = true;
							m_LinkSelId     = id;
							m_LinkSelAnchor = wordIdx;
							m_LinkSelEnd    = wordIdx;
						}
					}
					else if (m_LinkSelDragging && m_LinkSelId == id && ImGui::IsMouseDown(0))
					{
						// Extend the selection while dragging.
						m_LinkSelEnd = wordIdx;
					}
					else if (ImGui::IsMouseClicked(1))
					{
						// Right-click: select this word if nothing is
						// selected here, then open the context menu.
						if (!inSelection)
						{
							std::string w = word;
							while (!w.empty() && std::ispunct((unsigned char)w.front()))
								w.erase(w.begin());
							while (!w.empty() && std::ispunct((unsigned char)w.back()))
								w.pop_back();
							m_LinkSelHasSelection = true;
							m_LinkSelDragging = false;
							m_LinkSelId     = id;
							m_LinkSelAnchor = m_LinkSelEnd = wordIdx;
							m_LinkSelPhrase = w;
						}
						pendingMenu = true;
					}
				}
			}

			// Spacing follows the source: a real space renders as a word gap;
			// adjacent CJK characters sit flush (0.5px) so 中文 reads normally.
			ImGui::SameLine(0.0f, srcSpaceAfter ? 4.0f : 0.5f);
			lineStart = false;
			++wordIdx;
		}
		if (!lineStart) ImGui::NewLine();

		// Drag release: a plain click on one word searches immediately; a
		// multi-word drag keeps the selection highlighted, waiting for a
		// confirming left-click or the right-click menu.
		if (m_LinkSelDragging && m_LinkSelId == id && ImGui::IsMouseReleased(0))
		{
			const int lo = std::min(m_LinkSelAnchor, m_LinkSelEnd);
			const int hi = std::max(m_LinkSelAnchor, m_LinkSelEnd);
			std::string phrase;
			for (int k = lo; k <= hi && k < (int)dragWords.size(); ++k)
			{
				// Space only between two ASCII tokens — CJK characters join
				// directly, so selecting 秦+始+皇 searches "秦始皇".
				if (!phrase.empty() && !dragWords[k].empty() &&
				    (unsigned char)phrase.back() < 0x80 &&
				    (unsigned char)dragWords[k].front() < 0x80)
					phrase += ' ';
				phrase += dragWords[k];
			}
			// Strip punctuation from the phrase ends so "(秦始皇)," queries cleanly.
			while (!phrase.empty() && std::ispunct((unsigned char)phrase.front()))
				phrase.erase(phrase.begin());
			while (!phrase.empty() && std::ispunct((unsigned char)phrase.back()))
				phrase.pop_back();
			// Full-width CJK punctuation too (，。！？（）《》…).
			{
				static const char* kCjkPunct[] = {
					"\xEF\xBC\x8C", "\xE3\x80\x82", "\xE3\x80\x81", "\xEF\xBC\x9B",
					"\xEF\xBC\x9A", "\xEF\xBC\x81", "\xEF\xBC\x9F", "\xEF\xBC\x88",
					"\xEF\xBC\x89", "\xE3\x80\x8A", "\xE3\x80\x8B", "\xE2\x80\x9C",
					"\xE2\x80\x9D", "\xE3\x80\x8C", "\xE3\x80\x8D",
				};
				bool again = true;
				while (again && !phrase.empty())
				{
					again = false;
					for (const char* p : kCjkPunct)
					{
						const size_t l = std::strlen(p);
						if (phrase.size() >= l && phrase.compare(0, l, p) == 0)
						{ phrase.erase(0, l); again = true; }
						if (phrase.size() >= l &&
						    phrase.compare(phrase.size() - l, l, p) == 0)
						{ phrase.resize(phrase.size() - l); again = true; }
					}
				}
			}

			m_LinkSelDragging = false;
			if (lo == hi)
			{
				m_LinkSelId.clear();
				m_LinkSelAnchor = m_LinkSelEnd = -1;
				if (!phrase.empty()) pendingWord = phrase;
			}
			else if (!phrase.empty())
			{
				m_LinkSelHasSelection = true;   // stays highlighted
				m_LinkSelPhrase = phrase;
			}
		}

		// Context menu — scoped to this widget's ID stack.
		if (pendingMenu)
			ImGui::OpenPopup("##linkmenu");
		if (ImGui::BeginPopup("##linkmenu"))
		{
			const std::string preview = m_LinkSelPhrase.size() > 42
				? m_LinkSelPhrase.substr(0, 42) + "..." : m_LinkSelPhrase;
			ImGui::TextDisabled("%s", preview.c_str());
			ImGui::Separator();
			bool done = false;
			if (ImGui::Selectable(T("Search")))
			{
				pendingConfirm = true;
				done = true;
			}
			if (ImGui::Selectable(T("Add to notes")))
			{
				AddNoteFromSelection(m_LinkSelPhrase);
				done = true;
			}
			if (ImGui::Selectable(T("Ask AI")))
			{
				OpenAskAI(m_LinkSelPhrase);
				done = true;
			}
			if (done && !pendingConfirm)
			{
				m_LinkSelHasSelection = false;
				m_LinkSelId.clear();
				m_LinkSelAnchor = m_LinkSelEnd = -1;
			}
			ImGui::EndPopup();
		}

		ImGui::PopStyleVar();
		ImGui::PopID();

		// Deferred dispatch — nothing below reads `text`.
		std::string toSearch;
		if (pendingConfirm)
		{
			toSearch = m_LinkSelPhrase;
			m_LinkSelHasSelection = false;
			m_LinkSelId.clear();
			m_LinkSelAnchor = m_LinkSelEnd = -1;
		}
		if (!pendingWord.empty())
			toSearch = pendingWord;
		if (!toSearch.empty())
			OpenReader(toSearch);
	}

	void HistoricalMapLayer::OpenAskAI(const std::string& query)
	{
		m_ShowAskAI = true;
		std::snprintf(m_AskAIBuf, sizeof(m_AskAIBuf), "%s", query.c_str());
		RunAsk(query);
	}

	void HistoricalMapLayer::RunAsk(const std::string& query)
	{
		// Offline retrieval first: instant context + clickable related events.
		m_AskAIAnswer  = m_AIService.Ask(query);
		m_AskFromCache = false;

		// No LLM configured (or empty query) → the offline answer stands.
		if (!m_LlmAsk || !m_LlmAsk->Configured() || query.empty())
		{
			m_AskState = FetchState::Idle;
			return;
		}

		m_AskState = FetchState::Loading;
		const uint64_t myToken = m_AskToken.fetch_add(1, std::memory_order_relaxed) + 1;

		const bool zh = (GetLanguage() == Language::Chinese);
		std::string sys =
			"You are a concise, rigorous historian inside an interactive historical "
			"world-map app. Answer the user's question grounded in the provided "
			"context. Use general knowledge only to connect or explain ideas, never "
			"to invent specific dates, places, or events. If uncertain, say so "
			"briefly. Keep it to a few sentences.";
		sys += zh ? " Reply in Simplified Chinese (\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87)."
		          : " Reply in English.";

		const std::string ctx = m_AskAIAnswer.Ok ? m_AskAIAnswer.Text
		                                          : std::string("(no local matches)");
		const std::string user = "Question: " + query +
			"\n\nContext retrieved from the app's historical database:\n" + ctx;

		m_LlmAsk->AskAsync(sys, user,
			[this, myToken](LlmResult r)
			{
				if (myToken != m_AskToken.load(std::memory_order_relaxed))
					return;   // a newer question superseded this one

				if (r.Ok)
				{
					m_AskAIAnswer.Ok    = true;
					m_AskAIAnswer.Text  = std::move(r.Text);   // EventRefs kept from retrieval
					m_AskFromCache      = r.FromCache;
					m_AskState          = FetchState::Loaded;
				}
				else
				{
					// Keep the offline answer; only surface the error if we had none.
					m_AskState = FetchState::Failed;
					if (!m_AskAIAnswer.Ok)
					{
						m_AskAIAnswer.Ok   = true;
						m_AskAIAnswer.Text = r.Error;
					}
				}
			});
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
				else if (nd.Type == 1) m_SelectedPersonName = ppl[nd.Ref]->Name;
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

	void HistoricalMapLayer::SelectEvent(int eventIndex)
	{
		const auto& all = m_Events.All();
		if (eventIndex < 0 || eventIndex >= (int)all.size()) return;
		const HistoricalEvent& e = all[eventIndex];

		m_SelectedEventIndex = eventIndex;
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

	void HistoricalMapLayer::NavigateBack()
	{
		if (m_NavHistory.empty()) return;
		const NavEntry e = m_NavHistory.back();
		m_NavHistory.pop_back();
		for (const auto& c : m_Regions.All())
		{
			if (c.Name == e.CivName)
			{
				NavigateTo(c, e.Year, /*pushHistory=*/false);
				return;
			}
		}
	}

} // namespace HistoricalMap
