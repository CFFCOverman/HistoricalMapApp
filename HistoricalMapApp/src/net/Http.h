#pragma once

// Http — one shared HTTPS GET for the whole app (WinHTTP on Windows).
// Used by the Wikipedia clients and the world-data bootstrap. Binary-safe:
// `body` may receive image bytes as well as text. On non-Windows platforms
// the call fails gracefully with an explanatory error.

#include <string>

namespace HistoricalMap {

	// Blocking GET https://<host><path> → body. Returns false + error on any
	// failure. Call from a worker thread; it can take seconds.
	bool HttpsGetToString(const std::wstring& host, const std::wstring& path,
	                      std::string& body, std::string& error);

} // namespace HistoricalMap
