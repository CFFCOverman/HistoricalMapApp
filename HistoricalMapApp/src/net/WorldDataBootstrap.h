#pragma once

// WorldDataBootstrap (M65) — the app provisions its own world data.
//
// On first launch (or whenever the files are missing) a background thread
// downloads and installs, in order:
//   1. assets/textures/earth_terrain.jpg — NASA Blue Marble
//      land_shallow_topo (true equirectangular, public domain), so pins
//      and borders register exactly on the terrain.
//   2. assets/data/regions_world.geojson — every time slice of the open
//      historical-basemaps dataset (github.com/aourednik/historical-
//      basemaps): slice list discovered live from the GitHub API (with a
//      built-in fallback), each slice simplified (Ramer-Douglas-Peucker)
//      and converted to the app's regions schema.
//
// Progress is exposed for a UI overlay; completion callbacks are posted
// to the main thread via Application::SubmitToMainThread so the layer can
// hot-load the texture and hot-merge the borders without a restart.
//
// The Python scripts in tools/ remain as a manual alternative.

#include "Http.h"   // HttpAbortSlot

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace HistoricalMap {

	class WorldDataBootstrap
	{
	public:
		~WorldDataBootstrap() { Stop(); }

		static bool EarthFileExists();
		static bool WorldFileExists();

		// Starts the worker if anything is missing. Callbacks run on the
		// MAIN thread after the corresponding file is written.
		void Start(std::function<void()> onEarthReady,
		           std::function<void()> onWorldReady);

		// Signals the worker to stop between downloads, aborts any in-flight
		// download so join() is fast, and joins it.
		void Stop();

		bool IsRunning() const { return m_Running.load(); }
		// "3/52" style progress for the world slices; 0/0 while on terrain.
		int  Done()  const { return m_Done.load(); }
		int  Total() const { return m_Total.load(); }
		std::string Message() const
		{
			std::lock_guard<std::mutex> lock(m_MessageMutex);
			return m_Message;
		}

	private:
		void SetMessage(const std::string& m)
		{
			std::lock_guard<std::mutex> lock(m_MessageMutex);
			m_Message = m;
		}
		void RunWorker(std::function<void()> onEarthReady,
		               std::function<void()> onWorldReady);
		void DownloadEarth(std::function<void()>& onEarthReady);
		void DownloadWorld(std::function<void()>& onWorldReady);

		std::thread        m_Thread;
		std::atomic<bool>  m_Running{ false };
		std::atomic<bool>  m_Cancel{ false };
		std::atomic<int>   m_Done{ 0 }, m_Total{ 0 };
		mutable std::mutex m_MessageMutex;
		std::string        m_Message;
		HttpAbortSlot      m_Http{ nullptr };   // in-flight download, for abort-on-stop
	};

} // namespace HistoricalMap
