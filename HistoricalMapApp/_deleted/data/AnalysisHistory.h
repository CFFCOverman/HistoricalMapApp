#pragma once

// AnalysisHistory (M138) — the Analyze bracket's memory.
//
// Persists every collected analysis (topic AND its finished result — the
// horizontal countries with their traced chains, the key people, the related
// events, the affair's own causal chain) to a YAML file, so a restart brings
// the whole bracket back: instantly viewable, fully offline, no re-run.
//
// Same persistence contract as the rest of the app (M67 enrichment cache):
//   - atomic write (tmp + rename) so a crash can't truncate the file;
//   - lenient load (a malformed entry is skipped, never fatal);
//   - the file is user data, not curated data — it lives next to
//     session.yaml / notes.yaml and is never committed.

#include "EventAnalysis.h"   // AnalysisResult (plain data, copyable)

#include <string>
#include <vector>

namespace HistoricalMap {

	struct AnalysisHistoryEntry
	{
		std::string    Topic;
		AnalysisResult Result;   // may be !Ok — collected but never finished
	};

	// Returns false when the file is missing or unreadable (first run).
	bool LoadAnalysisHistory(const std::string& path,
	                         std::vector<AnalysisHistoryEntry>& out);

	void SaveAnalysisHistory(const std::string& path,
	                         const std::vector<AnalysisHistoryEntry>& in);

} // namespace HistoricalMap
