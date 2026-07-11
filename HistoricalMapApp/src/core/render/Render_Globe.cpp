// Render_Globe.cpp — 球体/标签/时间轴渲染,从 HistoricalMapLayer.cpp 搬出(解耦 阶段一)。
// 仍是 HistoricalMapLayer:: 方法;ColorForCiv/HSVtoRGB 已抽到 Palette.h。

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
				// M143: organizations read as a warm-amber hollow ring so they
				// stand apart from the purple individual dots at a glance.
				if (pr.Kind == PersonKind::Organization)
					Hazel::Renderer2D::DrawCircle(pm(1.05f),
						glm::vec4{ 1.0f, 0.78f, 0.40f, 0.95f }, 0.16f, 0.04f);
				else
					Hazel::Renderer2D::DrawCircle(pm(0.85f),
						glm::vec4{ 0.90f, 0.70f, 1.0f, 0.95f }, 1.0f, 0.12f);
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

			// M141: the extracted PEOPLE and RELATED elements, classified by
			// kind and landed on the globe — a small ring per grounded entity,
			// tied to the affair by a faint thread, coloured by its category so
			// the four kinds read at a glance. Arcs view only, so the camps and
			// chain views stay legible.
			if (!chainMode && !topicChainMode && m_AnalysisViewMode == 0)
			{
				auto hueForKind = [](HitKind k) -> glm::vec3
				{
					switch (k)
					{
						case HitKind::Person:
						case HitKind::Organization: return glm::vec3(0.98f, 0.78f, 0.35f); // people — amber
						case HitKind::City:         return glm::vec3(0.55f, 0.85f, 0.45f); // city — green
						case HitKind::Country:
						case HitKind::Region:       return glm::vec3(0.45f, 0.65f, 0.95f); // civilization/polity — blue
						case HitKind::Event:
						case HitKind::Policy:       return glm::vec3(0.40f, 0.82f, 0.78f); // event/policy — teal
						default:                    return glm::vec3(0.72f, 0.72f, 0.74f); // unclassified — grey
					}
				};
				auto pinHits = [&](const std::vector<SearchHit>& hits)
				{
					for (const auto& h : hits)
					{
						if (!h.HasCoords) continue;   // honest gap: unplaced entity
						const LatLon loc{ h.Lat, h.Lon };
						const glm::vec3 hue = hueForKind(h.Kind);
						ringAt(loc, 0.9f, glm::vec4{ hue.r, hue.g, hue.b, 0.90f });
						if (A.HasEpicenter)
							strokeArc(A.Epicenter, loc, 28,
								glm::vec4{ hue.r, hue.g, hue.b, 0.10f + 0.10f * flow });
					}
				};
				pinHits(A.People);
				pinHits(A.Related);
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

		// M142: ambient relations of the current selection — category-coloured
		// spokes to same-era neighbours (horizontal) and a gold chain
		// connected through time (vertical). Built by RefreshElementRelations;
		// toggled per selection in the Information window.
		if (m_ShowRelViz && m_RelFocusHasLoc &&
		    (!m_RelHorizontal.empty() || !m_RelBefore.empty() || !m_RelAfter.empty()))
		{
			static const glm::vec3 kCatCol3[5] = {
				{ 0.95f, 0.78f, 0.30f },   // civilization — gold
				{ 0.35f, 0.90f, 0.80f },   // city — teal
				{ 0.35f, 0.60f, 0.95f },   // person — blue
				{ 0.95f, 0.55f, 0.25f },   // event — amber
				{ 0.70f, 0.70f, 0.70f },
			};
			for (const auto& e : m_RelHorizontal)
			{
				if (!e.HasLoc) continue;
				const glm::vec3& c3 = kCatCol3[(int)e.Cat % 5];
				strokeArc(m_RelFocusLoc, e.Loc, 32,
					glm::vec4{ c3.r, c3.g, c3.b, 0.18f + 0.30f * glm::clamp(e.Weight, 0.0f, 1.0f) });
			}
			const glm::vec4 chainCol{ 0.95f, 0.78f, 0.30f, 0.55f };
			LatLon prev = m_RelFocusLoc;
			for (auto it = m_RelBefore.rbegin(); it != m_RelBefore.rend(); ++it)
			{
				if (!it->HasLoc) continue;
				strokeArc(it->Loc, prev, 32, chainCol);
				prev = it->Loc;
			}
			prev = m_RelFocusLoc;
			for (const auto& e : m_RelAfter)
			{
				if (!e.HasLoc) continue;
				strokeArc(prev, e.Loc, 32, chainCol);
				prev = e.Loc;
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

} // namespace HistoricalMap
