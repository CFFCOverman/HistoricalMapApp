#include "MusicPlayer.h"

#include <filesystem>
#include <algorithm>
#include <chrono>
#include <cctype>

#ifdef HZ_PLATFORM_WINDOWS
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
	#include <mmsystem.h>   // mciSendStringA — link winmm.lib (premake)
#endif

namespace HistoricalMap {

	// ---------- shared: folder scan ----------
	static void ScanIntoList(const std::string& folder, std::vector<MusicTrack>& out)
	{
		out.clear();
		std::error_code ec;
		if (!std::filesystem::exists(folder, ec)) return;
		for (const auto& entry : std::filesystem::directory_iterator(folder, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			std::string ext = entry.path().extension().string();
			for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
			if (ext != ".mp3" && ext != ".wav" && ext != ".wma") continue;
			MusicTrack t;
			t.Path = entry.path().string();
			t.Name = entry.path().stem().string();
			out.push_back(std::move(t));
		}
		std::sort(out.begin(), out.end(),
			[](const MusicTrack& a, const MusicTrack& b) { return a.Name < b.Name; });
	}

#ifdef HZ_PLATFORM_WINDOWS

	// ---------- Windows backend: OS MCI, zero dependencies ----------
	class MciMusicPlayer : public MusicPlayer
	{
	public:
		~MciMusicPlayer() override { CloseDevice(); }

		void ScanFolder(const std::string& folder) override
		{
			ScanIntoList(folder, m_Tracks);
			if (m_Current >= (int)m_Tracks.size()) { Stop(); m_Current = -1; }
		}

		const std::vector<MusicTrack>& Tracks() const override { return m_Tracks; }
		int  CurrentTrack() const override { return m_Current; }
		bool IsPlaying() const override { return m_Playing && !m_Paused; }
		bool IsPaused() const override { return m_Playing && m_Paused; }

		void Play(int index) override
		{
			if (index < 0 || index >= (int)m_Tracks.size()) return;
			CloseDevice();
			// "type mpegvideo" (DirectShow) handles mp3/wav/wma AND supports
			// setaudio volume, unlike the plain waveaudio device.
			const std::string cmd =
				"open \"" + m_Tracks[index].Path + "\" type mpegvideo alias hmmusic";
			if (mciSendStringA(cmd.c_str(), nullptr, 0, nullptr) != 0)
			{
				// Fall back to letting MCI guess the device from the extension.
				const std::string cmd2 = "open \"" + m_Tracks[index].Path + "\" alias hmmusic";
				if (mciSendStringA(cmd2.c_str(), nullptr, 0, nullptr) != 0)
					return;
			}
			ApplyVolume();
			mciSendStringA("play hmmusic", nullptr, 0, nullptr);
			m_Current = index;
			m_Playing = true;
			m_Paused  = false;
		}

		void TogglePause() override
		{
			if (!m_Playing) { if (m_Current >= 0) Play(m_Current); else Play(0); return; }
			if (m_Paused)
			{
				mciSendStringA("resume hmmusic", nullptr, 0, nullptr);
				m_Paused = false;
			}
			else
			{
				mciSendStringA("pause hmmusic", nullptr, 0, nullptr);
				m_Paused = true;
			}
		}

		void Stop() override
		{
			CloseDevice();
			m_Playing = false;
			m_Paused  = false;
		}

		void Next() override
		{
			if (m_Tracks.empty()) return;
			Play(((m_Current < 0 ? 0 : m_Current) + 1) % (int)m_Tracks.size());
		}

		void Prev() override
		{
			if (m_Tracks.empty()) return;
			const int n = (int)m_Tracks.size();
			Play(((m_Current < 0 ? 0 : m_Current) - 1 + n) % n);
		}

		void SetVolume(float v01) override
		{
			m_Volume = v01 < 0.0f ? 0.0f : (v01 > 1.0f ? 1.0f : v01);
			ApplyVolume();
		}
		float GetVolume() const override { return m_Volume; }

		void SetAutoNext(bool on) override { m_AutoNext = on; }
		bool GetAutoNext() const override { return m_AutoNext; }

		void Update() override
		{
			if (!m_Playing || m_Paused) return;
			// Throttle the status poll to twice a second.
			const auto now = std::chrono::steady_clock::now();
			if (now - m_LastPoll < std::chrono::milliseconds(500)) return;
			m_LastPoll = now;

			char mode[64] = {};
			if (mciSendStringA("status hmmusic mode", mode, sizeof(mode), nullptr) != 0)
				return;
			if (std::string(mode) == "stopped")
			{
				if (m_AutoNext && m_Tracks.size() > 1) Next();
				else if (m_AutoNext && m_Tracks.size() == 1) Play(m_Current); // loop the single track
				else Stop();
			}
		}

	private:
		void CloseDevice()
		{
			mciSendStringA("stop hmmusic",  nullptr, 0, nullptr);
			mciSendStringA("close hmmusic", nullptr, 0, nullptr);
		}
		void ApplyVolume()
		{
			const int v = (int)(m_Volume * 1000.0f);
			const std::string cmd = "setaudio hmmusic volume to " + std::to_string(v);
			mciSendStringA(cmd.c_str(), nullptr, 0, nullptr);
		}

		std::vector<MusicTrack> m_Tracks;
		int   m_Current  = -1;
		bool  m_Playing  = false;
		bool  m_Paused   = false;
		bool  m_AutoNext = true;
		float m_Volume   = 0.6f;
		std::chrono::steady_clock::time_point m_LastPoll{};
	};

#endif // HZ_PLATFORM_WINDOWS

	// ---------- silent fallback backend ----------
	class NullMusicPlayer : public MusicPlayer
	{
	public:
		void ScanFolder(const std::string& folder) override { ScanIntoList(folder, m_Tracks); }
		const std::vector<MusicTrack>& Tracks() const override { return m_Tracks; }
		int  CurrentTrack() const override { return -1; }
		bool IsPlaying() const override { return false; }
		bool IsPaused() const override { return false; }
		void Play(int) override {}
		void TogglePause() override {}
		void Stop() override {}
		void Next() override {}
		void Prev() override {}
		void SetVolume(float v) override { m_Volume = v; }
		float GetVolume() const override { return m_Volume; }
		void SetAutoNext(bool on) override { m_AutoNext = on; }
		bool GetAutoNext() const override { return m_AutoNext; }
		void Update() override {}
	private:
		std::vector<MusicTrack> m_Tracks;
		float m_Volume = 0.6f;
		bool  m_AutoNext = true;
	};

	std::unique_ptr<MusicPlayer> MusicPlayer::Create()
	{
		// Later: return a SpotifyMusicPlayer / StreamMusicPlayer here based
		// on user settings — the UI needs no changes (see MusicPlayer.h).
#ifdef HZ_PLATFORM_WINDOWS
		return std::make_unique<MciMusicPlayer>();
#else
		return std::make_unique<NullMusicPlayer>();
#endif
	}

} // namespace HistoricalMap
