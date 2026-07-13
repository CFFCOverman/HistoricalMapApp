#pragma once

// WorldEnrichment (M67) — closes the data gap for the world-layer polities.
//
// The historical-basemaps import (WorldDataBootstrap) gives every polity a
// name, an era, and borders — but no description, no link, no translation.
// Only the 25 hand-curated civilizations carry the rich fields. This module
// fills that gap the same way the borders themselves are provisioned: an
// automatic, resumable background job.
//
// What it produces, per polity name:
//   summary     — the English Wikipedia intro (plain text)
//   wikipedia   — canonical https://en.wikipedia.org/wiki/<title>
//   name_zh     — the Chinese article title    (for the 中文 UI)
//   summary_zh  — the Chinese Wikipedia intro   (for the 中文 UI)
//   mentions    — other polities named in the summary → "Related" chips
//
// Everything is cached to assets/data/regions_enrichment.json so the work
// happens once. On every launch the cache is applied instantly (offline-
// safe); the worker then fetches only the entries still missing, writing the
// cache incrementally and hot-applying each result to the live globe so the
// Information window fills in without a restart.
//
// Threading contract mirrors WorldDataBootstrap:
//   - Start() returns immediately and runs a single worker thread.
//   - The Apply callback is posted to the MAIN thread via
//     Application::SubmitToMainThread, so it may touch the RegionDatabase and
//     ImGui state safely.

#include "Http.h"   // HttpAbortSlot

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace HistoricalMap {

	class RegionDatabase;   // fwd

	// One enrichment record. Empty fields mean "unknown / not applicable".
	struct EnrichmentEntry
	{
		std::string Name;        // English polity name (the cache key)
		std::string Summary;     // English intro
		std::string Wikipedia;   // canonical article URL
		std::string NameZh;      // Chinese title
		std::string SummaryZh;   // Chinese intro
		std::vector<std::string> Mentions;
	};

	class WorldEnrichment
	{
	public:
		~WorldEnrichment() { Stop(); }

		// Path of the on-disk cache (assets/data/regions_enrichment.json).
		static const char* CachePath();

		// Startup: read the cache file (if any) and push every record into the
		// RegionDatabase (fills only empty curated fields) and into
		// DataLocalization (so LD() serves the Chinese name/summary). Safe to
		// call before any network work. Returns the number of records applied.
		static int ApplyCacheFile(RegionDatabase& db);

		// M155: parse the cache file into a flat list WITHOUT touching the
		// RegionDatabase. Lets the heavy 3.75MB parse run on a worker thread;
		// the caller then applies the entries on the main thread (ApplyEnrichment
		// mutates shared state, so it must stay single-threaded).
		static std::vector<EnrichmentEntry> ParseCache();

		using ApplyFn = std::function<void(const EnrichmentEntry&)>;

		// Begin filling the gaps. `needing` is the list of polity names that
		// still lack a curated/cached summary; `knownNames` is the full set of
		// polity names (used to detect "Related" mentions inside summaries).
		// `apply` is invoked on the MAIN thread for every record fetched.
		void Start(std::vector<std::string> needing,
		           std::vector<std::string> knownNames,
		           ApplyFn apply);

		// Signal the worker to stop between requests and join it (blocking).
		void Stop();

		// Ask the worker to stop without waiting (UI-safe). Aborts any in-flight
		// request so it ends fast; IsRunning() flips false shortly after.
		void RequestStop() { m_Cancel.store(true); HttpAbort(&m_Http); }

		bool IsRunning() const { return m_Running.load(); }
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
		void RunWorker(std::vector<std::string> needing,
		               std::vector<std::string> knownNames,
		               ApplyFn apply);

		std::thread        m_Thread;
		std::atomic<bool>  m_Running{ false };
		std::atomic<bool>  m_Cancel{ false };
		std::atomic<int>   m_Done{ 0 }, m_Total{ 0 };
		mutable std::mutex m_MessageMutex;
		std::string        m_Message;
		HttpAbortSlot      m_Http{ nullptr };   // in-flight request, for abort-on-stop
	};

} // namespace HistoricalMap
