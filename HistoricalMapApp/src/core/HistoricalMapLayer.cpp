#include "HistoricalMapLayer.h"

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

	// ImGui::BeginDisabled/EndDisabled only arrived in ImGui 1.80, and Hazel
	// vendors "1.79 WIP". Rather than hide controls the user can't use (which
	// leaves them wondering where the option went), rebuild the pair on top of
	// the internal item-flag API that 1.79 does have: the flag kills the
	// interaction, the alpha push greys it out. Both are stack-based, so these
	// nest exactly like the real thing.
	//
	// If Hazel's ImGui is ever bumped past 1.80 these can be deleted and the
	// call sites renamed back to ImGui::BeginDisabled / ImGui::EndDisabled.
	static void UiBeginDisabled()
	{
		ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
		ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
	}
	static void UiEndDisabled()
	{
		ImGui::PopStyleVar();
		ImGui::PopItemFlag();
	}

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
		if (m_Music) m_Music->Stop();
		// Abort any in-flight HTTP and join the download threads cleanly. The
		// abort makes join near-instant even mid-request, so Exit doesn't freeze.
		m_Enrichment.Stop();
		m_Bootstrap.Stop();
		StopCurrentEvents();
		if (m_LlmAsk) m_LlmAsk->Stop();
		if (m_SearchHub) m_SearchHub->Stop();   // M100: abort any in-flight query
		if (m_Extractor) m_Extractor->Stop();   // M103: abort extraction
		if (m_Analysis)  m_Analysis->Stop();    // M106: abort analysis
		if (m_WebGraph)  m_WebGraph->Stop();    // M107: abort web pipeline

		// M130: reap the viz-grounding worker.
		m_VizCancel.store(true);
		HttpAbort(&m_VizHttp);
		if (m_VizThread.joinable()) m_VizThread.join();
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
				// M133: the Event tree gave way to the analysis engine — one
				// click analyzes whatever is selected (or typed in search).
				if (!m_AnalysisBusy && ImGui::Button(T("Analyze##bar")))
				{
					const NavEntry cur = CaptureNav();
					if (!cur.Name.empty())      RunAnalysisDispatch(cur.Name);
					else if (m_SearchBuffer[0]) RunAnalysisDispatch(m_SearchBuffer);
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
						alive.push_back(&pr);
					}
					std::sort(alive.begin(), alive.end(),
						[](const HistoricalPerson* a, const HistoricalPerson* b)
						{ return a->BirthYear < b->BirthYear; });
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
						std::string lbl = pr->Name + "  (" + FormatYear(pr->BirthYear) +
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
			if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##civ")))
				RunAnalysisDispatch(civ.Name);   // M115: vertical+horizontal graph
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
				if (inBasket) ImGui::TextDisabled(T("(in Simiducer)"));
				else if (ImGui::Button(T("+ Simiducer##addciv")))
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
				if (ImGui::SmallButton(T("Ask AI##fco")))
					OpenAskAI(co->Name);
				ImGui::SameLine();
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##fco")))
					RunAnalysisDispatch(co->Name);   // M115
				ImGui::SameLine();
				bool inB = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Cnt && b.Name == co->Name) { inB = true; break; }
				if (inB) ImGui::TextDisabled(T("(in Simiducer)"));
				else if (ImGui::SmallButton(T("+ Simiducer##fco")))
					m_Basket.push_back({ BasketKind::Cnt, co->Name });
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
				if (ImGui::SmallButton(T("Ask AI##fcty")))          OpenAskAI(fcity->Name);
				ImGui::SameLine();
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##fcty")))
					RunAnalysisDispatch(fcity->Name);   // M115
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
				if (inB) ImGui::TextDisabled(T("(in Simiducer)"));
				else if (ImGui::SmallButton(T("+ Simiducer##fcty")))
					m_Basket.push_back({ BasketKind::Cty, fcity->Name });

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
				ImGui::TextDisabled(T("Basket empty. Click '+ Simiducer' on a"));
				ImGui::TextDisabled(T("civilization / country / city / person / event,"));
				ImGui::TextDisabled(T("or on any web / AI search result."));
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
					std::string k = "?";
					switch (b.Kind)
					{
						case BasketKind::Civ: k = T("civilization"); break;
						case BasketKind::Evt: k = T("event");        break;
						case BasketKind::Cty: k = T("city");         break;
						case BasketKind::Cnt: k = T("country");      break;
						case BasketKind::Per: k = T("person");       break;
						case BasketKind::Web:
							// Show the classified kind AND the channel, e.g.
							// "policy (wikipedia)" — provenance travels with it.
							if (const SearchHit* h = FindPinnedHit(b.Name))
								k = std::string(HitKindName(h->Kind)) + " (" + h->Provider + ")";
							else
								k = T("web");
							break;
					}
					ImGui::Text("%s", k.c_str()); ImGui::NextColumn();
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
					else if (b.Kind == BasketKind::Cty)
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
					else if (b.Kind == BasketKind::Cnt)
						ImGui::TextWrapped(T("present day"));
					else if (b.Kind == BasketKind::Per)
					{
						for (const auto& pr : m_People.All())
							if (pr.Name == b.Name)
							{
								ImGui::TextWrapped("%s", FormatYearRange(pr.BirthYear, pr.DeathYear).c_str());
								break;
							}
					}
					else if (b.Kind == BasketKind::Web)
					{
						const SearchHit* h = FindPinnedHit(b.Name);
						if (h && h->Year != INT_MIN) ImGui::TextWrapped("%s", FormatYear(h->Year).c_str());
						else                         ImGui::TextDisabled(T("unknown"));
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
					else if (b.Kind == BasketKind::Cty)
					{
						for (const auto& c : m_Cities.All())
							if (c.Name == b.Name) { desc = c.Description; break; }
					}
					else if (b.Kind == BasketKind::Cnt)
					{
						for (const auto& co : m_Countries.All())
							if (co.Name == b.Name)
							{
								desc = co.Region + " - " + co.Government + " - " + co.Currency;
								break;
							}
					}
					else if (b.Kind == BasketKind::Per)
					{
						for (const auto& pr : m_People.All())
							if (pr.Name == b.Name) { desc = pr.Description; break; }
					}
					else if (b.Kind == BasketKind::Web)
					{
						// Never run a web snippet through LD() — it is already in
						// the source language and has no translation entry.
						const SearchHit* h = FindPinnedHit(b.Name);
						if (h) ImGui::TextWrapped("%s", h->Snippet.c_str());
						else   ImGui::TextDisabled("--");
						ImGui::NextColumn();
						continue;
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
					else if (b.Kind == BasketKind::Cnt)
					{
						for (const auto& co : m_Countries.All())
							if (co.Name == b.Name) { kws = co.Languages; break; }
					}
					else if (b.Kind == BasketKind::Per)
					{
						for (const auto& pr : m_People.All())
							if (pr.Name == b.Name) { kws = pr.Keywords; break; }
					}
					else if (b.Kind == BasketKind::Web)
					{
						// For a web hit the useful "keywords" are its provenance:
						// which channel produced it, and whether it's on disk yet.
						if (const SearchHit* h = FindPinnedHit(b.Name))
						{
							kws.push_back(std::string(T("source: ")) + h->Provider);
							if (h->HasCoords) kws.push_back(T("located"));
							kws.push_back(h->Saved ? T("saved") : T("unverified"));
						}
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

				// === M130: the basket is raw MATERIAL — the AI answers the
				// user's question about it (empty question = open synthesis).
				// The fixed similarities-and-differences framing is gone.
				// === M135: ...and it is a CONVERSATION — the transcript stays,
				// follow-ups build on it, every reply may redraw the globe.
				ImGui::Separator();
				{
					std::string sig;
					for (const auto& b : m_Basket) sig += b.Name + "\x1f";
					if (m_Basket.size() >= 2 && sig != m_CmpSig &&
					    m_CmpAiState != FetchState::Loading)
					{
						// Fresh materials → fresh thread, opened by an
						// AI overview. (RunBasketAsk records the new sig.)
						RunBasketAsk("");
					}
				}

				// The conversation so far.
				if (!m_CmpChat.empty())
				{
					const float chatH = std::min(280.0f,
						60.0f + (float)m_CmpChat.size() * 70.0f);
					ImGui::BeginChild("cmpchat", ImVec2(0.0f, chatH), true);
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
								("cmpchat" + std::to_string(chatIdx)).c_str());
						}
						ImGui::Spacing();
						++chatIdx;
					}
					if (m_CmpAiState == FetchState::Loading)
						ImGui::TextDisabled("%s", T("Thinking..."));
					if (stickBottom)
						ImGui::SetScrollHereY(1.0f);
					ImGui::EndChild();
				}
				else if (m_CmpAiState == FetchState::Loading)
					ImGui::TextDisabled("%s", T("Thinking..."));

				ImGui::PushItemWidth(-70.0f);
				const bool goCmpAsk = ImGui::InputTextWithHint("##cmpask",
					T("Ask about these materials... (empty = overview)"),
					m_CmpAskBuf, sizeof(m_CmpAskBuf), ImGuiInputTextFlags_EnterReturnsTrue);
				ImGui::PopItemWidth();
				ImGui::SameLine();
				if (ImGui::Button(T("Ask##cmpask")) || goCmpAsk)
				{
					RunBasketAsk(m_CmpAskBuf);
					m_CmpAskBuf[0] = '\0';   // sent — the transcript holds it now
				}
				if (!m_LlmAsk || !m_LlmAsk->Configured())
					ImGui::TextDisabled("%s", T("(offline report - configure AI in Settings for synthesis)"));
				if (!m_CmpChat.empty())
				{
					if (ImGui::SmallButton(T("Clear chat##cmp")))
					{
						m_CmpChat.clear();
						m_ComparisonAnalysis.clear();
						// Orphan any in-flight reply; don't stay "Thinking...".
						m_CmpToken.fetch_add(1, std::memory_order_relaxed);
						m_CmpAiState = FetchState::Idle;
					}
					if (!m_VizMarks.empty() || !m_VizLinks.empty())
						ImGui::SameLine();
				}
				if (!m_VizMarks.empty() || !m_VizLinks.empty())
				{
					ImGui::Checkbox(T("AI viz on globe"), &m_ShowVizOverlay);
					ImGui::SameLine();
					if (ImGui::SmallButton(T("Clear##aiviz")))
					{
						m_VizMarks.clear();
						m_VizLinks.clear();
					}
				}
				// Offline (no AI): the database digest is the report — the
				// transcript above only exists once a question is asked.
				if (m_CmpChat.empty() && !m_ComparisonAnalysis.empty())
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

					// M135: the note keeps the WHOLE conversation, not just
					// the last reply — the dialogue is the analysis.
					std::string body;
					if (!m_CmpChat.empty())
					{
						for (const auto& msg : m_CmpChat)
							body += std::string(msg.FromUser ? T("You:") : T("AI:"))
							     + " " + msg.Text + "\n\n";
						while (!body.empty() && body.back() == '\n') body.pop_back();
					}
					else body = m_ComparisonAnalysis;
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
				if (ImGui::Button(T("Ask AI##city")))
					OpenAskAI(city->Name);
				ImGui::SameLine();
				if (ImGui::Button(T("Open Wikipedia##city")))
					OpenUrl(WikipediaSearchUrl(city->Name));
				ImGui::Separator();
				if (inBasket) ImGui::TextDisabled(T("(in Simiducer)"));
				else if (ImGui::Button(T("+ Simiducer##addcity")))
					m_Basket.push_back({ BasketKind::Cty, city->Name });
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
				if (inBasket) ImGui::TextDisabled(T("(in Simiducer)"));
				else if (ImGui::Button(T("+ Simiducer##ev")))
					m_Basket.push_back({ BasketKind::Evt, ev.Name });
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

					// M128: the AI routes the question. When its understanding
					// says the question needs the relationship engine, one
					// click launches the right pass on the right topic.
					if (!m_AskAIAnswer.Topic.empty() &&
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
								// The question itself becomes the intent.
								std::snprintf(m_PerspIntentBuf, sizeof(m_PerspIntentBuf),
									"%s", m_AskAIBuf);
								RunPerspectives(m_AskAIAnswer.Topic);
							}
						}
						ImGui::Spacing();
					}

					// M130: the AI drew on the globe — toggle / clear it.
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
		//  Analysis window (M134) — the analysis engine's own surface.
		//  Horizontal countries, vertical chains, timeline, view modes,
		//  comparison — everything DrawAnalysisInfo offers, independent of
		//  what the Information window is showing.
		// ============================================================
		if (m_ShowAnalysisWin)
		{
			ImGui::SetNextWindowSize(ImVec2(540.0f, 580.0f), ImGuiCond_FirstUseEver);
			ImGui::Begin(T("Analysis###AnWin"), &m_ShowAnalysisWin);

			// M136: the Analyze bracket — every analyzed topic stays
			// collected here, like the Simiducer basket. Click an entry to
			// bring its analysis back (instant when the result was kept),
			// x to drop it.
			if (!m_AnalyzeBracket.empty())
			{
				ImGui::TextDisabled(T("bracket: %zu"), m_AnalyzeBracket.size());
				int removeIdx = -1;
				for (int i = 0; i < (int)m_AnalyzeBracket.size(); ++i)
				{
					ImGui::PushID(i);
					if (ImGui::SmallButton("x##anbrx")) removeIdx = i;
					ImGui::SameLine();
					const bool cur = (i == m_AnalyzeSel);
					std::string lbl = LD(m_AnalyzeBracket[i].Topic);
					if (!m_AnalyzeBracket[i].Result.Ok && !cur)
						lbl += T(" (not run yet)");
					if (ImGui::Selectable(lbl.c_str(), cur) &&
					    !cur && !m_AnalysisBusy)
					{
						if (m_AnalyzeBracket[i].Result.Ok)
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
						}
						else
						{
							// Never finished — run it now. Dispatch stashes the
							// outgoing result and re-selects this entry itself.
							RunAnalysisDispatch(m_AnalyzeBracket[i].Topic);
						}
					}
					ImGui::PopID();
				}
				if (removeIdx >= 0)
				{
					m_AnalyzeBracket.erase(m_AnalyzeBracket.begin() + removeIdx);
					if (m_AnalyzeSel == removeIdx)      m_AnalyzeSel = -1;
					else if (m_AnalyzeSel > removeIdx)  --m_AnalyzeSel;
				}
				ImGui::Separator();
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
				// M97: persons can go in the comparison basket too.
				{
					bool inB = false;
					for (const auto& b : m_Basket)
						if (b.Kind == BasketKind::Per && b.Name == p->Name) { inB = true; break; }
					if (inB) ImGui::TextDisabled(T("(in Simiducer)"));
					else if (ImGui::SmallButton(T("+ Simiducer##bio")))
						m_Basket.push_back({ BasketKind::Per, p->Name });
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
			else if (m_SelectedEventIndex >= 0)      m_SelectedEventIndex = -1;
			else if (!m_SelectedHitName.empty())     m_SelectedHitName.clear();
			else if (!m_SelectedPersonName.empty())  m_SelectedPersonName.clear();
			else if (!m_SelectedCityName.empty())    m_SelectedCityName.clear();
			else if (!m_SelectedCountryName.empty()) m_SelectedCountryName.clear();
			else if (m_ShowNotes)                    m_ShowNotes = false;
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

	// ======================= M100: the live-search channel ===================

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

	const SearchHit* HistoricalMapLayer::FindPinnedHit(const std::string& name) const
	{
		if (name.empty()) return nullptr;
		for (const auto& h : m_PinnedHits)
			if (h.Title == name) return &h;
		return nullptr;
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

	// ======================= M106: the analysis loop =========================
	//
	// One affair in, two structures out: the countries involved now (with the
	// model's judgement of role + strength) and, per country, the historical
	// cause-and-effect chain that led it in. Every node has been through the
	// M104 Wikidata funnel, so every node can be saved, compared, read — and
	// fed back in as the next topic. That feedback is the loop: with Save to
	// disk ticked, each analysis grows the on-disk knowledge graph that the
	// local channel of the NEXT search/analysis draws on.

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
				SelectAnalysis();   // M108: results open in the Information window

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
				if (m_SearchAutoSave)
				{
					SaveOutcome o = SaveHitsChecked(m_AnalysisResult.People);   // M108
					const SaveOutcome o2 = SaveHitsChecked(m_AnalysisResult.Related);
					o.Written += o2.Written; o.Existed += o2.Existed; o.Conflicts += o2.Conflicts;
					if (o.Any())
						m_AnalysisStatus += "  |  " + SaveOutcomeText(o);
				}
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
					if (m_SearchAutoSave)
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
		return o;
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
		return s;
	}

	// ================== M107: the pure-data Web pipeline ======================

	void HistoricalMapLayer::RunAnalysisDispatch(const std::string& topic)
	{
		if (topic.empty()) return;
		// M109: remember the topic — the tab displays it even after the
		// search box moves on to another query.
		std::snprintf(m_AnalysisTopicBuf, sizeof(m_AnalysisTopicBuf), "%s", topic.c_str());
		m_ShowAnalysisWin = true;   // M134: progress + result live here now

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

		if (m_AnalysisSource == 1) RunAnalysis(topic);
		else                       RunWebAnalysis(topic);
	}

	// M136: keep the current result before the surface moves to another
	// bracket entry (a new Analyze click, or a click in the bracket list).
	void HistoricalMapLayer::StashCurrentAnalysis()
	{
		if (m_AnalyzeSel >= 0 && m_AnalyzeSel < (int)m_AnalyzeBracket.size() &&
		    m_AnalysisResult.Ok)
			m_AnalyzeBracket[m_AnalyzeSel].Result = m_AnalysisResult;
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
				if (m_SearchAutoSave)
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
				SelectAnalysis();   // M108: results open in the Information window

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
				if (m_SearchAutoSave)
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

	// ---- Reader annotation (M107): the same pipeline, aimed at the article
	// the user is reading; the result becomes a colour index for DrawLinkedText.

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

	// M115: the event card inside the Information window — shown when the
	// event is the highest available abstraction for the current selection.
	// The dedicated Event window stays; this keeps Information in sync.
	void HistoricalMapLayer::DrawEventInfoCard(const HistoricalEvent& ev)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.00f, 0.80f, 0.40f, 1.0f));
		ImGui::TextWrapped("%s", LD(ev.Name).c_str());
		ImGui::PopStyleColor();
		ImGui::TextDisabled("%s", FormatYear(ev.Year).c_str());
		if (!ev.Kind.empty() && ev.Kind != "event")
		{
			ImGui::SameLine();
			ImGui::TextColored(ImVec4(0.55f, 0.62f, 0.42f, 1.0f), "[%s]", ev.Kind.c_str());
		}
		if (ev.Current)
			ImGui::TextColored(ImVec4(0.90f, 0.32f, 0.28f, 1.0f), "%s", T("current affairs"));
		if (!ev.CivName.empty())
		{
			ImGui::TextDisabled(T("Civilization: %s"), LD(ev.CivName).c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open civilization##einf")))
			{
				for (const auto& c : m_Regions.All())
					if (c.Name == ev.CivName) { NavigateTo(c, ev.Year); break; }
			}
		}
		if (ev.FromAi)
			ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
				T("AI-generated - verify before citing."));

		// M118: context bar - this event inside its civilization's era. Moved
		// here from the old standalone Event window so nothing is lost when
		// that window yields to this card.
		if (!ev.CivName.empty())
			for (const auto& c : m_Regions.All())
				if (c.Name == ev.CivName)
				{
					std::vector<std::pair<int, std::string>> ticks;
					for (const auto& e2 : m_Events.All())
						if (e2.CivName == c.Name)
							ticks.push_back({ e2.Year, LD(e2.Name) });
					DrawEntityTimeline("##einftl", c.FirstYear(), c.LastYear(), ticks);
					break;
				}

		if (!ev.Description.empty())
		{
			ImGui::Separator();
			DrawLinkedText(LD(ev.Description), "einfdesc");
		}

		// People mentioned — one click to their card (M115: and the People tab
		// mirrors this list while the event stays selected).
		{
			const auto mentioned = PersonsMentionedIn(ev.Name + " " + ev.Description);
			if (!mentioned.empty())
			{
				ImGui::Spacing();
				ImGui::TextDisabled(T("People:"));
				for (size_t i = 0; i < mentioned.size(); ++i)
				{
					const HistoricalPerson* pr = mentioned[i];
					ImGui::SameLine();
					const std::string chip = pr->Name + "##einfp" + std::to_string(i);
					if (ImGui::SmallButton(chip.c_str()))
					{
						PushNav();   // M117
						m_SelectedPersonName = pr->Name;
						m_AnalysisSelected   = false;
					}
				}
			}
		}

		ImGui::Separator();
		if (ImGui::SmallButton(T("Read here##einf")))  OpenReader(ev.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Ask AI##einf")))     OpenAskAI(ev.Name);
		ImGui::SameLine();
		if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##einf")))
			RunAnalysisDispatch(ev.Name);

		// M118: external links + comparison basket - the rest of what the old
		// standalone Event window offered.
		if (ImGui::SmallButton(T("Open Wikipedia##einf")))
			OpenUrl(WikipediaSearchUrl(ev.Name));
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Open in Google Maps##einf")))
			OpenUrl(GoogleMapsUrl(ev.Location.Latitude, ev.Location.Longitude));
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Street View##einf")))
			OpenUrl(StreetViewUrl(ev.Location.Latitude, ev.Location.Longitude));
		ImGui::SameLine();
		{
			bool inBasket = false;
			for (const auto& b : m_Basket)
				if (b.Kind == BasketKind::Evt && b.Name == ev.Name) { inBasket = true; break; }
			if (inBasket) ImGui::TextDisabled(T("(in Simiducer)"));
			else if (ImGui::SmallButton(T("+ Simiducer##einf")))
				m_Basket.push_back({ BasketKind::Evt, ev.Name });
		}

		DrawProvenance(ev.Prov, IngestFile::Events, ev.Name, "einf");

		// M118: most similar events (TF-IDF cosine), clickable - previously
		// only the standalone Event window had this list.
		{
			const int evIdx = (int)(&ev - m_Events.All().data());
			if (evIdx >= 0 && evIdx < (int)m_Events.All().size())
			{
				ImGui::Separator();
				ImGui::Text(T("Most similar events:"));
				const auto similar = m_Similarity.TopSimilar(evIdx, 5);
				if (similar.empty())
					ImGui::TextDisabled(T("(no strong matches in the database)"));
				for (size_t i = 0; i < similar.size(); ++i)
				{
					const auto& m = similar[i];
					const HistoricalEvent& se = m_Events.All()[m.EventIndex];
					char row[320];
					std::snprintf(row, sizeof(row), "%3.0f%%  %s  (%s)##einfsim%zu",
						m.Score * 100.0f, LD(se.Name).c_str(), FormatYear(se.Year).c_str(), i);
					if (ImGui::Selectable(row))
					{
						SelectEvent(m.EventIndex);
						break;   // selection changed; similar[] is now stale
					}
					if (ImGui::IsItemHovered() && !se.Description.empty())
						ImGui::SetTooltip("%s", LD(se.Description).c_str());
				}
			}
		}
	}

	// M114: the person card inside the Information window. Compact — the
	// Biography window still carries the full life story; this keeps the
	// Information surface in sync with what the user just clicked.
	void HistoricalMapLayer::DrawPersonInfo(const HistoricalPerson& p)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.85f, 0.65f, 1.00f, 1.0f));
		ImGui::TextWrapped("%s", p.Name.c_str());
		ImGui::PopStyleColor();
		if (!p.AlternateName.empty())
			ImGui::TextDisabled("%s", p.AlternateName.c_str());
		ImGui::TextDisabled("%s -- %s",
			FormatYear(p.BirthYear).c_str(),
			FormatYear(p.DeathYear).c_str());

		// The abstraction ladder still applies: the person's civilization is
		// one click away, exactly like the civ→country→city chain elsewhere.
		if (!p.CivName.empty())
		{
			ImGui::TextDisabled(T("Affiliated: %s"), LD(p.CivName).c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open civilization##pinf")))
			{
				for (const auto& c : m_Regions.All())
					if (c.Name == p.CivName) { NavigateTo(c, m_Year); break; }
			}
		}
		if (p.FromAi)
			ImGui::TextColored(ImVec4(0.72f, 0.55f, 0.30f, 1.0f), "%s",
				T("AI-generated - verify before citing."));

		// Lifespan bar with life-event ticks (scrubbable).
		{
			std::vector<std::pair<int, std::string>> ticks;
			for (const auto& le : p.Timeline)
				ticks.push_back({ le.Year, le.Text });
			DrawEntityTimeline("##pinfotl", p.BirthYear, p.DeathYear, ticks);
		}

		if (!p.Description.empty())
		{
			ImGui::Separator();
			DrawLinkedText(p.Description, "pinfodesc");
		}

		// How many events relate to this person — the Events tab lists them.
		{
			int related = 0;
			for (const auto& e : m_Events.All())
			{
				const bool named = e.Name.find(p.Name) != std::string::npos ||
				                   e.Description.find(p.Name) != std::string::npos;
				const bool lived = e.Year >= p.BirthYear && e.Year <= p.DeathYear &&
				                   !p.CivName.empty() && e.CivName == p.CivName;
				if (named || lived) ++related;
			}
			ImGui::Separator();
			ImGui::TextDisabled(T("Related events: %d - listed in the Events tab"), related);
		}

		ImGui::Separator();
		if (ImGui::SmallButton(T("Read here##pinf")))  OpenReader(p.Name);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Ask AI##pinf")))     OpenAskAI(p.Name);
		ImGui::SameLine();
		if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##pinf")))
			RunAnalysisDispatch(p.Name);
		ImGui::SameLine();
		{
			// M119: people can enter the comparison basket too - person vs
			// person, or person vs event, both compare cleanly now.
			bool inB = false;
			for (const auto& b : m_Basket)
				if (b.Kind == BasketKind::Per && b.Name == p.Name) { inB = true; break; }
			if (inB) ImGui::TextDisabled(T("(in Simiducer)"));
			else if (ImGui::SmallButton(T("+ Simiducer##pinf")))
				m_Basket.push_back({ BasketKind::Per, p.Name });
		}

		// M102/M105: ingested people are editable here too.
		DrawProvenance(p.Prov, IngestFile::Persons, p.Name, "pinf");
	}

	// M108: the analysis result, rendered inside the Information window.
	void HistoricalMapLayer::DrawAnalysisInfo()
	{
		AnalysisResult& R = m_AnalysisResult;
		if (!R.Ok) return;

		// --- the affair ---------------------------------------------------
		ImGui::Separator();
		ImGui::TextColored(ImVec4(0.95f, 0.45f, 0.40f, 1.0f), "%s", R.Topic.c_str());
		if (R.Year != INT_MIN)
		{
			ImGui::SameLine();
			ImGui::TextDisabled("(%s)", FormatYear(R.Year).c_str());
		}
		// M124: the affair itself can enter the Simiducer — pinned as a
		// grounded hit, so it compares like any other entity.
		ImGui::SameLine();
		{
			bool inB = false;
			for (const auto& b : m_Basket)
				if (b.Name == R.Topic) { inB = true; break; }
			if (inB)
				ImGui::TextDisabled(T("(in Simiducer)"));
			else if (ImGui::SmallButton(T("+ Simiducer##antop")))
			{
				SearchHit th;
				th.Kind    = HitKind::Event;
				th.Title   = R.Topic;
				th.Snippet = R.Summary;
				th.Year    = R.Year;
				if (R.HasEpicenter)
				{
					th.Lat = R.Epicenter.Latitude;
					th.Lon = R.Epicenter.Longitude;
					th.HasCoords = true;
				}
				th.Provider = R.Provider;
				PinHit(th);
				const BasketKind bk =
					FindEventIndex(R.Topic, R.Year == INT_MIN ? 0 : R.Year) >= 0
						? BasketKind::Evt : BasketKind::Web;
				m_Basket.push_back({ bk, R.Topic });
			}
		}
		// (M128: the standalone Left-vs-right button is gone — Ask AI routes
		// to the perspectives pass when the QUESTION calls for it.)

		// Provenance of the whole analysis — the user must never guess.
		if (!R.Provider.empty())
			ImGui::TextDisabled(T("source: %s"), R.Provider.c_str());
		if (!R.Summary.empty())
			DrawLinkedText(R.Summary, "ansum");

		ImGui::Checkbox(T("Show on globe"), &m_ShowAnalysisViz);
		if (m_ShowAnalysisViz && m_AnalysisChainSel != -1)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Show all arcs##an")))
				m_AnalysisChainSel = -1;
		}

		// M122: presentation mode. Arcs = the classic relation web; Camps =
		// two-sided confrontation heat (wars, standoffs); Measures = the two
		// sides' dated actions in parallel columns (trade wars, sanctions).
		ImGui::RadioButton(T("Arcs##anvm"),     &m_AnalysisViewMode, 0);
		ImGui::SameLine();
		ImGui::RadioButton(T("Camps##anvm"),    &m_AnalysisViewMode, 1);
		ImGui::SameLine();
		ImGui::RadioButton(T("Measures##anvm"), &m_AnalysisViewMode, 2);

		if (m_AnalysisViewMode == 1 && !R.Countries.empty())
		{
			// Seed camps once: the two strongest countries become the poles.
			bool anyCamp = false;
			for (const auto& cc : R.Countries) if (cc.Camp != 0) { anyCamp = true; break; }
			if (!anyCamp && R.Countries.size() >= 2)
			{
				int a = -1, b = -1;
				for (int i = 0; i < (int)R.Countries.size(); ++i)
				{
					if (a < 0 || R.Countries[i].Strength > R.Countries[a].Strength) { b = a; a = i; }
					else if (b < 0 || R.Countries[i].Strength > R.Countries[b].Strength) b = i;
				}
				if (a >= 0) R.Countries[a].Camp = 1;
				if (b >= 0) R.Countries[b].Camp = 2;
			}

			// The balance of forces: total strength per camp, side by side.
			float sa = 0.0f, sb = 0.0f;
			std::string na, nb;
			for (const auto& cc : R.Countries)
			{
				if (cc.Camp == 1) { sa += cc.Strength; if (na.empty()) na = cc.Name; }
				if (cc.Camp == 2) { sb += cc.Strength; if (nb.empty()) nb = cc.Name; }
			}
			const float tot = (sa + sb) > 0.001f ? (sa + sb) : 1.0f;
			char ovA[128], ovB[128];
			std::snprintf(ovA, sizeof(ovA), "%s  %.0f%%", na.c_str(), 100.0f * sa / tot);
			std::snprintf(ovB, sizeof(ovB), "%s  %.0f%%", nb.c_str(), 100.0f * sb / tot);
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.85f, 0.30f, 0.25f, 1.0f));
			ImGui::ProgressBar(sa / tot, ImVec2(-1.0f, 0.0f), ovA);
			ImGui::PopStyleColor();
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.30f, 0.50f, 0.90f, 1.0f));
			ImGui::ProgressBar(sb / tot, ImVec2(-1.0f, 0.0f), ovB);
			ImGui::PopStyleColor();
			ImGui::TextDisabled("%s", T("(click a country's camp button below to reassign)"));
		}

		if (m_AnalysisViewMode == 2)
		{
			// M122: measures view — every dated node the analysis surfaced,
			// attributed to the side whose lead country it names.
			std::string leadA, leadB;
			for (const auto& cc : R.Countries)
			{
				if (cc.Camp == 1 && leadA.empty()) leadA = cc.Name;
				if (cc.Camp == 2 && leadB.empty()) leadB = cc.Name;
			}
			if ((leadA.empty() || leadB.empty()) && R.Countries.size() >= 2)
			{
				int a = -1, b = -1;
				for (int i = 0; i < (int)R.Countries.size(); ++i)
				{
					if (a < 0 || R.Countries[i].Strength > R.Countries[a].Strength) { b = a; a = i; }
					else if (b < 0 || R.Countries[i].Strength > R.Countries[b].Strength) b = i;
				}
				if (leadA.empty() && a >= 0) leadA = R.Countries[a].Name;
				if (leadB.empty() && b >= 0) leadB = R.Countries[b].Name;
			}

			struct MRow { const SearchHit* Hit; const char* Why; int Side; };
			std::vector<MRow> rows;
			auto sideOf = [&](const SearchHit& hh) -> int
			{
				const std::string blob = hh.Title + " " + hh.Snippet;
				const bool inA = !leadA.empty() && blob.find(leadA) != std::string::npos;
				const bool inB = !leadB.empty() && blob.find(leadB) != std::string::npos;
				if (inA && !inB) return 1;
				if (inB && !inA) return 2;
				return 0;
			};
			for (const auto& n : R.TopicChain)   rows.push_back({ &n.Hit, n.Link.c_str(),    sideOf(n.Hit) });
			for (const auto& n : R.TopicEffects) rows.push_back({ &n.Hit, n.Link.c_str(),    sideOf(n.Hit) });
			for (const auto& hh : R.Related)     rows.push_back({ &hh,    hh.Snippet.c_str(), sideOf(hh) });
			std::stable_sort(rows.begin(), rows.end(),
				[](const MRow& x, const MRow& y)
				{
					const int xy = x.Hit->Year == INT_MIN ? INT_MAX : x.Hit->Year;
					const int yy = y.Hit->Year == INT_MIN ? INT_MAX : y.Hit->Year;
					return xy < yy;
				});

			ImGui::Separator();
			ImGui::Text(T("Measures side-by-side"));
			ImGui::Columns(2, "##anmeasures", true);
			ImGui::TextColored(ImVec4(0.85f, 0.30f, 0.25f, 1.0f), "%s", LD(leadA).c_str());
			ImGui::NextColumn();
			ImGui::TextColored(ImVec4(0.30f, 0.50f, 0.90f, 1.0f), "%s", LD(leadB).c_str());
			ImGui::NextColumn();
			ImGui::Separator();
			int mi = 0;
			for (const auto& r2 : rows)
			{
				if (r2.Side == 0) continue;
				if (r2.Side == 2) ImGui::NextColumn();   // right column
				std::string lbl = r2.Hit->Title;
				if (r2.Hit->Year != INT_MIN) lbl = FormatYear(r2.Hit->Year) + "  " + lbl;
				lbl += "##mr" + std::to_string(mi++);
				if (ImGui::Selectable(lbl.c_str()))
				{
					ImGui::Columns(1);
					NavigateToHit(*r2.Hit);
					return;   // selection changed; the analysis window rebuilds next frame
				}
				if (ImGui::IsItemHovered() && r2.Why && r2.Why[0])
				{
					ImGui::BeginTooltip();
					ImGui::PushTextWrapPos(420.0f);
					ImGui::TextUnformatted(r2.Why);
					ImGui::PopTextWrapPos();
					ImGui::EndTooltip();
				}
				if (r2.Side == 2) ImGui::NextColumn();   // back to left
				else              { ImGui::NextColumn(); ImGui::NextColumn(); }
			}
			ImGui::Columns(1);
			// The unattributed remainder, so nothing silently disappears.
			bool anyShared = false;
			for (const auto& r2 : rows) if (r2.Side == 0) { anyShared = true; break; }
			if (anyShared)
			{
				ImGui::TextDisabled("%s", T("Shared / unattributed:"));
				for (const auto& r2 : rows)
				{
					if (r2.Side != 0) continue;
					std::string lbl = "  " + r2.Hit->Title;
					if (r2.Hit->Year != INT_MIN) lbl += "  (" + FormatYear(r2.Hit->Year) + ")";
					lbl += "##mrs" + std::to_string(mi++);
					if (ImGui::Selectable(lbl.c_str()))
					{
						NavigateToHit(*r2.Hit);
						return;
					}
				}
			}
		}

		// --- M114: the affair as a TIMELINE ----------------------------------
		// Everything dated that the analysis surfaced — causes, the affair
		// itself, effects, related events/policies — merged into one
		// chronological flow. A scrub bar on top, a clickable sequence below:
		// this is the "how did it unfold" view.
		{
			struct TLNode
			{
				int              Year;
				int              Kind;   // 0 cause, 1 the affair, 2 effect, 3 related
				const SearchHit* Hit;    // null for the affair itself
				const char*      Why;
			};
			std::vector<TLNode> tl;
			for (const auto& n : R.TopicChain)
				if (n.Hit.Year != INT_MIN)
					tl.push_back({ n.Hit.Year, 0, &n.Hit, n.Link.c_str() });
			if (R.Year != INT_MIN)
				tl.push_back({ R.Year, 1, nullptr, "" });
			for (const auto& n : R.TopicEffects)
				if (n.Hit.Year != INT_MIN)
					tl.push_back({ n.Hit.Year, 2, &n.Hit, n.Link.c_str() });
			for (const auto& h : R.Related)
				if (h.Year != INT_MIN)
					tl.push_back({ h.Year, 3, &h, h.Snippet.c_str() });

			if (tl.size() >= 2)
			{
				std::stable_sort(tl.begin(), tl.end(),
					[](const TLNode& a, const TLNode& b) { return a.Year < b.Year; });

				ImGui::Separator();
				ImGui::Text(T("Timeline"));
				ImGui::SameLine();
				ImGui::TextDisabled(T("(%zu dated nodes - click to fly there)"), tl.size());

				// Scrub bar across the whole span, every node a tick.
				{
					std::vector<std::pair<int, std::string>> ticks;
					for (const auto& n : tl)
						ticks.push_back({ n.Year, n.Hit ? n.Hit->Title : R.Topic });
					DrawEntityTimeline("##antl", tl.front().Year, tl.back().Year, ticks);
				}

				// The chronological flow, colour-coded by role.
				static const ImVec4 kTlCol[4] = {
					ImVec4(0.95f, 0.75f, 0.35f, 1.0f),   // cause  — gold
					ImVec4(0.95f, 0.40f, 0.30f, 1.0f),   // affair — red
					ImVec4(0.95f, 0.50f, 0.25f, 1.0f),   // effect — orange
					ImVec4(0.35f, 0.90f, 0.80f, 1.0f),   // related— teal
				};
				for (int k = 0; k < (int)tl.size(); ++k)
				{
					const TLNode& n = tl[k];
					ImGui::PushID(k);
					ImGui::ColorButton("##tld", kTlCol[n.Kind],
						ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder,
						ImVec2(9, 9));
					ImGui::SameLine();
					ImGui::TextDisabled("%s", FormatYear(n.Year).c_str());
					ImGui::SameLine();

					std::string lbl = n.Hit ? n.Hit->Title : R.Topic;
					if (n.Kind == 1) lbl += "  " + std::string(T("(the affair)"));
					lbl += "##tln";
					if (ImGui::Selectable(lbl.c_str(), n.Kind == 1))
					{
						if (n.Hit)
						{
							NavigateToHit(*n.Hit);
						}
						else
						{
							// The affair row: jump time + camera, keep the
							// analysis in the Information window.
							m_Year = glm::clamp(n.Year, m_YearMin, m_YearMax);
							if (R.HasEpicenter)
							{
								m_OrbitCamera.SetTargetYaw(R.Epicenter.Longitude);
								m_OrbitCamera.SetTargetPitch(glm::clamp(R.Epicenter.Latitude, -75.0f, 75.0f));
								m_OrbitCamera.SetTargetDistance(200.0f);
							}
						}
					}
					if (ImGui::IsItemHovered() && n.Why && n.Why[0])
					{
						ImGui::BeginTooltip();
						ImGui::PushTextWrapPos(420.0f);
						ImGui::TextUnformatted(n.Why);
						ImGui::PopTextWrapPos();
						ImGui::EndTooltip();
					}
					ImGui::PopID();
				}
			}
		}

		// --- M107: the affair's own causal chain, from the knowledge graph ---
		if (!R.TopicChain.empty() || !R.TopicEffects.empty())
		{
			ImGui::Separator();
			ImGui::Text(T("Causes & effects (Wikidata)"));
			ImGui::SameLine();
			if (m_AnalysisChainSel == -2)
				ImGui::TextDisabled(T("(chain on globe)"));
			else if (ImGui::SmallButton(T("Show chain on globe##antc")))
				m_AnalysisChainSel = -2;

			auto chainList = [&](const char* head, std::vector<AnalysisChainNode>& nodes, const char* idTag)
			{
				if (nodes.empty()) return;
				ImGui::TextDisabled("%s", head);
				ImGui::Indent(14.0f);
				for (int k = 0; k < (int)nodes.size(); ++k)
				{
					AnalysisChainNode& n = nodes[k];
					ImGui::PushID(idTag);
					ImGui::PushID(k);

					std::string lbl = n.Hit.Title;
					if (n.Hit.Year != INT_MIN) lbl += "  (" + FormatYear(n.Hit.Year) + ")";
					if (!n.Hit.HasCoords)      lbl += "  " + std::string(T("(no location)"));
					if (n.Hit.Saved)           lbl += "  [saved]";
					lbl += "##tcn";
				// M124: buttons first — see the hit-row note above.
					if (!m_AnalysisBusy)
					{
						if (ImGui::SmallButton(T("Deepen##tcn")))
							RunAnalysisDispatch(n.Hit.Title);
						ImGui::SameLine();
					}
					if (!m_SearchAutoSave && n.Hit.Persistable() && !n.Hit.Saved)
					{
						if (ImGui::SmallButton(T("Save##tcn")))
						{
							std::vector<SearchHit> one{ n.Hit };
							SaveHitsChecked(one);   // M108
							n.Hit.Saved = one[0].Saved;
						}
						ImGui::SameLine();
					}
					if (ImGui::Selectable(lbl.c_str()))
						NavigateToHit(n.Hit);
					if (ImGui::IsItemHovered() && !n.Link.empty())
						ImGui::SetTooltip("%s", n.Link.c_str());
					ImGui::PopID();
					ImGui::PopID();
				}
				ImGui::Unindent(14.0f);
			};
			chainList(T("Leading up to it:"),  R.TopicChain,   "antcc");
			chainList(T("Flowing out of it:"), R.TopicEffects, "antce");
		}
		else if (R.Provider == "wikipedia+wikidata")
		{
			ImGui::TextDisabled(T("(the knowledge graph has no cause/effect claims here -\n"
			                      "switch to AI judgement to trace chains per country)"));
		}

		// --- horizontal: countries -----------------------------------------
		ImGui::Separator();
		ImGui::Text(T("Countries (%zu)"), R.Countries.size());
		bool anyUntraced = false;
		for (const auto& c : R.Countries) if (!c.ChainDone) { anyUntraced = true; break; }
		if (anyUntraced && !m_AnalysisBusy)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Trace all histories##an")))
			{
				m_ChainQueue.clear();
				for (int i = 0; i < (int)R.Countries.size(); ++i)
					if (!R.Countries[i].ChainDone) m_ChainQueue.push_back(i);
				PumpChainQueue();
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(T("Runs the vertical pass for every country, one at a\ntime (each is one LLM call + Wikidata lookups)."));
		}

		for (int i = 0; i < (int)R.Countries.size(); ++i)
		{
			AnalysisCountry& c = R.Countries[i];
			ImGui::PushID(i);

			// Strength bar doubles as the header: colour runs teal → red.
			const ImVec4 bar{ 0.25f + 0.65f * c.Strength, 0.55f - 0.25f * c.Strength,
			                  0.55f - 0.35f * c.Strength, 1.0f };
			ImGui::PushStyleColor(ImGuiCol_PlotHistogram, bar);
			char overlay[160];
			std::snprintf(overlay, sizeof(overlay), "%s  %.0f%%", c.Name.c_str(), c.Strength * 100.0f);
			ImGui::ProgressBar(c.Strength, ImVec2(-1.0f, 0.0f), overlay);
			ImGui::PopStyleColor();
			if (ImGui::IsItemHovered() && !c.Role.empty())
				ImGui::SetTooltip("%s", c.Role.c_str());

			if (!c.Role.empty())
				ImGui::TextDisabled("  %s", c.Role.c_str());

			// M122: camp assignment — one click cycles neutral → A → B.
			if (m_AnalysisViewMode == 1)
			{
				static const char* kCampLbl[3] = { "Neutral", "Camp A", "Camp B" };
				static const ImVec4 kCampCol[3] = {
					ImVec4(0.45f, 0.45f, 0.45f, 1.0f),
					ImVec4(0.70f, 0.25f, 0.20f, 1.0f),
					ImVec4(0.22f, 0.38f, 0.70f, 1.0f),
				};
				ImGui::PushStyleColor(ImGuiCol_Button, kCampCol[c.Camp]);
				if (ImGui::SmallButton((std::string(T(kCampLbl[c.Camp])) + "##camp").c_str()))
					c.Camp = (c.Camp + 1) % 3;
				ImGui::PopStyleColor();
				ImGui::SameLine();
			}

			if (c.HasLocation)
			{
				if (ImGui::SmallButton(T("Fly to##anc")))
				{
					m_OrbitCamera.SetTargetYaw(c.Location.Longitude);
					m_OrbitCamera.SetTargetPitch(glm::clamp(c.Location.Latitude, -75.0f, 75.0f));
					m_OrbitCamera.SetTargetDistance(170.0f);
				}
				ImGui::SameLine();
			}
			if (!c.ChainDone)
			{
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Trace history##anc")))
					RunChainFor(i);
			}
			else if (!c.ChainError.empty())
			{
				ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.45f, 1.0f), "%s", c.ChainError.c_str());
				ImGui::SameLine();
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Retry##anc")))
				{
					c.ChainDone = false;
					RunChainFor(i);
				}
			}
			else if (!c.Chain.empty())
			{
				if (m_AnalysisChainSel == i)
				{
					ImGui::TextDisabled(T("(chain on globe)"));
				}
				else if (ImGui::SmallButton(T("Show chain on globe##anc")))
				{
					m_AnalysisChainSel = i;
				}

				// The vertical chain, oldest first.
				ImGui::Indent(14.0f);
				for (int k = 0; k < (int)c.Chain.size(); ++k)
				{
					AnalysisChainNode& n = c.Chain[k];
					ImGui::PushID(k);

					std::string lbl = std::to_string(k + 1) + ". " + n.Hit.Title;
					if (n.Hit.Year != INT_MIN) lbl += "  (" + FormatYear(n.Hit.Year) + ")";
					if (!n.Hit.HasCoords)      lbl += "  " + std::string(T("(no location)"));
					if (n.Hit.Saved)           lbl += "  [saved]";
					lbl += "##cn";
				// M124: buttons first — see the hit-row note above. The
					// recursion step: any node can become the next topic.
					if (!m_AnalysisBusy)
					{
						if (ImGui::SmallButton(T("Deepen##cn")))
							RunAnalysisDispatch(n.Hit.Title);
						if (ImGui::IsItemHovered())
							ImGui::SetTooltip(T("Analyze THIS node as its own affair -\nthe loop that keeps digging."));
						ImGui::SameLine();
					}
					if (!m_SearchAutoSave && n.Hit.Persistable() && !n.Hit.Saved)
					{
						if (ImGui::SmallButton(T("Save##cn")))
						{
							std::vector<SearchHit> one{ n.Hit };
							SaveHitsChecked(one);   // M108
							n.Hit.Saved = one[0].Saved;
						}
						ImGui::SameLine();
					}
					if (ImGui::Selectable(lbl.c_str()))
						NavigateToHit(n.Hit);
					if (ImGui::IsItemHovered() && !n.Link.empty())
						ImGui::SetTooltip("%s", n.Link.c_str());

					if (!n.Link.empty())
						ImGui::TextDisabled("     -> %s", n.Link.c_str());
					ImGui::PopID();
				}
				ImGui::Unindent(14.0f);
			}
			ImGui::Spacing();
			ImGui::PopID();
		}

		// --- horizontal: people + related entities --------------------------
		auto hitList = [&](const char* title, std::vector<SearchHit>& hits, const char* idTag)
		{
			if (hits.empty()) return;
			ImGui::Separator();
			ImGui::Text("%s (%zu)", title, hits.size());
			if (!m_SearchAutoSave)
			{
				int savable = 0;
				for (const auto& h : hits) if (h.Persistable() && !h.Saved) ++savable;
				if (savable > 0)
				{
					ImGui::SameLine();
					const std::string lbl = std::string(T("Save all")) + "##" + idTag;
					if (ImGui::SmallButton(lbl.c_str()))
						SaveHitsChecked(hits);   // M108
				}
			}
			int i = 0;
			for (auto& h : hits)
			{
				ImGui::PushID(idTag);
				ImGui::PushID(i++);
				std::string lbl = h.Title;
				lbl += "  [";
				lbl += HitKindName(h.Kind);
				lbl += "]";
				if (h.Year != INT_MIN) lbl += "  (" + FormatYear(h.Year) + ")";
				if (h.Saved)           lbl += "  [saved]";
				lbl += "##anh";
				// M124: the add-button comes FIRST on the row so it owns its
				// click — a full-width Selectable under a SameLine button
				// swallowed the first press (it jumped instead of adding).
				// Click the name to fly there; click "+ Simiducer" to add.
				{
					bool inB = false;
					for (const auto& b : m_Basket)
						if (b.Name == h.Title) { inB = true; break; }
					if (inB)
						ImGui::TextDisabled(T("(in Simiducer)"));
					else if (ImGui::SmallButton(T("+ Simiducer##anhc")))
					{
						PinHit(h);   // stays resolvable after results change
						BasketKind bk = BasketKind::Web;
						if (h.Kind == HitKind::Person)
						{
							for (const auto& pr : m_People.All())
								if (pr.Name == h.Title) { bk = BasketKind::Per; break; }
						}
						else if (h.Kind == HitKind::Event || h.Kind == HitKind::Policy)
						{
							if (FindEventIndex(h.Title, h.Year == INT_MIN ? 0 : h.Year) >= 0)
								bk = BasketKind::Evt;
						}
						m_Basket.push_back({ bk, h.Title });
					}
					ImGui::SameLine();
				}
				if (ImGui::Selectable(lbl.c_str()))
					NavigateToHit(h);
				if (ImGui::IsItemHovered() && !h.Snippet.empty())
					ImGui::SetTooltip("%s", h.Snippet.c_str());
				ImGui::PopID();
				ImGui::PopID();
			}
		};
		hitList(T("Key people"), R.People,  "anp");
		hitList(T("Related events & policies"), R.Related, "anr");

		// --- M119: compare what the analysis surfaced -----------------------
		// Two events, two people, or an event and a person: similarities and
		// differences, synthesized offline from the local databases.
		ImGui::Separator();
		ImGui::Text(T("Simiducer (%zu in basket)"), m_Basket.size());
		if (m_Basket.size() < 2)
			ImGui::TextDisabled("%s", T("Use the + Simiducer buttons to pick two events/people, then compare."));
		else
		{
			int removeIdx = -1;
			for (int i = 0; i < (int)m_Basket.size(); ++i)
			{
				ImGui::TextDisabled("  %d. %s", i + 1, LD(m_Basket[i].Name).c_str());
				ImGui::SameLine();
				const std::string x = std::string(T("Remove")) + "##anbk" + std::to_string(i);
				if (ImGui::SmallButton(x.c_str())) removeIdx = i;
			}
			if (removeIdx >= 0) m_Basket.erase(m_Basket.begin() + removeIdx);

			// M130: same question-driven engine as the Simiducer window.
			// M135: a basket change opens a fresh conversation (overview);
			// Refresh re-poses the question in the ask box as a follow-up.
			{
				std::string sig;
				for (const auto& b : m_Basket) sig += b.Name + "\x1f";
				if (sig != m_CmpSig && m_CmpAiState != FetchState::Loading)
					RunBasketAsk("");
			}
			if (ImGui::SmallButton(T("Refresh##anbk")))
				RunBasketAsk(m_CmpAskBuf);
		}
		if (m_CmpAiState == FetchState::Loading)
			ImGui::TextDisabled("%s", T("Thinking..."));
		if (!m_ComparisonAnalysis.empty())
		{
			ImGui::Separator();
			DrawLinkedText(m_ComparisonAnalysis, "ancmp");
		}

		ImGui::Separator();
		ImGui::TextDisabled(T("Tip: tick 'Save to disk' above and every grounded node\n"
		                      "lands in the ingest layer - each analysis feeds the next."));
	}

	// The AI channel needs a key. Rather than grey the box out forever, ask for
	// one here. The key goes straight to assets/ai_config.json (gitignored) and
	// is never logged — note we print cfg.Ok(), never the key itself.
	void HistoricalMapLayer::DrawAiKeyModal()
	{
		if (!m_ShowAiKeyModal) return;

		ImGui::OpenPopup(T("AI API key"));
		ImVec2 center = ImGui::GetIO().DisplaySize;
		ImGui::SetNextWindowPos(ImVec2(center.x * 0.5f, center.y * 0.5f),
			ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

		if (ImGui::BeginPopupModal(T("AI API key"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			ImGui::TextWrapped(T("The AI channel needs an API key."));
			ImGui::TextDisabled(T("Stored in assets/ai_config.json, which is gitignored."));
			ImGui::Separator();

			ImGui::TextDisabled(T("Provider: %s"), LoadAiConfig().Provider.c_str());
			ImGui::PushItemWidth(360.0f);
			ImGui::InputText("##aikeymodal", m_AiKeyModalBuf, sizeof(m_AiKeyModalBuf),
				ImGuiInputTextFlags_Password);
			ImGui::PopItemWidth();
			ImGui::TextDisabled(T("You can also set the HM_AI_API_KEY environment variable."));

			ImGui::Separator();

			const bool hasText = (m_AiKeyModalBuf[0] != '\0');
			if (!hasText) UiBeginDisabled();
			if (ImGui::Button(T("Save and enable")))
			{
				AiConfig cfg = LoadAiConfig();
				cfg.ApiKey = m_AiKeyModalBuf;
				if (SaveAiConfig(cfg))
				{
					ReloadAiClients();
					// Only tick the box if the key actually took effect.
					m_SearchAi = m_SearchHub && m_SearchHub->AiAvailable();
				}
				// Don't leave the key sitting in a UI buffer.
				std::memset(m_AiKeyModalBuf, 0, sizeof(m_AiKeyModalBuf));
				m_ShowAiKeyModal = false;
				ImGui::CloseCurrentPopup();
			}
			if (!hasText) UiEndDisabled();

			ImGui::SameLine();
			if (ImGui::Button(T("Cancel (leave AI off)")))
			{
				std::memset(m_AiKeyModalBuf, 0, sizeof(m_AiKeyModalBuf));
				m_SearchAi       = false;
				m_ShowAiKeyModal = false;
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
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

	void HistoricalMapLayer::DrawProvenance(const Provenance& prov, IngestFile file,
	                                        const std::string& name, const char* id)
	{
		if (!prov.Ingested) return;   // curated → read-only, no badge

		ImGui::Separator();

		if (prov.Verified)
			ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f), T("verified"));
		else if (prov.FromAi())
			ImGui::TextColored(ImVec4(0.85f, 0.65f, 1.00f, 1.0f), T("AI-generated - unverified"));
		else
			ImGui::TextColored(ImVec4(1.00f, 0.80f, 0.40f, 1.0f), T("ingested - unverified"));

		if (!prov.Source.empty())
			ImGui::TextDisabled(T("source: %s"), prov.Source.c_str());
		if (!prov.FetchedAt.empty())
			ImGui::TextDisabled(T("fetched: %s"), prov.FetchedAt.c_str());
		// M105: who wrote this record. Empty = pre-M105 / signed-out save.
		if (!prov.Owner.empty())
			ImGui::TextDisabled(T("owner: %s"), prov.Owner.c_str());

		// M105: patch the LIVE database copy of this record so badge changes
		// take effect the same frame the file is rewritten.
		auto patchLive = [&](auto&& fn)
		{
			switch (file)
			{
				case IngestFile::Cities:
					if (City* c = m_Cities.FindMutable(name)) fn(c->Prov);
					break;
				case IngestFile::Events:
					if (HistoricalEvent* e = m_Events.FindMutable(name)) fn(e->Prov);
					break;
				case IngestFile::Persons:
					if (HistoricalPerson* p = m_People.FindMutable(name)) fn(p->Prov);
					break;
			}
		};

		if (!prov.SourceUrl.empty())
		{
			if (ImGui::SmallButton((std::string(T("Open source##pv")) + id).c_str()))
				OpenUrl(prov.SourceUrl);
			ImGui::SameLine();
		}

		// M105: a locked record shows only its lock state. No verify, no
		// unverify, no remove — for anyone. Only the owner (or anyone, when the
		// record predates ownership) may unlock it.
		if (prov.Locked)
		{
			if (prov.Owner.empty())
				ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.45f, 1.0f), T("locked"));
			else
				ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.45f, 1.0f),
					T("locked by %s"), prov.Owner.c_str());
			if (prov.CanToggleLock(m_ProfileName))
			{
				ImGui::SameLine();
				if (ImGui::SmallButton((std::string(T("Unlock##pv")) + id).c_str()))
				{
					if (SearchIngest::SetLocked(file, name, false))
						patchLive([](Provenance& p) { p.Locked = false; });
				}
			}
			else
			{
				ImGui::SameLine();
				ImGui::TextDisabled(T("(only the owner can unlock)"));
			}
			return;   // frozen: no other controls
		}

		// M105: lock control for unlocked records. Locking claims the record
		// for the current profile if it was unowned, so the lock has an owner
		// to answer to from then on.
		if (prov.CanToggleLock(m_ProfileName))
		{
			if (ImGui::SmallButton((std::string(T("Lock##pv")) + id).c_str()))
			{
				if (SearchIngest::SetLocked(file, name, true, m_ProfileName))
					patchLive([&](Provenance& p) {
						p.Locked = true;
						if (p.Owner.empty()) p.Owner = m_ProfileName;
					});
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip(T("Freeze this record: nobody can verify, edit or\nremove it until you unlock it."));
			ImGui::SameLine();
		}

		if (!prov.Verified)
		{
			if (ImGui::SmallButton((std::string(T("Mark verified##pv")) + id).c_str()))
			{
				if (SearchIngest::SetVerified(file, name, true))
				{
					// Patch the live record too, so the badge flips immediately.
					switch (file)
					{
						case IngestFile::Cities:
							if (City* c = m_Cities.FindMutable(name)) c->Prov.Verified = true;
							break;
						case IngestFile::Events:
							if (HistoricalEvent* e = m_Events.FindMutable(name)) e->Prov.Verified = true;
							break;
						case IngestFile::Persons:
							if (HistoricalPerson* p = m_People.FindMutable(name)) p->Prov.Verified = true;
							break;
					}
				}
			}
			ImGui::SameLine();
		}
		else if (ImGui::SmallButton((std::string(T("Unverify##pv")) + id).c_str()))
		{
			if (SearchIngest::SetVerified(file, name, false))
			{
				switch (file)
				{
					case IngestFile::Cities:
						if (City* c = m_Cities.FindMutable(name)) c->Prov.Verified = false;
						break;
					case IngestFile::Events:
						if (HistoricalEvent* e = m_Events.FindMutable(name)) e->Prov.Verified = false;
						break;
					case IngestFile::Persons:
						if (HistoricalPerson* p = m_People.FindMutable(name)) p->Prov.Verified = false;
						break;
				}
			}
			ImGui::SameLine();
		}

		if (ImGui::SmallButton((std::string(T("Remove##pv")) + id).c_str()))
		{
			// Deferred: `prov`/`name` alias database storage that the erase would
			// invalidate. ApplyPendingRemove() runs after every window is drawn.
			m_PendingRemove = { true, file, name };
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(T("Deletes this record from the ingest layer.\nYour curated data is not touched."));
	}

	// A remote hit gets the same treatment as any curated entity: a typed
	// header, kind-specific facts, the in-app Reader, Ask AI, and the comparison
	// basket. The one thing it does NOT get is a claim of authority — the
	// provenance line says exactly where the text came from.
	void HistoricalMapLayer::DrawWebHitInfo(const SearchHit& h)
	{
		const bool isAi = (h.Channel & Channel_Ai) != 0;

		// Header: colour-coded by channel, same palette as the results list.
		ImGui::PushStyleColor(ImGuiCol_Text, isAi ? ImVec4(0.85f, 0.65f, 1.00f, 1.0f)
		                                          : ImVec4(0.45f, 0.85f, 0.95f, 1.0f));
		ImGui::TextWrapped("%s", h.Title.c_str());
		ImGui::PopStyleColor();

		// Provenance, always. The user must never have to guess.
		if (h.Grounded)
			ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.55f, 1.0f),
				T("grounded on Wikidata (%s)"), h.Provider.c_str());
		else if (isAi)
			ImGui::TextDisabled(T("AI-generated - coordinates unverified"));
		else
			ImGui::TextDisabled(T("Live from %s - not in your local data"), h.Provider.c_str());

		// Kind-specific facts. This is the "processing" step: a raw article
		// becomes a country / policy / person / event with typed fields.
		switch (h.Kind)
		{
			case HitKind::Country:
				ImGui::TextDisabled(T("Present-day country (borders not imported)"));
				break;
			case HitKind::Region:
				ImGui::TextDisabled(T("Historical polity (borders not imported)"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Attested %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Policy:
				ImGui::TextDisabled(T("Policy / treaty / charter"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Enacted %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Person:
				ImGui::TextDisabled(T("Person"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Born %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::Event:
				ImGui::TextDisabled(T("Event"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Occurred %s"), FormatYear(h.Year).c_str());
				break;
			case HitKind::City:
				ImGui::TextDisabled(T("City"));
				if (h.Year != INT_MIN)
					ImGui::TextDisabled(T("Founded %s"), FormatYear(h.Year).c_str());
				break;
			default:
				ImGui::TextDisabled(T("Article (unclassified)"));
				break;
		}

		if (h.HasCoords)
			ImGui::TextDisabled(T("Location %.2f, %.2f"), h.Lat, h.Lon);
		else
			ImGui::TextDisabled(T("No coordinates - cannot be placed on the globe"));

		if (!h.Snippet.empty())
		{
			ImGui::Separator();
			DrawLinkedText(h.Snippet, "webhit");
		}

		ImGui::Separator();

		// Read mode: pull the full article into the in-app Reader. Works for any
		// title (OpenReader resolves it through Wikipedia's search), so even a
		// Google or AI hit can be read here — it just may find nothing.
		if (ImGui::SmallButton(T("Read here##web"))) OpenReader(h.Title);
		ImGui::SameLine();
		if (ImGui::SmallButton(T("Ask AI##web")))    OpenAskAI(h.Title);
		ImGui::SameLine();
		if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze##web")))
		{
			// M108: promote this entity to a full affair analysis.
			RunAnalysisDispatch(h.Title);
		}
		if (!h.Url.empty())
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(T("Open source##web"))) OpenUrl(h.Url);
		}

		// Comparison — the whole point of the request: web entities sit in the
		// same basket as curated ones.
		bool inB = false;
		for (const auto& b : m_Basket)
			if (b.Kind == BasketKind::Web && b.Name == h.Title) { inB = true; break; }
		if (inB) ImGui::TextDisabled(T("(in Simiducer)"));
		else if (ImGui::SmallButton(T("+ Simiducer##web")))
		{
			PinHit(h);
			m_Basket.push_back({ BasketKind::Web, h.Title });
		}

		if (h.Persistable())
		{
			ImGui::SameLine();
			const bool saved = h.Saved;
			if (saved) ImGui::TextDisabled(T("(saved)"));
			else if (ImGui::SmallButton(T("Save to disk##web")))
			{
				std::vector<SearchHit> one{ h };   // M108: through the gate
				const SaveOutcome o = SaveHitsChecked(one);
				if (one[0].Saved)
				{
					for (auto& p : m_PinnedHits) if (p.Title == h.Title) p.Saved = true;
					for (auto& r : m_RemoteHits) if (r.Title == h.Title) r.Saved = true;
				}
				if (o.Conflicts > 0)
					m_SearchStatus = SaveOutcomeText(o);
			}
		}
		else
		{
			ImGui::TextDisabled("(%s)", T(h.UnpersistableReason()));
			// An ungrounded AI row is one click away from being usable.
			if (!h.Grounded && m_Extractor && !m_GroundBusy)
			{
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Ground it##web")))
				{
					// Ground just this one, in the shared list if present.
					bool inList = false;
					for (const auto& r : m_RemoteHits) if (r.Title == h.Title) { inList = true; break; }
					if (!inList) m_RemoteHits.push_back(h);
					GroundRemoteHits(false);
				}
			}
		}
	}

	void HistoricalMapLayer::DrawRemoteResults()
	{
		if (m_RemoteHits.empty() && !m_SearchBusy) return;

		ImGui::Text(T("Results (web / AI):"));

		// M104: one button processes every row — whatever channel it came from —
		// into the app's entity model, using Wikidata for type/place/date.
		if (!m_RemoteHits.empty())
		{
			ImGui::SameLine();
			if (m_GroundBusy)
			{
				ImGui::TextDisabled(T("grounding..."));
				ImGui::SameLine();
				if (ImGui::SmallButton(T("Stop##gr")) && m_Extractor)
				{
					m_Extractor->Stop();
					m_GroundBusy = false;
				}
			}
			else
			{
				int ungrounded = 0;
				for (const auto& h : m_RemoteHits) if (!h.Grounded) ++ungrounded;
				if (ungrounded > 0 && ImGui::SmallButton(T("Process into app")))
					GroundRemoteHits(m_SearchAutoSave);
				else if (ungrounded == 0)
					ImGui::TextDisabled(T("(all grounded)"));
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip(T("Resolve every result against Wikidata:\n"
					                    "type from P31, coordinates from P625, date from P571/P569/P580.\n"
					                    "AI rows lose any coordinate Wikidata cannot confirm."));
			}
		}

		if (ImGui::BeginChild("##remotehits", ImVec2(0.0f, 160.0f), true))
		{
			if (m_SearchBusy && m_RemoteHits.empty())
				ImGui::TextDisabled(T("querying..."));

			int i = 0;
			for (auto& h : m_RemoteHits)
			{
				ImGui::PushID(i++);

				// Channel badge: colour tells you at a glance whether this line
				// came off a real article or out of a language model.
				const bool isAi = (h.Channel & Channel_Ai) != 0;
				const ImVec4 badge = isAi ? ImVec4(0.85f, 0.65f, 1.0f, 1.0f)    // violet = AI
				                          : ImVec4(0.45f, 0.85f, 0.95f, 1.0f);  // cyan   = web
				ImGui::TextColored(badge, "%s", isAi ? "AI" : (h.Provider == "google" ? "GG" : "WK"));
				ImGui::SameLine();

				std::string label = h.Title;
				label += "  [";
				label += HitKindName(h.Kind);
				label += "]";
				if (h.Grounded)        label += "*";   // type came from Wikidata P31
				if (h.Year != INT_MIN) label += "  (" + FormatYear(h.Year) + ")";
				if (!h.HasCoords)      label += "  " + std::string(T("(no location)"));
				if (h.Saved)           label += "  [saved]";
				label += "##rh";

				if (ImGui::Selectable(label.c_str())) NavigateToHit(h);
				if (ImGui::IsItemHovered() && !h.Snippet.empty())
				{
					ImGui::BeginTooltip();
					ImGui::PushTextWrapPos(420.0f);
					ImGui::TextUnformatted(h.Snippet.c_str());
					if (isAi)
						ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.4f, 1.0f),
							T("\nAI-generated. Coordinates and dates may be wrong."));
					ImGui::PopTextWrapPos();
					ImGui::EndTooltip();
				}

				ImGui::Indent(24.0f);
				// Read mode straight off the result row — no need to select first.
				if (ImGui::SmallButton(T("Read"))) OpenReader(h.Title);
				ImGui::SameLine();
				// M108: search and analysis meet here — one click hands any
				// result to the analysis pipeline (whichever source is picked).
				if (!m_AnalysisBusy && ImGui::SmallButton(T("Analyze")))
				{
					RunAnalysisDispatch(h.Title);
				}
				ImGui::SameLine();

				bool inBasket = false;
				for (const auto& b : m_Basket)
					if (b.Kind == BasketKind::Web && b.Name == h.Title) { inBasket = true; break; }
				if (inBasket)
					ImGui::TextDisabled(T("(compared)"));
				else if (ImGui::SmallButton(T("Compare")))
				{
					PinHit(h);   // survive the next query
					m_Basket.push_back({ BasketKind::Web, h.Title });
				}
				ImGui::SameLine();

				if (!h.Url.empty())
				{
					if (ImGui::SmallButton(T("Open source"))) OpenUrl(h.Url);
					ImGui::SameLine();
				}
				if (h.Persistable() && !h.Saved)
				{
					if (ImGui::SmallButton(T("Save")))
					{
						std::vector<SearchHit> one{ h };   // M108: through the gate
						const SaveOutcome o = SaveHitsChecked(one);
						h.Saved = one[0].Saved;
						if (o.Conflicts > 0)
							m_SearchStatus = SaveOutcomeText(o);
					}
				}
				else if (h.Saved)
				{
					ImGui::TextDisabled(T("saved"));
				}
				else
				{
					// Be explicit about *why* a row can't be stored — otherwise a
					// missing Save button reads as a bug.
					ImGui::TextDisabled("(%s)", T(h.UnpersistableReason()));
				}
				ImGui::Unindent(24.0f);
				ImGui::PopID();
			}
		}
		ImGui::EndChild();

		if (m_IngestCount > 0)
			ImGui::TextDisabled(T("Ingest layer: %d record(s)"), m_IngestCount);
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

		// --- Recent / ongoing events (M89): current-affairs items from the
		//     Wikipedia Current Events pipeline that are near this country or
		//     mention it by name. This is the "what's happening now" layer that
		//     complements the historical events.
		{
			std::string q = c.Name;
			for (char& ch : q) ch = (char)std::tolower((unsigned char)ch);
			auto mentions = [&](const std::string& s){
				std::string l = s;
				for (char& ch : l) ch = (char)std::tolower((unsigned char)ch);
				return l.find(q) != std::string::npos;
			};

			std::vector<const HistoricalEvent*> hits;
			bool anyCurrent = false;
			for (const auto& e : m_Events.All())
			{
				if (!e.Current) continue;
				anyCurrent = true;
				const float dLat = e.Location.Latitude  - c.Location.Latitude;
				const float dLon = e.Location.Longitude - c.Location.Longitude;
				const bool isNear = (dLat * dLat + dLon * dLon) < (24.0f * 24.0f);
				if (isNear || mentions(e.Name) || mentions(e.Description))
					hits.push_back(&e);
				if (hits.size() >= 8) break;
			}

			ImGui::Spacing();
			ImGui::TextDisabled("%s", T("Recent events"));
			if (!hits.empty())
			{
				for (const HistoricalEvent* e : hits)
				{
					ImGui::Bullet();
					ImGui::TextWrapped("%s", LD(e->Name).c_str());
					if (!e->Description.empty())
						ImGui::TextDisabled("    %s", LD(e->Description).c_str());
				}
			}
			else if (!anyCurrent)
			{
				if (m_LlmAsk && m_LlmAsk->Configured())
				{
					if (ImGui::SmallButton(T("Fetch current world events##cev")))
						FetchCurrentEvents();
					ImGui::TextDisabled("%s", T("(pulls today's events from Wikipedia)"));
				}
				else
					ImGui::TextDisabled("%s", T("Configure AI in Settings to fetch current events."));
			}
			else
			{
				ImGui::TextDisabled("%s", T("No recent events for this country."));
			}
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

	float HistoricalMapLayer::TierAlpha(float d, float lo, float hi, float fade)
	{
		if (fade <= 0.0f) return (d >= lo && d <= hi) ? 1.0f : 0.0f;
		if (d < lo - fade || d > hi + fade) return 0.0f;
		if (d < lo) return (d - (lo - fade)) / fade;
		if (d > hi) return ((hi + fade) - d) / fade;
		return 1.0f;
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
		// LOD: cities are the innermost tier. Cross-fade so they read solid up
		// close and ghost out as the province/country tiers take over.
		const float tierA = TierAlpha(glm::length(camPos), R * 1.1f, R * 1.7f, R * 0.6f);
		if (tierA <= 0.02f) return;

		// 1. Project every near-hemisphere city that clears the zoom tier to
		//    screen. `rank` (importance) drives who wins overlaps; capitals get
		//    a gold tint.
		const int minScore = CityMinScore();
		struct Lbl { ImVec2 pos; int rank; bool capital; std::string name; };
		std::vector<Lbl> labels;
		labels.reserve(m_Cities.All().size());
		for (const auto& city : m_Cities.All())
		{
			if (!city.ExistsAt(m_Year)) continue;             // not founded yet (M99)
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
			const ImU32 col = L.capital ? IM_COL32(255, 226, 148, (int)(245 * tierA))   // gold
			                            : IM_COL32(255, 255, 255, (int)(240 * tierA));  // white
			dl->AddText(ImVec2(L.pos.x + 1.0f, L.pos.y + 1.0f), IM_COL32(0, 0, 0, (int)(210 * tierA)), L.name.c_str());
			dl->AddText(L.pos, col, L.name.c_str());
		}
	}

	// Resident modern-country labels (M88): every present-day country's name,
	// always shown (independent of the timeline), in TEAL UPPERCASE so it reads
	// as a distinct layer from the warm city labels and the amber historical
	// polities. Zoom-tiered by population + overlap-culled like the city labels.
	void HistoricalMapLayer::DrawCountryLabels()
	{
		if (m_Countries.All().empty()) return;

		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		const float w = (float)win.GetWidth();
		const float h = (float)win.GetHeight();
		if (w < 1.0f || h < 1.0f) return;

		const glm::vec3 camPos = m_OrbitCamera.GetPosition();
		const float     R  = GlobeView::kRadius;
		const float     R2 = R * R;
		const glm::mat4 vp = m_OrbitCamera.GetViewProjection();
		// LOD: countries are the mid-far tier. Cross-fade so they read solid at
		// country zoom and ghost toward the province (near) and continent (far).
		const float tierA = TierAlpha(glm::length(camPos), R * 2.5f, R * 3.4f, R * 0.7f);
		if (tierA <= 0.02f) return;
		const int minScore = CityMinScore();   // reuse the zoom→threshold curve

		struct Lbl { ImVec2 pos; long long rank; std::string name; };
		std::vector<Lbl> labels;
		labels.reserve(m_Countries.All().size());
		for (const auto& co : m_Countries.All())
		{
			if (co.Population < minScore) continue;            // zoom tier
			const glm::vec3 sp = GlobeView::ToSphere(co.Location);
			if (glm::dot(sp, camPos) <= R2) continue;          // far hemisphere
			const glm::vec4 clip = vp * glm::vec4(sp * 1.01f, 1.0f);
			if (clip.w <= 1e-4f) continue;
			const float ndcX = clip.x / clip.w, ndcY = clip.y / clip.w;
			if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f) continue;
			const float sx = (ndcX * 0.5f + 0.5f) * w;
			const float sy = (1.0f - (ndcY * 0.5f + 0.5f)) * h;

			std::string up = LD(co.Name);
			for (char& ch : up) ch = (char)std::toupper((unsigned char)ch);
			labels.push_back({ ImVec2(sx, sy), co.Population, std::move(up) });
		}

		std::sort(labels.begin(), labels.end(),
			[](const Lbl& a, const Lbl& b) { return a.rank > b.rank; });

		std::string selUp = LD(m_SelectedCountryName);
		for (char& ch : selUp) ch = (char)std::toupper((unsigned char)ch);

		ImDrawList* dl = ImGui::GetBackgroundDrawList();   // below UI windows
		std::vector<ImVec4> taken;
		taken.reserve(labels.size());
		for (const auto& L : labels)
		{
			const ImVec2 sz = ImGui::CalcTextSize(L.name.c_str());
			// Center the country label on its centroid.
			const ImVec2 pos(L.pos.x - sz.x * 0.5f, L.pos.y - sz.y * 0.5f);
			const ImVec4 box(pos.x - 3.0f, pos.y - 2.0f, pos.x + sz.x + 3.0f, pos.y + sz.y + 2.0f);
			bool overlaps = false;
			for (const auto& t : taken)
				if (box.x < t.z && box.z > t.x && box.y < t.w && box.w > t.y)
				{ overlaps = true; break; }
			if (overlaps) continue;
			taken.push_back(box);
			const bool sel = (!selUp.empty() && L.name == selUp);
			const ImU32 col = sel ? IM_COL32(150, 255, 240, (int)(255 * tierA))   // brighter if selected
			                      : IM_COL32(90, 220, 205, (int)(220 * tierA));   // teal
			dl->AddText(ImVec2(pos.x + 1.0f, pos.y + 1.0f), IM_COL32(0, 20, 24, (int)(200 * tierA)), L.name.c_str());
			dl->AddText(pos, col, L.name.c_str());
		}
	}

	// Continent + ocean names — the far-zoom LOD tier. They fade IN as the
	// camera pulls back (when individual countries become too small to read),
	// so pulling out reads "whole Earth → continents/oceans" and zooming in
	// hands off to countries, then cities.
	void HistoricalMapLayer::DrawGeoLabels()
	{
		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		const float w = (float)win.GetWidth();
		const float h = (float)win.GetHeight();
		if (w < 1.0f || h < 1.0f) return;

		const glm::vec3 camPos = m_OrbitCamera.GetPosition();
		const float     R  = GlobeView::kRadius;
		const float     R2 = R * R;
		const glm::mat4 vp = m_OrbitCamera.GetViewProjection();
		const float dist = glm::length(camPos);

		// Fade in as the camera pulls past the country tier (R*2.8) toward the
		// whole-Earth view (~R*4.2), so continents/oceans own the far zoom.
		const float a = glm::clamp((dist - R * 2.8f) / (R * 4.2f - R * 2.8f), 0.0f, 1.0f);
		if (a <= 0.01f) return;

		ImDrawList* dl = ImGui::GetBackgroundDrawList();
		ImFont* font = ImGui::GetFont();
		const float S = std::min(w, h);

		struct Geo { const char* name; float lat; float lon; bool ocean; };
		static const Geo geos[] = {
			{ "AFRICA", 3.0f, 20.0f, false },        { "EUROPE", 50.0f, 15.0f, false },
			{ "ASIA", 45.0f, 90.0f, false },         { "NORTH AMERICA", 46.0f, -100.0f, false },
			{ "SOUTH AMERICA", -15.0f, -60.0f, false }, { "OCEANIA", -25.0f, 134.0f, false },
			{ "ANTARCTICA", -82.0f, 0.0f, false },
			{ "PACIFIC OCEAN", 0.0f, -150.0f, true }, { "ATLANTIC OCEAN", 5.0f, -30.0f, true },
			{ "INDIAN OCEAN", -25.0f, 75.0f, true },  { "SOUTHERN OCEAN", -60.0f, 40.0f, true },
			{ "ARCTIC OCEAN", 84.0f, 0.0f, true },
		};

		for (const Geo& g : geos)
		{
			const glm::vec3 sp = GlobeView::ToSphere({ g.lat, g.lon });
			if (glm::dot(sp, camPos) <= R2) continue;              // far hemisphere
			const glm::vec4 clip = vp * glm::vec4(sp * 1.01f, 1.0f);
			if (clip.w <= 1e-4f) continue;
			const float ndcX = clip.x / clip.w, ndcY = clip.y / clip.w;
			if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f) continue;
			const float sx = (ndcX * 0.5f + 0.5f) * w;
			const float sy = (1.0f - (ndcY * 0.5f + 0.5f)) * h;

			// Space out the glyphs for a cartographic feel.
			std::string t;
			for (const char* p = g.name; *p; ++p) { t += *p; if (p[1]) t += ' '; }

			const float fs = g.ocean ? glm::clamp(S * 0.021f, 14.0f, 22.0f)
			                         : glm::clamp(S * 0.030f, 20.0f, 34.0f);
			const int   av = (int)((g.ocean ? 0.70f : 0.88f) * a * 255.0f);
			const ImU32 col = g.ocean ? IM_COL32(120, 165, 205, av)
			                          : IM_COL32(224, 234, 238, av);
			const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f, t.c_str());
			const ImVec2 pos(sx - ts.x * 0.5f, sy - ts.y * 0.5f);
			dl->AddText(font, fs, ImVec2(pos.x + 1.5f, pos.y + 1.5f),
				IM_COL32(0, 10, 14, (int)(a * 150)), t.c_str());
			dl->AddText(font, fs, pos, col, t.c_str());
		}
	}

	// Province / state names — the mid-zoom LOD tier, between countries and
	// cities. Only shown once the camera is close enough to a country that the
	// division labels won't crowd; steel-blue, mixed case, overlap-culled.
	void HistoricalMapLayer::DrawAdminLabels()
	{
		if (m_Admin1.All().empty()) return;

		Hazel::Window& win = Hazel::Application::Get().GetWindow();
		const float w = (float)win.GetWidth();
		const float h = (float)win.GetHeight();
		if (w < 1.0f || h < 1.0f) return;

		const glm::vec3 camPos = m_OrbitCamera.GetPosition();
		const float     R  = GlobeView::kRadius;
		const float     R2 = R * R;
		const glm::mat4 vp = m_OrbitCamera.GetViewProjection();
		// LOD: provinces sit between countries and cities. Cross-fade so they
		// peak at the mid tier and ghost toward the neighbours.
		const float tierA = TierAlpha(glm::length(camPos), R * 1.8f, R * 2.3f, R * 0.5f);
		if (tierA <= 0.02f) return;

		struct Lbl { ImVec2 pos; std::string name; };
		std::vector<Lbl> labels;
		labels.reserve(m_Admin1.All().size());
		for (const auto& d : m_Admin1.All())
		{
			const glm::vec3 sp = GlobeView::ToSphere(d.Location);
			if (glm::dot(sp, camPos) <= R2) continue;
			const glm::vec4 clip = vp * glm::vec4(sp * 1.01f, 1.0f);
			if (clip.w <= 1e-4f) continue;
			const float ndcX = clip.x / clip.w, ndcY = clip.y / clip.w;
			if (ndcX < -1.0f || ndcX > 1.0f || ndcY < -1.0f || ndcY > 1.0f) continue;
			const float sx = (ndcX * 0.5f + 0.5f) * w;
			const float sy = (1.0f - (ndcY * 0.5f + 0.5f)) * h;
			labels.push_back({ ImVec2(sx, sy), LD(d.Name) });
		}

		ImDrawList* dl = ImGui::GetBackgroundDrawList();
		std::vector<ImVec4> taken;
		taken.reserve(labels.size());
		for (const auto& L : labels)
		{
			const ImVec2 sz = ImGui::CalcTextSize(L.name.c_str());
			const ImVec2 pos(L.pos.x - sz.x * 0.5f, L.pos.y - sz.y * 0.5f);
			const ImVec4 box(pos.x - 2.0f, pos.y - 1.0f, pos.x + sz.x + 2.0f, pos.y + sz.y + 1.0f);
			bool overlaps = false;
			for (const auto& t : taken)
				if (box.x < t.z && box.z > t.x && box.y < t.w && box.w > t.y)
				{ overlaps = true; break; }
			if (overlaps) continue;
			taken.push_back(box);
			dl->AddText(ImVec2(pos.x + 1.0f, pos.y + 1.0f), IM_COL32(0, 12, 18, (int)(190 * tierA)), L.name.c_str());
			dl->AddText(pos, IM_COL32(158, 178, 200, (int)(225 * tierA)), L.name.c_str());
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
				// M93: cleaner selection. The old flat 0.22-0.38 fills turned the
				// globe into muddy translucent blobs. Now only the SELECTED
				// polity gets a faint whitened glow fill + a bright pulsing
				// outline; every other polity is just a thin faint outline.
				const float outA = isSelected ? (0.70f + 0.30f * pulse)
				                              : (litGlobe ? 0.26f : 0.42f);
				const glm::vec4 outlineCol{ civColor.r, civColor.g, civColor.b, outA };

				// M93b: no area fill at all — selection is shown purely by the
				// bright pulsing outline below. The translucent fill just muddied
				// the globe (the "yellow blob"); dropping it keeps it clean.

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
			// City dots are the innermost tier: hidden at far zoom (clean
			// continent/country view), appearing as you zoom into a region.
			const int minScore = (glm::length(camPos) > R * 2.3f)
				? 2000000000 : CityMinScore();
			for (const auto& city : m_Cities.All())
			{
				if (!city.ExistsAt(m_Year)) continue;       // not founded yet (M99)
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
				// Minimal, crisp markers (no glow blobs). Capital = a small hollow
				// gold ring with a tiny core (the standard capital glyph); other
				// cities = a single tiny dot.
				if (city.Capital)
				{
					Hazel::Renderer2D::DrawCircle(billboard(1.6f * pf),
						glm::vec4{ 1.0f, 0.85f, 0.42f, 0.95f }, 0.35f, 0.05f);
					Hazel::Renderer2D::DrawCircle(billboard(0.55f * pf),
						glm::vec4{ 1.0f, 0.96f, 0.80f, 1.0f }, 1.0f, 0.1f);
				}
				else
				{
					Hazel::Renderer2D::DrawCircle(billboard(0.8f * pf),
						glm::vec4{ 0.92f, 0.96f, 1.0f, 0.95f }, 1.0f, 0.12f);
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
				auto pm = [&](float s) {
					glm::mat4 m(1.0f);
					m[0] = glm::vec4(x * s, 0.0f);
					m[1] = glm::vec4(y * s, 0.0f);
					m[2] = glm::vec4(z * s, 0.0f);
					m[3] = glm::vec4(pos,   1.0f);
					return m;
				};
				Hazel::Renderer2D::DrawCircle(pm(0.85f), glm::vec4{ 0.90f, 0.70f, 1.0f, 0.95f }, 1.0f, 0.12f);
			}
		}

		// 5. Event markers — billboarded toward the camera so they always face you.
		{
			constexpr int   kEventWindow = 50;
			const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
			const float ringPulse = 0.5f + 0.5f * std::sin(m_Time * 5.0f);
			// LOD (M94): event pins are detail — fade them out at far zoom so the
			// whole-globe view isn't a field of markers; they appear as you zoom
			// in to a region. Skip the whole layer when fully faded.
			const float evTierA = TierAlpha(glm::length(camPos), R * 1.05f, R * 1.7f, R * 0.5f);
			for (const auto& e : (evTierA <= 0.02f ? std::vector<HistoricalEvent>{}
			                                       : m_Events.ActiveNear(m_Year, kEventWindow)))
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
				const glm::vec4 dotCol { hue.r, hue.g, hue.b, (0.6f + 0.4f * closeness) * evTierA };
				const glm::vec4 ringCol{ hue.r, hue.g, hue.b, (0.28f + 0.30f * ringPulse) * closeness * evTierA };

				// Clean ROUND dot: soft glow halo + bright core (no square, no
				// busy 16-line ring — those turned into a field of hatched boxes).
				auto bb = [&](float s) {
					glm::mat4 m(1.0f);
					m[0] = glm::vec4(x * s, 0.0f);
					m[1] = glm::vec4(y * s, 0.0f);
					m[2] = glm::vec4(z * s, 0.0f);
					m[3] = glm::vec4(surfaceOut, 1.0f);
					return m;
				};
				Hazel::Renderer2D::DrawCircle(bb(0.85f), dotCol, 1.0f, 0.12f);
				(void)ringCol; (void)ringR;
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

		// 5c. Analysis overlay (M106): the affair's epicentre, an arc to every
		//     involved country (colour + alpha = the model's strength judgement,
		//     teal = peripheral, red = principal), and — when a chain is
		//     selected — that country's cause-and-effect path, oldest first,
		//     ending at the affair.
		if (m_ShowAnalysisViz && m_AnalysisResult.Ok)
		{
			const AnalysisResult& A = m_AnalysisResult;
			const float flow = 0.55f + 0.45f * std::sin(m_Time * 2.5f);

			// Billboarded ring at a lat/lon — the analysis layer's marker.
			auto ringAt = [&](const LatLon& where, float radius, const glm::vec4& col)
			{
				const glm::vec3 surface = GlobeView::ToSphere(where);
				if (!isFront(surface)) return;
				const glm::vec3 z = glm::normalize(camPos - surface);
				const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 c0 = surface + z * 0.5f;
				constexpr int seg = 20;
				for (int i = 0; i < seg; ++i)
				{
					const float t0 = (float)i       / seg * glm::two_pi<float>();
					const float t1 = (float)(i + 1) / seg * glm::two_pi<float>();
					// This Hazel build's DrawLine takes the second point by
					// non-const reference, so the endpoints must be mutable.
					glm::vec3 aa  = c0 + radius * (std::cos(t0) * x + std::sin(t0) * y);
					glm::vec3 bb2 = c0 + radius * (std::cos(t1) * x + std::sin(t1) * y);
					Hazel::Renderer2D::DrawLine(aa, bb2, col);
				}
			};

			const bool chainMode = m_AnalysisChainSel >= 0 &&
			                       m_AnalysisChainSel < (int)A.Countries.size() &&
			                       !A.Countries[m_AnalysisChainSel].Chain.empty();
			// M107: -2 selects the affair's OWN Wikidata causal chain.
			const bool topicChainMode = m_AnalysisChainSel == -2 &&
			                            (!A.TopicChain.empty() || !A.TopicEffects.empty());

			// The affair itself: pulsing double ring, current-affairs red.
			if (A.HasEpicenter)
			{
				const glm::vec4 hot{ 0.95f, 0.35f, 0.30f, 0.90f };
				ringAt(A.Epicenter, 2.6f + 1.0f * flow, hot);
				ringAt(A.Epicenter, 1.2f, hot);
			}

			if (topicChainMode)
			{
				// Draw a sequence of chain nodes as node→node arcs; causes flow
				// IN to the epicentre, effects flow OUT of it.
				auto drawSeq = [&](const std::vector<AnalysisChainNode>& nodes,
				                   bool intoEpicenter, const glm::vec3& hue)
				{
					LatLon prevLoc{ 0.0f, 0.0f }, firstLoc{ 0.0f, 0.0f };
					bool   hasPrev = false, hasFirst = false;
					const int n = (int)nodes.size();
					for (int k = 0; k < n; ++k)
					{
						const SearchHit& hit = nodes[k].Hit;
						if (!hit.HasCoords) continue;   // honest gap: unplaced node
						const LatLon loc{ hit.Lat, hit.Lon };
						const float t = n > 1 ? (float)k / (float)(n - 1) : 1.0f;
						const glm::vec4 col{ hue.r, hue.g, hue.b, 0.35f + 0.55f * t };
						if (hasPrev)
							strokeArc(prevLoc, loc, 32, col);
						ringAt(loc, 1.1f + 1.2f * t, col);
						prevLoc = loc;
						hasPrev = true;
						if (!hasFirst) { firstLoc = loc; hasFirst = true; }
					}
					if (hasPrev && A.HasEpicenter)
					{
						const glm::vec4 tie{ 0.95f, 0.40f, 0.30f, 0.45f + 0.45f * flow };
						// Causes converge on the affair; effects radiate from it.
						if (intoEpicenter) strokeArc(prevLoc, A.Epicenter, 32, tie);
						else               strokeArc(A.Epicenter, firstLoc, 32, tie);
					}
				};
				// Causes in gold, converging on the affair; effects in
				// red-orange, radiating out of it.
				drawSeq(A.TopicChain,   true,  glm::vec3(0.95f, 0.75f, 0.35f));
				drawSeq(A.TopicEffects, false, glm::vec3(0.95f, 0.50f, 0.25f));
			}
			else if (!chainMode && m_AnalysisViewMode == 1)
			{
				// M122 CAMPS: each involved country is a heat disc in its camp
				// colour (A red / B blue / neutral grey); size and alpha follow
				// the strength judgement. One pulsing axis joins the two camps'
				// strength-weighted centres — the confrontation line.
				auto heatAt = [&](const LatLon& where, float strength, const glm::vec4& col)
				{
					const glm::vec3 surface = GlobeView::ToSphere(where);
					if (!isFront(surface)) return;
					const glm::vec3 z = glm::normalize(camPos - surface);
					const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
					glm::vec3 x = glm::cross(worldUp, z);
					if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
					x = glm::normalize(x);
					const glm::vec3 y = glm::cross(z, x);
					const glm::vec3 pos = surface + z * 0.5f;
					auto billboard = [&](float s)
					{
						glm::mat4 m(1.0f);
						m[0] = glm::vec4(x * s, 0.0f);
						m[1] = glm::vec4(y * s, 0.0f);
						m[2] = glm::vec4(z * s, 0.0f);
						m[3] = glm::vec4(pos,   1.0f);
						return m;
					};
					const float R0 = 2.0f + 7.0f * strength;
					Hazel::Renderer2D::DrawCircle(billboard(R0),
						glm::vec4{ col.r, col.g, col.b, 0.14f + 0.08f * flow }, 1.0f, 0.9f);
					Hazel::Renderer2D::DrawCircle(billboard(R0 * 0.55f),
						glm::vec4{ col.r, col.g, col.b, 0.30f }, 1.0f, 0.6f);
					Hazel::Renderer2D::DrawCircle(billboard(R0 * 0.22f),
						glm::vec4{ col.r, col.g, col.b, 0.85f }, 1.0f, 0.25f);
				};

				LatLon ca{ 0.0f, 0.0f }, cb{ 0.0f, 0.0f };
				float  wa = 0.0f, wb = 0.0f;
				for (const auto& c : A.Countries)
				{
					if (!c.HasLocation) continue;
					const glm::vec4 col =
						c.Camp == 1 ? glm::vec4{ 0.95f, 0.30f, 0.25f, 1.0f } :
						c.Camp == 2 ? glm::vec4{ 0.30f, 0.55f, 0.95f, 1.0f } :
						              glm::vec4{ 0.65f, 0.65f, 0.65f, 1.0f };
					heatAt(c.Location, c.Strength, col);
					if (c.Camp == 1)
					{
						ca.Latitude  += c.Location.Latitude  * c.Strength;
						ca.Longitude += c.Location.Longitude * c.Strength;
						wa += c.Strength;
					}
					else if (c.Camp == 2)
					{
						cb.Latitude  += c.Location.Latitude  * c.Strength;
						cb.Longitude += c.Location.Longitude * c.Strength;
						wb += c.Strength;
					}
				}
				if (wa > 0.001f && wb > 0.001f)
				{
					ca.Latitude /= wa; ca.Longitude /= wa;
					cb.Latitude /= wb; cb.Longitude /= wb;
					strokeArc(ca, cb, 48,
						glm::vec4{ 0.95f, 0.60f, 0.30f, 0.35f + 0.45f * flow });
				}
			}
			else if (!chainMode)
			{
				// HORIZONTAL: one great-circle arc per involved country.
				for (const auto& c : A.Countries)
				{
					if (!c.HasLocation || !A.HasEpicenter) continue;
					const float s = c.Strength;
					const glm::vec4 col{ 0.25f + 0.70f * s, 0.60f - 0.30f * s,
					                     0.65f - 0.40f * s, 0.30f + 0.55f * s * flow };
					strokeArc(A.Epicenter, c.Location, 40, col);
					ringAt(c.Location, 1.4f + 1.8f * s,
						glm::vec4{ col.r, col.g, col.b, 0.85f });
				}
			}
			else
			{
				// VERTICAL: the selected country's chain, oldest → newest → the
				// affair. Gold brightens along the chain so direction reads.
				const AnalysisCountry& c = A.Countries[m_AnalysisChainSel];

				// Context: keep the country's own arc faintly visible.
				if (c.HasLocation && A.HasEpicenter)
					strokeArc(A.Epicenter, c.Location, 40,
						glm::vec4{ 0.9f, 0.4f, 0.35f, 0.18f });

				LatLon prevLoc{ 0.0f, 0.0f };
				bool   hasPrev = false;
				const int n = (int)c.Chain.size();
				for (int k = 0; k < n; ++k)
				{
					const SearchHit& hit = c.Chain[k].Hit;
					if (!hit.HasCoords) continue;   // honest gap: unplaced node
					const LatLon loc{ hit.Lat, hit.Lon };
					const float t = n > 1 ? (float)k / (float)(n - 1) : 1.0f;
					const glm::vec4 col{ 0.85f + 0.10f * t, 0.70f - 0.25f * t,
					                     0.35f - 0.15f * t, 0.35f + 0.55f * t };
					if (hasPrev)
						strokeArc(prevLoc, loc, 32, col);
					ringAt(loc, 1.1f + 1.2f * t, col);
					prevLoc = loc;
					hasPrev = true;
				}
				// The chain arrives at the affair.
				if (hasPrev && A.HasEpicenter)
					strokeArc(prevLoc, A.Epicenter, 32,
						glm::vec4{ 0.95f, 0.40f, 0.30f, 0.45f + 0.45f * flow });
			}
		}

		// 5d. M127: two-sided evidence overlay — the user's chosen lens made
		//     visible. Side A ("left") gold, side B ("right") blue; ring size
		//     and alpha follow the evidence weight; each piece is tied to the
		//     affair's epicentre by a faint arc.
		if (m_ShowPerspViz && m_Persp.Ok)
		{
			const float pflow = 0.55f + 0.45f * std::sin(m_Time * 2.5f);
			auto pring = [&](const LatLon& where, float radius, const glm::vec4& col)
			{
				const glm::vec3 surface = GlobeView::ToSphere(where);
				if (!isFront(surface)) return;
				const glm::vec3 z = glm::normalize(camPos - surface);
				const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 c0 = surface + z * 0.5f;
				constexpr int seg = 20;
				for (int i = 0; i < seg; ++i)
				{
					const float t0 = (float)i       / seg * glm::two_pi<float>();
					const float t1 = (float)(i + 1) / seg * glm::two_pi<float>();
					// DrawLine's 2nd point is a non-const ref — mutable lvalues.
					glm::vec3 aa  = c0 + radius * (std::cos(t0) * x + std::sin(t0) * y);
					glm::vec3 bb2 = c0 + radius * (std::cos(t1) * x + std::sin(t1) * y);
					Hazel::Renderer2D::DrawLine(aa, bb2, col);
				}
			};

			for (const auto& e : m_Persp.Evidence)
			{
				if (!e.Hit.HasCoords) continue;   // honest gap: unplaced evidence
				const LatLon loc{ e.Hit.Lat, e.Hit.Lon };
				const glm::vec4 col = e.Side == 1
					? glm::vec4{ 0.95f, 0.78f, 0.30f, 0.40f + 0.50f * e.Weight }
					: glm::vec4{ 0.35f, 0.60f, 0.95f, 0.40f + 0.50f * e.Weight };
				pring(loc, 1.0f + 2.2f * e.Weight, col);
				if (m_Persp.HasEpicenter)
					strokeArc(m_Persp.Epicenter, loc, 32,
						glm::vec4{ col.r, col.g, col.b, 0.15f + 0.30f * e.Weight * pflow });
			}
			if (m_Persp.HasEpicenter)
			{
				const glm::vec4 hot{ 0.95f, 0.45f, 0.35f, 0.85f };
				pring(m_Persp.Epicenter, 2.2f + 0.8f * pflow, hot);
			}
		}

		// 5e. M130: the AI's own visualization — the marks and links the model
		//     requested through its globe tool, every coordinate resolved by
		//     the app (never by the model).
		if (m_ShowVizOverlay && (!m_VizMarks.empty() || !m_VizLinks.empty()))
		{
			const float vflow = 0.55f + 0.45f * std::sin(m_Time * 2.5f);
			static const glm::vec3 kVizCol[4] = {
				{ 0.95f, 0.78f, 0.30f },   // gold
				{ 0.35f, 0.60f, 0.95f },   // blue
				{ 0.95f, 0.35f, 0.30f },   // red
				{ 0.35f, 0.90f, 0.80f },   // teal
			};
			auto vring = [&](const LatLon& where, float radius, const glm::vec4& col)
			{
				const glm::vec3 surface = GlobeView::ToSphere(where);
				if (!isFront(surface)) return;
				const glm::vec3 z = glm::normalize(camPos - surface);
				const glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
				glm::vec3 x = glm::cross(worldUp, z);
				if (glm::length(x) < 1e-3f) x = glm::vec3(1.0f, 0.0f, 0.0f);
				x = glm::normalize(x);
				const glm::vec3 y = glm::cross(z, x);
				const glm::vec3 c0 = surface + z * 0.5f;
				constexpr int seg = 20;
				for (int i = 0; i < seg; ++i)
				{
					const float t0 = (float)i       / seg * glm::two_pi<float>();
					const float t1 = (float)(i + 1) / seg * glm::two_pi<float>();
					glm::vec3 aa  = c0 + radius * (std::cos(t0) * x + std::sin(t0) * y);
					glm::vec3 bb2 = c0 + radius * (std::cos(t1) * x + std::sin(t1) * y);
					Hazel::Renderer2D::DrawLine(aa, bb2, col);
				}
			};

			for (const auto& lk : m_VizLinks)
			{
				if (!lk.HasA || !lk.HasB) continue;
				const glm::vec3& c3 = kVizCol[lk.Color & 3];
				strokeArc(lk.A, lk.B, 40,
					glm::vec4{ c3.r, c3.g, c3.b, 0.30f + 0.35f * vflow });
			}
			for (const auto& m : m_VizMarks)
			{
				if (!m.HasLoc || m.Size <= 0.0f) continue;
				const glm::vec3& c3 = kVizCol[m.Color & 3];
				const float R0 = 1.2f + 2.5f * m.Size;
				vring(m.Loc, R0, glm::vec4{ c3.r, c3.g, c3.b, 0.85f });
				vring(m.Loc, R0 * (0.55f + 0.25f * vflow),
					glm::vec4{ c3.r, c3.g, c3.b, 0.35f });
			}
		}

		// 6. Last-click marker (M93) — a clean pulsing cyan ring + bright core
		//    dot at the clicked point, instead of the old flat red square.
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

				const float pulse = 0.5f + 0.5f * std::sin(m_Time * 4.5f);
				auto billboard = [&](float s) {
					glm::mat4 m(1.0f);
					m[0] = glm::vec4(x * s, 0.0f);
					m[1] = glm::vec4(y * s, 0.0f);
					m[2] = glm::vec4(z * s, 0.0f);
					m[3] = glm::vec4(pos,   1.0f);
					return m;
				};
				// Expanding, fading ring (radar ping).
				const float ringS = 2.6f + 2.4f * pulse;
				Hazel::Renderer2D::DrawCircle(billboard(ringS),
					glm::vec4{ 0.40f, 0.95f, 1.0f, 0.85f * (1.0f - pulse) }, 0.10f, 0.02f);
				// Steady thin ring + bright core dot.
				Hazel::Renderer2D::DrawCircle(billboard(2.4f),
					glm::vec4{ 0.55f, 0.97f, 1.0f, 0.9f }, 0.12f, 0.02f);
				Hazel::Renderer2D::DrawQuad(billboard(0.7f),
					glm::vec4{ 0.85f, 0.99f, 1.0f, 1.0f });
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

	// ---------------- M130: the AI's globe tool -------------------------
	// Tolerant JSON scanners (same defensive style as EventAnalysis's).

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

	// M130: kept as a thin wrapper so older call sites keep working — it
	// re-asks whatever question currently sits in the Simiducer's ask box.
	void HistoricalMapLayer::RunAiComparison()
	{
		RunBasketAsk(m_CmpAskBuf);
	}

	// M130: the basket is MATERIAL. The offline relation digest still gets
	// composed (instant, database-grounded) but it is CONTEXT now, not the
	// product: the AI answers the user's question about the materials — or,
	// with no question, synthesizes what they reveal together. The globe
	// tool lets it SHOW the answer too.
	//
	// M135: it is a CONVERSATION. Every exchange is kept in m_CmpChat and the
	// whole transcript goes back to the model, so follow-ups build on what
	// was already said — and every reply may redraw the globe. A basket
	// change starts a fresh thread (the materials ARE the subject).
	void HistoricalMapLayer::RunBasketAsk(const std::string& question)
	{
		if (m_Basket.size() < 2) return;

		// New materials → new conversation.
		{
			std::string sig;
			for (const auto& b : m_Basket) sig += b.Name + "\x1f";
			if (sig != m_CmpSig)
			{
				m_CmpSig = sig;
				m_CmpChat.clear();
			}
		}

		const std::string digest = ComposeComparisonAnalysis();
		if (!m_LlmAsk || !m_LlmAsk->Configured())
		{
			// Offline: the digest stands as the overview, and questions still
			// get an answer — the offline retrieval service (AIService) keeps
			// the dialogue alive without any key or network.
			m_ComparisonAnalysis = digest;
			if (!question.empty())
			{
				m_CmpChat.push_back({ true, question });
				const AIAnswer a = m_AIService.Ask(question);
				m_CmpChat.push_back({ false, (a.Ok && !a.Text.empty()) ? a.Text
					: std::string(T("(no local matches - configure AI in Settings for full dialogue)")) });
			}
			m_CmpAiState = FetchState::Idle;
			return;
		}

		// The user's turn enters the transcript; an empty question means
		// "open the conversation with an overview" and stays invisible —
		// NormalizeTurns() in the client supplies the synthetic opening.
		if (!question.empty())
			m_CmpChat.push_back({ true, question });

		m_CmpAiState = FetchState::Loading;
		const bool zh = (GetLanguage() == Language::Chinese);
		std::string sys =
			"The user collected MATERIALS (events, people, civilizations, "
			"places) in an interactive 3D-globe history app, and is DISCUSSING "
			"them with you across multiple turns. Answer their questions about "
			"these materials, grounded ONLY in the provided database digest "
			"and what was already established in the conversation. If no "
			"question is given, YOU decide the most insightful way to analyze "
			"them - choose whatever angle the materials themselves call for "
			"(causal, comparative, thematic, chronological, geopolitical...) "
			"and say why it matters. At most 220 words per reply. Concrete; "
			"no invented facts.";
		sys += zh ? " Reply in Simplified Chinese." : " Reply in English.";
		sys += VizToolPrompt();
		sys += "\n\nMaterials:\n";
		for (const auto& b : m_Basket)
			sys += "- " + b.Name + "\n";
		sys += "\nDatabase digest:\n" + digest;

		// The whole transcript goes to the model.
		std::vector<LlmChatTurn> turns;
		turns.reserve(m_CmpChat.size());
		for (const auto& msg : m_CmpChat)
			turns.push_back({ msg.FromUser, msg.Text });

		const uint64_t myToken = m_CmpToken.fetch_add(1, std::memory_order_relaxed) + 1;
		m_LlmAsk->ChatAsync(sys, std::move(turns),
			[this, digest, myToken](LlmResult r)
			{
				if (myToken != m_CmpToken.load(std::memory_order_relaxed))
					return;   // the conversation moved on without this reply

				if (r.Ok)
				{
					// M132: no preset mode - the AI's own analysis IS the
					// answer. M135: it lands in the transcript, and also in
					// m_ComparisonAnalysis (latest reply) for the Information
					// window mirror and the Notes save.
					std::string text = ApplyVizDirectives(std::move(r.Text));
					m_ComparisonAnalysis = text;
					m_CmpChat.push_back({ false, std::move(text) });
					m_CmpAiState = FetchState::Loaded;
				}
				else
				{
					m_ComparisonAnalysis = digest;   // fall back honestly
					m_CmpChat.push_back({ false, r.Error.empty()
						? std::string("AI request failed.") : r.Error });
					m_CmpAiState = FetchState::Failed;
				}
			});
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
		int  pendingClickWord = -1;    // word index of that click (M107)

		// M107: entity highlighting. Active only in the Reader body, and only
		// when an annotation index exists. Recognized entity phrases render in
		// their kind's colour; a click on one navigates to the entity instead
		// of searching the word.
		const bool entityMode = (std::strcmp(id, "rdbody") == 0) &&
		                        !m_ReaderEntityIndex.empty();
		int entLeft = 0;    // tokens remaining in the active entity span
		int entIdx  = -1;   // which entity that span belongs to
		std::unordered_map<int, int> entityWords;   // word index → entity index

		auto normTok = [](std::string w)
		{
			while (!w.empty() && (unsigned char)w.front() < 0x80 &&
			       std::ispunct((unsigned char)w.front()))
				w.erase(w.begin());
			while (!w.empty() && (unsigned char)w.back() < 0x80 &&
			       std::ispunct((unsigned char)w.back()))
				w.pop_back();
			for (char& ch : w)
				if ((unsigned char)ch < 0x80) ch = (char)std::tolower((unsigned char)ch);
			return w;
		};
		// Peek the next token after `pos` without rendering — same tokenizer
		// as the main loop. Returns the position AFTER the token, npos at end.
		auto peekTok = [&](size_t pos, std::string& outNorm) -> size_t
		{
			while (pos < text.size() && std::isspace((unsigned char)text[pos])) ++pos;
			if (pos >= text.size()) return std::string::npos;
			size_t q = pos;
			if ((unsigned char)text[pos] < 0x80)
			{
				while (q < text.size() && (unsigned char)text[q] < 0x80 &&
				       !std::isspace((unsigned char)text[q])) ++q;
			}
			else
			{
				const unsigned char c0 = (unsigned char)text[pos];
				const size_t len = (c0 >= 0xF0) ? 4 : (c0 >= 0xE0) ? 3 : 2;
				q = std::min(text.size(), pos + len);
			}
			outNorm = normTok(text.substr(pos, q - pos));
			return q;
		};
		auto entityColor = [](HitKind k) -> ImVec4
		{
			switch (k)
			{
				case HitKind::Person:  return ImVec4(0.85f, 0.65f, 1.00f, 1.0f);   // purple
				case HitKind::Country:
				case HitKind::Region:  return ImVec4(0.35f, 0.90f, 0.80f, 1.0f);   // teal
				case HitKind::Event:   return ImVec4(1.00f, 0.80f, 0.40f, 1.0f);   // gold
				case HitKind::Policy:  return ImVec4(0.95f, 0.60f, 0.30f, 1.0f);   // orange
				case HitKind::City:    return ImVec4(0.45f, 0.85f, 0.95f, 1.0f);   // cyan
				default:               return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
			}
		};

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

			// M107: does an entity phrase start at this word? Greedy: the
			// longest candidate wins ("United States trade war" over
			// "United States"). Lookahead peeks the source text; it never
			// renders, so layout is unaffected.
			if (entityMode && entLeft == 0)
			{
				const std::string norm = normTok(word);
				auto cand = m_ReaderEntityIndex.find(norm);
				if (cand != m_ReaderEntityIndex.end())
				{
					for (int ci : cand->second)
					{
						const auto& toks = m_ReaderEntities[ci].Tokens;
						bool ok = true;
						size_t pos = i;   // i already sits after the current token
						std::string nx;
						for (size_t t = 1; t < toks.size() && ok; ++t)
						{
							pos = peekTok(pos, nx);
							if (pos == std::string::npos || nx != toks[t]) ok = false;
						}
						if (ok)
						{
							entLeft = (int)toks.size();
							entIdx  = ci;
							break;
						}
					}
				}
			}
			const bool inEntity = entityMode && entLeft > 0 && entIdx >= 0;

			const float w = ImGui::CalcTextSize(word.c_str()).x;
			if (!lineStart && ImGui::GetCursorPosX() + w > rightEdge)
				ImGui::NewLine();

			if (inEntity)
				ImGui::PushStyleColor(ImGuiCol_Text,
					entityColor(m_ReaderEntities[entIdx].Hit.Kind));
			ImGui::TextUnformatted(word.c_str());
			if (inEntity)
			{
				ImGui::PopStyleColor();
				entityWords[wordIdx] = entIdx;
				--entLeft;
			}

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
				if (!phrase.empty())
				{
					pendingWord      = phrase;
					pendingClickWord = lo;   // M107: entity click check below
				}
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
		// M107: a plain click on a recognized entity phrase navigates to that
		// entity (globe + info window) instead of searching the word.
		int entityNav = -1;
		if (pendingClickWord >= 0)
		{
			auto it = entityWords.find(pendingClickWord);
			if (it != entityWords.end()) entityNav = it->second;
		}

		std::string toSearch;
		if (pendingConfirm)
		{
			toSearch = m_LinkSelPhrase;
			m_LinkSelHasSelection = false;
			m_LinkSelId.clear();
			m_LinkSelAnchor = m_LinkSelEnd = -1;
			entityNav = -1;   // an explicit phrase confirm always searches
		}
		if (entityNav >= 0 && entityNav < (int)m_ReaderEntities.size())
			NavigateToHit(m_ReaderEntities[entityNav].Hit);
		else
		{
			if (!pendingWord.empty())
				toSearch = pendingWord;
			if (!toSearch.empty())
				OpenReader(toSearch);
		}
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
		sys += VizToolPrompt();   // M130: the model may draw on the globe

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
					// M130: execute + strip any [[VIZ]] globe directives.
					m_AskAIAnswer.Text  = ApplyVizDirectives(std::move(r.Text));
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

	// M117: snapshot whatever the Information window currently shows, in the
	// same priority order the window itself uses (analysis > person > civ >
	// web hit > event > country > city).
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
