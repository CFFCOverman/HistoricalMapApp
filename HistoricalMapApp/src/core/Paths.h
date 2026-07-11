#pragma once

// Paths — 资源文件路径常量(从 HistoricalMapLayer 匿名 namespace 抽出,跨 TU 共享)。

namespace HistoricalMap {

	inline constexpr const char* kSessionPath = "assets/data/session.yaml";
	inline constexpr const char* kNotesPath   = "assets/data/notes.yaml";
	inline constexpr const char* kMusicFolder = "assets/music";
	inline constexpr const char* kAnalysisHistoryPath = "assets/data/analysis_history.yaml";

} // namespace HistoricalMap
