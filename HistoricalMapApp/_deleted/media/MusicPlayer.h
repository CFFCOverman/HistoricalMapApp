#pragma once

// MusicPlayer — comforting study music, behind a backend-agnostic interface.
//
// ARCHITECTURE (designed for later development):
//   The UI talks only to this abstract interface. Today there are two
//   backends, selected by MusicPlayer::Create():
//     - MciMusicPlayer  (Windows): plays local .mp3/.wav via the OS MCI
//       API — no vendored audio library, volume + auto-advance supported.
//     - NullMusicPlayer (elsewhere): empty track list, everything no-ops.
//
//   To integrate another source later, implement this interface and change
//   one line in Create():
//     - SpotifyMusicPlayer / AppleMusicPlayer — control an external app or
//       Web API; Tracks() returns the connected playlist; Play/Next/etc.
//       forward to the service.
//     - StreamMusicPlayer — HTTP audio via a decoding library (miniaudio).
//     - Additional local folders — call ScanFolder() with any path (e.g. a
//       user-chosen directory), not just assets/music.
//
// Threading: all calls are main-thread; Update() polls for end-of-track
// (throttled internally) to auto-advance.

#include <string>
#include <vector>
#include <memory>

namespace HistoricalMap {

	struct MusicTrack
	{
		std::string Path;   // absolute or working-dir-relative file path
		std::string Name;   // display name (file stem)
	};

	class MusicPlayer
	{
	public:
		virtual ~MusicPlayer() = default;

		// Replace the track list with the audio files found in `folder`
		// (.mp3 / .wav / .wma). Safe to call again to rescan.
		virtual void ScanFolder(const std::string& folder) = 0;

		virtual const std::vector<MusicTrack>& Tracks() const = 0;
		virtual int   CurrentTrack() const = 0;   // -1 == none
		virtual bool  IsPlaying() const = 0;
		virtual bool  IsPaused() const = 0;

		virtual void Play(int index) = 0;
		virtual void TogglePause() = 0;
		virtual void Stop() = 0;
		virtual void Next() = 0;
		virtual void Prev() = 0;

		virtual void  SetVolume(float v01) = 0;   // 0..1
		virtual float GetVolume() const = 0;

		virtual void SetAutoNext(bool on) = 0;    // advance when a track ends
		virtual bool GetAutoNext() const = 0;

		// Call once per frame; polls playback state (throttled).
		virtual void Update() = 0;

		// Factory: MCI player on Windows, silent stub elsewhere.
		static std::unique_ptr<MusicPlayer> Create();
	};

} // namespace HistoricalMap
