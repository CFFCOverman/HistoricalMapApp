#include "LoadingScreen.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>

namespace HistoricalMap {

	static const float kPI = 3.14159265358979f;

	static ImU32 Col(int r, int g, int b, float a)
	{
		return IM_COL32(r, g, b, (int)(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
	}

	static void CenteredText(ImDrawList* dl, ImFont* font, float size,
	                         float cx, float y, ImU32 col, const char* text)
	{
		const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
		dl->AddText(font, size, ImVec2(cx - ts.x * 0.5f, y), col, text);
	}

	// Teal-on-dark "navigation console" splash (rebuilt from the new
	// Initialization Screen / App Avatar designs: dark radial ground, a glowing
	// teal compass ring with an orbiting satellite, the faceted nav-arrow mark,
	// a wide-spaced title, and a teal progress rail).
	void DrawLoadingScreen(float t, float progress, float alpha,
	                       const std::string& appName, const std::string& tagline)
	{
		progress = std::clamp(progress, 0.0f, 1.0f);
		alpha    = std::clamp(alpha, 0.0f, 1.0f);

		const ImGuiViewport* vp = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(vp->Pos);
		ImGui::SetNextWindowSize(vp->Size);

		const ImGuiWindowFlags flags =
			ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
			ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
			ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoCollapse |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
			ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoDecoration;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
		ImGui::PushStyleColor(ImGuiCol_WindowBg, Col(0x05, 0x08, 0x0c, alpha));

		ImGui::Begin("##chronicle_loading", nullptr, flags);

		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImFont* font  = ImGui::GetFont();

		const float x0 = vp->Pos.x, y0 = vp->Pos.y;
		const float W = vp->Size.x, H = vp->Size.y;
		const float S = std::min(W, H);

		// --- Palette (teal on near-black) ---
		auto TEAL   = [&](float a){ return Col(0x3e, 0xe6, 0xd0, a * alpha); };
		auto TEAL_L = [&](float a){ return Col(0x8f, 0xf5, 0xe6, a * alpha); };
		auto TEAL_D = [&](float a){ return Col(0x1f, 0x8f, 0x86, a * alpha); };
		auto TEXT   = [&](float a){ return Col(0x7f, 0xb8, 0xc0, a * alpha); };
		auto WHITE  = [&](float a){ return Col(0xea, 0xf6, 0xf5, a * alpha); };

		const float cx = x0 + W * 0.5f;
		const float cy = y0 + H * 0.40f;

		// --- Ground: dark vertical gradient + soft central teal glow ---------
		dl->AddRectFilledMultiColor(
			ImVec2(x0, y0), ImVec2(x0 + W, y0 + H),
			Col(0x0e, 0x1a, 0x24, alpha), Col(0x0e, 0x1a, 0x24, alpha),
			Col(0x03, 0x05, 0x07, alpha), Col(0x03, 0x05, 0x07, alpha));
		for (int i = 8; i >= 1; --i)   // cheap radial glow behind the compass
			dl->AddCircleFilled(ImVec2(cx, cy), S * 0.06f * i,
				Col(0x12, 0x2a, 0x33, alpha * 0.05f), 64);

		// Faint tech grid, fading toward the edges (drawn subtle).
		{
			const float step = S * 0.055f;
			const ImU32 g = TEAL(0.04f);
			for (float x = x0; x <= x0 + W; x += step)
				dl->AddLine(ImVec2(x, y0), ImVec2(x, y0 + H), g, 1.0f);
			for (float y = y0; y <= y0 + H; y += step)
				dl->AddLine(ImVec2(x0, y), ImVec2(x0 + W, y), g, 1.0f);
		}

		// --- Compass geometry ---
		const float R = std::clamp(S * 0.16f, 90.0f, 200.0f);
		const ImVec2 C(cx, cy);
		auto onRing = [&](float ang, float rad){
			return ImVec2(cx + std::sin(ang) * rad, cy - std::cos(ang) * rad);
		};

		// Outer glow + ring.
		dl->AddCircle(C, R * 1.02f, TEAL(0.10f), 96, R * 0.10f);
		dl->AddCircle(C, R,          TEAL(0.55f), 96, R * 0.020f);
		dl->AddCircle(C, R * 0.985f, TEAL(0.18f), 96, R * 0.010f);

		// Rotating tech ticks around the ring.
		{
			const float base = t * (2.0f * kPI / 22.0f);
			for (int i = 0; i < 60; ++i)
			{
				const float a = base + i * (2.0f * kPI / 60.0f);
				const bool major = (i % 5 == 0);
				const float r0 = R * 1.03f, r1 = R * (major ? 1.10f : 1.065f);
				dl->AddLine(onRing(a, r0), onRing(a, r1),
					TEAL(major ? 0.5f : 0.22f), major ? R * 0.014f : R * 0.008f);
			}
		}

		// Four cardinal dots on the ring.
		for (float a : { 0.0f, 90.0f, 180.0f, 270.0f })
		{
			const ImVec2 p = onRing(a * kPI / 180.0f, R);
			dl->AddCircleFilled(p, R * 0.045f, TEAL(0.9f), 20);
			dl->AddCircleFilled(p, R * 0.020f, WHITE(0.9f), 12);
		}

		// Orbiting satellite (a bright dot circling the ring, with a soft halo).
		{
			const float a = t * (2.0f * kPI / 7.0f);
			const ImVec2 p = onRing(a, R);
			dl->AddCircleFilled(p, R * 0.075f, TEAL(0.28f), 20);
			dl->AddCircleFilled(p, R * 0.038f, TEAL_L(1.0f), 16);
		}

		// Inner ring.
		dl->AddCircle(C, R * 0.30f, TEAL(0.7f), 48, R * 0.018f);

		// Faceted navigation mark (the app avatar), pointing up, in the hub.
		{
			const float sc = R / 216.0f;   // maps the 400-space arrow to radius R
			auto M = [&](float px, float py){ return ImVec2(cx + (px - 200.0f) * sc,
			                                                 cy + (py - 192.0f) * sc); };
			const ImVec2 A  = M(200, 84);    // apex (top)
			const ImVec2 N  = M(200, 258);   // inner notch
			const ImVec2 bL = M(112, 300);   // base left
			const ImVec2 bR = M(288, 300);   // base right
			dl->AddTriangleFilled(A, N, bL, TEAL_D(1.0f));   // left face (dark)
			dl->AddTriangleFilled(A, N, bR, TEAL_L(1.0f));   // right face (light)
			dl->AddTriangle(A, bL, bR, TEAL(0.9f), R * 0.016f);
			dl->AddCircleFilled(M(200, 300), R * 0.028f, WHITE(1.0f), 16);
		}

		// --- Title + tagline ---
		float y = cy + R * 1.35f + S * 0.03f;
		{
			std::string spaced;
			for (size_t i = 0; i < appName.size(); ++i)
			{
				spaced += appName[i];
				if (i + 1 < appName.size()) spaced += ' ';
			}
			const float fs = std::clamp(S * 0.050f, 26.0f, 46.0f);
			// Teal glow under the title, then the bright glyphs.
			CenteredText(dl, font, fs, cx + 0.0f, y + 1.5f, TEAL(0.35f), spaced.c_str());
			CenteredText(dl, font, fs, cx, y, WHITE(1.0f), spaced.c_str());
			y += fs + S * 0.020f;

			const float tfs = std::clamp(S * 0.023f, 14.0f, 18.0f);
			const ImVec2 ts = font->CalcTextSizeA(tfs, FLT_MAX, 0.0f, tagline.c_str());
			CenteredText(dl, font, tfs, cx, y, TEXT(0.9f), tagline.c_str());
			const float lineY = y + tfs * 0.5f;
			const float gap = ts.x * 0.5f + S * 0.02f;
			dl->AddLine(ImVec2(cx - gap - S * 0.04f, lineY), ImVec2(cx - gap, lineY), TEAL(0.5f), 1.0f);
			dl->AddLine(ImVec2(cx + gap, lineY), ImVec2(cx + gap + S * 0.04f, lineY), TEAL(0.5f), 1.0f);
			y += tfs + S * 0.05f;
		}

		// --- Progress rail ---
		{
			const float bw = std::min(W * 0.6f, 380.0f);
			const float bx = cx - bw * 0.5f;
			const float by = y;

			// Track + fine ticks.
			dl->AddLine(ImVec2(bx, by), ImVec2(bx + bw, by), TEAL(0.16f), 3.0f);
			for (float px = 0.0f; px <= bw; px += 14.0f)
				dl->AddLine(ImVec2(bx + px, by + 6.0f), ImVec2(bx + px, by + 11.0f), TEAL(0.14f), 1.0f);

			// Fill + glow.
			const float fx = bx + bw * progress;
			dl->AddLine(ImVec2(bx, by), ImVec2(fx, by), TEAL(0.30f), 7.0f);
			dl->AddLine(ImVec2(bx, by), ImVec2(fx, by), TEAL(1.0f), 3.0f);

			// Glowing head marker.
			dl->AddCircleFilled(ImVec2(fx, by), 7.0f, TEAL(0.30f), 16);
			dl->AddCircleFilled(ImVec2(fx, by), 3.5f, TEAL_L(1.0f), 12);

			// Phrase (left) + percent (right).
			const char* phrase =
				progress >= 1.0f  ? "The atlas is ready"        :
				progress >= 0.78f ? "Calibrating the compass"   :
				progress >= 0.52f ? "Naming the territories"    :
				progress >= 0.26f ? "Plotting the trade routes" :
				                    "Charting the coastlines";
			const float pfs = std::clamp(S * 0.021f, 13.0f, 17.0f);
			const int dots = 1 + ((int)(t * 2.0f) % 3);
			std::string ph = phrase;
			for (int i = 0; i < dots; ++i) ph += '.';
			dl->AddText(font, pfs, ImVec2(bx, by + 16.0f), TEXT(0.85f), ph.c_str());

			char pct[16];
			std::snprintf(pct, sizeof(pct), "%d%%", (int)(progress * 100.0f + 0.5f));
			const ImVec2 psz = font->CalcTextSizeA(pfs + 2.0f, FLT_MAX, 0.0f, pct);
			dl->AddText(font, pfs + 2.0f, ImVec2(bx + bw - psz.x, by + 14.0f), TEAL_L(1.0f), pct);
		}

		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(3);
	}

} // namespace HistoricalMap
