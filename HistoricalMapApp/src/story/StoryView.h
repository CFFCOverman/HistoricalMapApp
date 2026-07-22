#pragma once
// StoryView — presentation for the story playback module.
//
// DECOUPLED: a single static Draw() the host calls once per frame. It flies
// the camera to the current beat and draws a fading callout bubble on the
// globe. Depends only on StoryPlayer, OrbitCamera, GlobeView, and ImGui — it
// never reaches back into app state. Swap this out to restyle playback.
#include <string>
#include <cstdio>
#include "StoryPlayer.h"
#include "../world/OrbitCamera.h"
#include "../world/GlobeView.h"

#include <imgui.h>
#include <glm/glm.hpp>

namespace HistoricalMap {
namespace story {

	class StoryView
	{
	public:
		// Once per frame. No-op when there is nothing to show.
		static void Draw(StoryPlayer& player, OrbitCamera& cam, float screenW, float screenH)
		{
			const StoryBeat* cur = player.Current();
			if (!cur) return;

			// --- Camera fly-to (engine eases toward the target itself) -------
			cam.SetTargetYaw(cur->Loc.Longitude);
			cam.SetTargetPitch(glm::clamp(cur->Loc.Latitude, -75.0f, 75.0f));
			cam.SetTargetDistance(150.0f);

			const float      R2     = GlobeView::kRadius * GlobeView::kRadius;
			const glm::vec3  camPos = cam.GetPosition();
			const glm::mat4& vp     = cam.GetViewProjection();

			ImDrawList* dl = ImGui::GetForegroundDrawList();

			// Previous beat fades out as the current one fades in.
			const float t = player.BeatProgress();     // 0..1 into current beat
			if (const StoryBeat* prev = player.Prior())
				DrawBubble(dl, *prev, camPos, vp, R2, screenW, screenH, 1.0f - t, false);

			const float inAlpha = t < 0.15f ? (t / 0.15f) : 1.0f;   // quick fade-in
			DrawBubble(dl, *cur, camPos, vp, R2, screenW, screenH, inAlpha, true);
		}

	private:
		static bool Project(const LatLon& loc, const glm::vec3& camPos, const glm::mat4& vp,
		                    float R2, float w, float h, ImVec2& out)
		{
			const glm::vec3 sp = GlobeView::ToSphere(loc);
			if (glm::dot(sp, camPos) <= R2) return false;          // far hemisphere
			const glm::vec4 clip = vp * glm::vec4(sp * 1.02f, 1.0f);
			if (clip.w <= 1e-4f) return false;
			const float ndcX = clip.x / clip.w, ndcY = clip.y / clip.w;
			out.x = (ndcX * 0.5f + 0.5f) * w;
			out.y = (1.0f - (ndcY * 0.5f + 0.5f)) * h;
			return true;
		}

		static int Ai(float alpha, float scale = 1.0f)
		{
			float a = alpha * scale;
			a = a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
			return (int)(255.0f * a);
		}

		static void DrawBubble(ImDrawList* dl, const StoryBeat& b, const glm::vec3& camPos,
		                       const glm::mat4& vp, float R2, float w, float h,
		                       float alpha, bool primary)
		{
			if (alpha <= 0.01f) return;
			ImVec2 anchor;
			if (!Project(b.Loc, camPos, vp, R2, w, h, anchor)) return;

			const int A = Ai(alpha);

			// Marker at the location.
			dl->AddCircleFilled(anchor, primary ? 5.0f : 3.5f, IM_COL32(255, 210, 90, A));
			dl->AddCircle(anchor, primary ? 8.0f : 5.0f, IM_COL32(255, 210, 90, Ai(alpha, 0.5f)), 0, 2.0f);

			// Headline + optional year.
			std::string head = b.Title;
			if (b.Year != 0)
			{
				char yb[32];
				if (b.Year < 0) std::snprintf(yb, sizeof(yb), "  (%d BCE)", -b.Year);
				else            std::snprintf(yb, sizeof(yb), "  (%d)", b.Year);
				head += yb;
			}

			const float  wrap   = 260.0f;
			const ImVec2 pad(8.0f, 6.0f);
			const ImVec2 headSz = ImGui::CalcTextSize(head.c_str());
			const ImVec2 bodySz = ImGui::CalcTextSize(b.Text.c_str(), nullptr, false, wrap);

			const float boxW = (headSz.x > bodySz.x ? headSz.x : bodySz.x) + pad.x * 2.0f;
			const float boxH = headSz.y + 4.0f + bodySz.y + pad.y * 2.0f;

			// Callout box up-and-right of the marker.
			const ImVec2 bmax(anchor.x + 14.0f + boxW, anchor.y - 14.0f);
			const ImVec2 bmin(anchor.x + 14.0f,        bmax.y - boxH);

			dl->AddLine(anchor, ImVec2(bmin.x, bmax.y), IM_COL32(255, 210, 90, Ai(alpha, 0.6f)), 1.5f);
			dl->AddRectFilled(bmin, bmax, IM_COL32(18, 24, 32, Ai(alpha, 0.92f)), 6.0f);
			dl->AddRect(bmin, bmax, IM_COL32(255, 210, 90, Ai(alpha, 0.8f)), 6.0f, 0, 1.5f);

			const ImVec2 tp(bmin.x + pad.x, bmin.y + pad.y);
			dl->AddText(tp, IM_COL32(255, 225, 150, A), head.c_str());
			dl->AddText(nullptr, 0.0f, ImVec2(tp.x, tp.y + headSz.y + 4.0f),
				IM_COL32(220, 228, 240, A), b.Text.c_str(), nullptr, wrap);
		}
	};

} // namespace story
} // namespace HistoricalMap
