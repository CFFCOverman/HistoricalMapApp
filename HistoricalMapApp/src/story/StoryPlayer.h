#pragma once
// StoryPlayer — headless playback state machine over a Story.
//
// DECOUPLED: owns a Story, tracks the current beat + a dwell clock. Knows
// nothing about rendering, the camera, or the app. The host calls Update(dt)
// each frame and reads Current()/BeatProgress() to drive the view.
#include <utility>   // std::move
#include "Story.h"

namespace HistoricalMap {
namespace story {

	class StoryPlayer
	{
	public:
		void Load(Story s)
		{
			m_Story   = std::move(s);
			m_Index   = 0;
			m_Elapsed = 0.0f;
			m_Playing = false;
		}

		void Clear()
		{
			m_Story = Story{};
			m_Index = 0;
			m_Elapsed = 0.0f;
			m_Playing = false;
		}

		bool HasStory() const { return !m_Story.Empty(); }

		// --- transport -------------------------------------------------------
		void Play()   { if (HasStory()) m_Playing = true; }
		void Pause()  { m_Playing = false; }
		void Toggle() { m_Playing = HasStory() && !m_Playing; }
		bool Playing() const { return m_Playing; }

		void Next()
		{
			if (!HasStory()) return;
			if (m_Index + 1 < (int)m_Story.Size()) m_Index++;
			m_Elapsed = 0.0f;
		}
		void Prev()
		{
			if (!HasStory()) return;
			if (m_Index > 0) m_Index--;
			m_Elapsed = 0.0f;
		}
		void Restart() { m_Index = 0; m_Elapsed = 0.0f; }

		// dt in seconds. Advances the dwell clock; auto-steps at m_BeatSeconds.
		// Holds (and stops) on the final beat instead of looping.
		void Update(float dt)
		{
			if (!m_Playing || !HasStory()) return;
			m_Elapsed += dt;
			if (m_Elapsed >= m_BeatSeconds)
			{
				if (m_Index + 1 < (int)m_Story.Size())
				{
					m_Index++;
					m_Elapsed = 0.0f;
				}
				else
				{
					m_Elapsed = m_BeatSeconds;   // clamp
					m_Playing = false;           // reached the end
				}
			}
		}

		// --- queries ---------------------------------------------------------
		int  Index() const { return m_Index; }
		int  Count() const { return (int)m_Story.Size(); }
		const Story& GetStory() const { return m_Story; }

		const StoryBeat* Current() const
		{
			if (!HasStory()) return nullptr;
			return &m_Story.Beats[(size_t)m_Index];
		}
		const StoryBeat* Prior() const
		{
			if (!HasStory() || m_Index <= 0) return nullptr;
			return &m_Story.Beats[(size_t)m_Index - 1];
		}

		// 0..1 progress through the current beat's dwell time (for fades).
		float BeatProgress() const
		{
			if (m_BeatSeconds <= 0.0f) return 1.0f;
			float p = m_Elapsed / m_BeatSeconds;
			return p < 0.0f ? 0.0f : (p > 1.0f ? 1.0f : p);
		}

		float BeatSeconds() const     { return m_BeatSeconds; }
		void  SetBeatSeconds(float s) { if (s > 0.1f) m_BeatSeconds = s; }

	private:
		Story m_Story;
		int   m_Index       = 0;
		float m_Elapsed     = 0.0f;
		float m_BeatSeconds = 4.0f;   // seconds each beat dwells before auto-step
		bool  m_Playing     = false;
	};

} // namespace story
} // namespace HistoricalMap
