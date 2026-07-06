#include "LoadingScreen.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <string>

namespace HistoricalMap {

	static const float kPI = 3.14159265358979f;

	// Design palette (from the Loading Screen .dc.html).
	static ImU32 Col(int r, int g, int b, float a)
	{
		return IM_COL32(r, g, b, (int)(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f));
	}

	// Centered text at (cx, y) in the given size.
	static void CenteredText(ImDrawList* dl, ImFont* font, float size,
	                         float cx, float y, ImU32 col, const char* text)
	{
		const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
		dl->AddText(font, size, ImVec2(cx - ts.x * 0.5f, y), col, text);
	}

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
		ImGui::PushStyleColor(ImGuiCol_WindowBg, Col(0xcd, 0xb8, 0x85, alpha));

		ImGui::Begin("##chronicle_loading", nullptr, flags);

		ImDrawList* dl = ImGui::GetWindowDrawList();
		ImFont* font  = ImGui::GetFont();

		const float x0 = vp->Pos.x, y0 = vp->Pos.y;
		const float W = vp->Size.x, H = vp->Size.y;
		const float S = std::min(W, H);

		// --- Ground: vertical parchment gradient (approximates the radial). ---
		dl->AddRectFilledMultiColor(
			ImVec2(x0, y0), ImVec2(x0 + W, y0 + H),
			Col(0xdd, 0xc9, 0x9e, alpha), Col(0xdd, 0xc9, 0x9e, alpha),
			Col(0x8c, 0x70, 0x43, alpha), Col(0x8c, 0x70, 0x43, alpha));

		// Soft vignette: translucent dark bands hugging each edge.
		const ImU32 vig = Col(0x3a, 0x26, 0x12, alpha * 0.55f);
		const ImU32 vig0 = Col(0x3a, 0x26, 0x12, 0.0f);
		const float vb = S * 0.22f;
		dl->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(x0 + W, y0 + vb), vig, vig, vig0, vig0);
		dl->AddRectFilledMultiColor(ImVec2(x0, y0 + H - vb), ImVec2(x0 + W, y0 + H), vig0, vig0, vig, vig);
		dl->AddRectFilledMultiColor(ImVec2(x0, y0), ImVec2(x0 + vb, y0 + H), vig, vig0, vig0, vig);
		dl->AddRectFilledMultiColor(ImVec2(x0 + W - vb, y0), ImVec2(x0 + W, y0 + H), vig0, vig, vig, vig0);

		// Palette shorthands.
		const ImU32 INK      = Col(0x2f, 0x24, 0x16, alpha);
		const ImU32 INK_SOFT = Col(0x3d, 0x2c, 0x17, alpha);
		const ImU32 INK_FAINT= Col(0x2f, 0x24, 0x16, alpha * 0.5f);
		const ImU32 ACCENT   = Col(0x94, 0x40, 0x1d, alpha);
		const ImU32 SPIKE_LT = Col(0xd3, 0xbd, 0x8e, alpha);
		const ImU32 PARCH_LT = Col(0xef, 0xe6, 0xcf, alpha * 0.35f);
		const ImU32 MUTE     = Col(0x5c, 0x45, 0x22, alpha);

		// --- Compass geometry ---
		const float R = std::clamp(S * 0.155f, 84.0f, 190.0f);
		const float cx = x0 + W * 0.5f;
		const float floatOff = std::sin(t * (2.0f * kPI / 6.5f)) * (R * 0.03f);
		const float cy = y0 + H * 0.40f + floatOff;
		const ImVec2 C(cx, cy);

		// Outer decorative rings.
		dl->AddCircle(C, R * 1.30f, INK_FAINT, 96, R * 0.010f);
		dl->AddCircle(C, R * 1.24f, INK, 96, R * 0.018f);
		dl->AddCircleFilled(C, R * 1.00f, PARCH_LT, 96);
		dl->AddCircle(C, R * 1.00f, INK_FAINT, 96, R * 0.010f);

		// Rotating tick ring (slow, clockwise).
		{
			const float base = t * (360.0f / 80.0f);
			const float rr = R * 1.15f, tl = R * 0.05f;
			for (int i = 0; i < 72; ++i)
			{
				const float a = (i * 5.0f + base) * kPI / 180.0f;
				const ImVec2 d(std::sin(a), -std::cos(a));
				dl->AddLine(ImVec2(cx + d.x * rr, cy + d.y * rr),
				            ImVec2(cx + d.x * (rr + tl), cy + d.y * (rr + tl)),
				            INK_FAINT, R * 0.012f);
			}
		}
		// Counter-rotating fine accent ring.
		{
			const float base = -t * (360.0f / 60.0f);
			const float rr = R * 1.05f;
			const ImU32 acc = Col(0x94, 0x40, 0x1d, alpha * 0.5f);
			for (int i = 0; i < 36; ++i)
			{
				const float a = (i * 10.0f + base) * kPI / 180.0f;
				const ImVec2 d(std::sin(a), -std::cos(a));
				dl->AddLine(ImVec2(cx + d.x * rr, cy + d.y * rr),
				            ImVec2(cx + d.x * (rr + R * 0.02f), cy + d.y * (rr + R * 0.02f)),
				            acc, R * 0.018f);
			}
		}

		// Eight-point star: two-tone spikes split along their centerline.
		auto spike = [&](float angDeg, float len, float halfW, ImU32 lightCol, ImU32 darkCol)
		{
			const float a = angDeg * kPI / 180.0f;   // 0 = north (up)
			const ImVec2 dir(std::sin(a), -std::cos(a));
			const ImVec2 perp(std::cos(a), std::sin(a));
			const ImVec2 tip(cx + dir.x * len, cy + dir.y * len);
			const ImVec2 bL(cx + perp.x * halfW, cy + perp.y * halfW);
			const ImVec2 bR(cx - perp.x * halfW, cy - perp.y * halfW);
			dl->AddTriangleFilled(C, tip, bL, lightCol);
			dl->AddTriangleFilled(C, tip, bR, darkCol);
		};
		// Ordinal (shorter), then cardinal (longer) so cardinals sit on top.
		for (float a : { 45.0f, 135.0f, 225.0f, 315.0f }) spike(a, R * 0.70f, R * 0.085f, SPIKE_LT, INK);
		for (float a : { 90.0f, 180.0f, 270.0f })          spike(a, R * 1.02f, R * 0.10f,  SPIKE_LT, INK);
		spike(0.0f, R * 1.02f, R * 0.10f, SPIKE_LT, INK);   // north (kept just under the needle)

		// Magnetic needle (sways), red north / dark south.
		{
			const float sway = std::sin(t * (2.0f * kPI / 4.5f)) * (14.0f * kPI / 180.0f);
			const ImVec2 nd(std::sin(sway), -std::cos(sway));
			const ImVec2 perp(std::cos(sway), std::sin(sway));
			const float nlen = R * 1.12f, half = R * 0.032f;
			const ImVec2 nTip(cx + nd.x * nlen, cy + nd.y * nlen);
			const ImVec2 sTip(cx - nd.x * nlen, cy - nd.y * nlen);
			const ImVec2 bL(cx + perp.x * half, cy + perp.y * half);
			const ImVec2 bR(cx - perp.x * half, cy - perp.y * half);
			dl->AddTriangleFilled(nTip, bL, bR, ACCENT);
			dl->AddTriangleFilled(sTip, bL, bR, Col(0x4a, 0x41, 0x33, alpha));
		}

		// Hub.
		dl->AddCircleFilled(C, R * 0.055f, INK, 24);
		dl->AddCircleFilled(C, R * 0.026f, SPIKE_LT, 16);

		// Cardinal letters.
		{
			const float fs = R * 0.17f;
			CenteredText(dl, font, fs, cx,            cy - R * 1.34f - fs * 0.5f, INK, "N");
			CenteredText(dl, font, fs, cx + R * 1.34f, cy - fs * 0.5f,            INK, "E");
			CenteredText(dl, font, fs, cx,            cy + R * 1.34f - fs * 0.5f, INK, "S");
			CenteredText(dl, font, fs, cx - R * 1.34f, cy - fs * 0.5f,            INK, "W");
		}

		// --- Title + tagline ---
		float y = y0 + H * 0.40f + R * 1.55f + S * 0.03f;
		{
			// Wide letter-spacing feel: space out the glyphs.
			std::string spaced;
			for (size_t i = 0; i < appName.size(); ++i)
			{
				spaced += appName[i];
				if (i + 1 < appName.size()) spaced += ' ';
			}
			const float fs = std::clamp(S * 0.052f, 26.0f, 46.0f);
			CenteredText(dl, font, fs, cx, y, Col(0x2a, 0x1f, 0x11, alpha), spaced.c_str());
			y += fs + S * 0.018f;

			const float tfs = std::clamp(S * 0.023f, 14.0f, 18.0f);
			const ImVec2 ts = font->CalcTextSizeA(tfs, FLT_MAX, 0.0f, tagline.c_str());
			CenteredText(dl, font, tfs, cx, y, MUTE, tagline.c_str());
			const float lineY = y + tfs * 0.5f;
			const float gap = ts.x * 0.5f + S * 0.02f;
			dl->AddLine(ImVec2(cx - gap - S * 0.04f, lineY), ImVec2(cx - gap, lineY), MUTE, 1.0f);
			dl->AddLine(ImVec2(cx + gap, lineY), ImVec2(cx + gap + S * 0.04f, lineY), MUTE, 1.0f);
			y += tfs + S * 0.045f;
		}

		// --- Progress bar ---
		{
			const float bw = std::min(W * 0.6f, 360.0f);
			const float bx = cx - bw * 0.5f;
			const float by = y;

			// Tick scale + baseline.
			for (float px = 0.0f; px <= bw; px += 12.0f)
				dl->AddLine(ImVec2(bx + px, by + 6.0f), ImVec2(bx + px, by + 12.0f), INK_FAINT, 1.0f);
			dl->AddLine(ImVec2(bx, by), ImVec2(bx + bw, by), Col(0x3a, 0x2e, 0x21, alpha * 0.5f), 2.0f);

			// Fill + glow.
			const float fx = bx + bw * progress;
			dl->AddLine(ImVec2(bx, by), ImVec2(fx, by), Col(0x94, 0x40, 0x1d, alpha * 0.35f), 6.0f);
			dl->AddLine(ImVec2(bx, by), ImVec2(fx, by), ACCENT, 3.0f);

			// Diamond marker at the fill end.
			const float m = 7.0f;
			dl->AddQuadFilled(ImVec2(fx, by - m), ImVec2(fx + m, by),
			                  ImVec2(fx, by + m), ImVec2(fx - m, by), ACCENT);
			dl->AddQuad(ImVec2(fx, by - m), ImVec2(fx + m, by),
			            ImVec2(fx, by + m), ImVec2(fx - m, by), INK, 1.6f);

			// Phrase (left) + percent (right).
			const char* phrase =
				progress >= 1.0f  ? "The atlas is ready"       :
				progress >= 0.78f ? "Aging the parchment"      :
				progress >= 0.52f ? "Naming the territories"   :
				progress >= 0.26f ? "Plotting the trade routes":
				                    "Charting the coastlines";
			const float pfs = std::clamp(S * 0.021f, 13.0f, 17.0f);
			// trailing animated dots
			const int nd = 1 + ((int)(t * 2.0f) % 3);
			std::string ph = phrase;
			for (int i = 0; i < nd; ++i) ph += '.';
			dl->AddText(font, pfs, ImVec2(bx, by + 16.0f), Col(0x4f, 0x3c, 0x22, alpha), ph.c_str());

			char pct[16];
			std::snprintf(pct, sizeof(pct), "%d%%", (int)(progress * 100.0f + 0.5f));
			const ImVec2 psz = font->CalcTextSizeA(pfs + 2.0f, FLT_MAX, 0.0f, pct);
			dl->AddText(font, pfs + 2.0f, ImVec2(bx + bw - psz.x, by + 14.0f), ACCENT, pct);
		}

		ImGui::End();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(3);
	}

} // namespace HistoricalMap
