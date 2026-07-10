#pragma once

// Http — one shared HTTPS GET for the whole app (WinHTTP on Windows).
// Used by the Wikipedia clients and the world-data bootstrap/enrichment.
// Binary-safe: `body` may receive image bytes as well as text. On non-Windows
// platforms the call fails gracefully with an explanatory error.

#include <atomic>
#include <string>

namespace HistoricalMap {

	// Cooperative abort handle. Pass a pointer to one of these to HttpsGet /
	// HttpsGetToString; while a request is in flight the slot holds an opaque
	// WinHTTP handle. Calling HttpAbort(slot) from ANOTHER thread cancels that
	// in-flight request so the blocking call returns immediately — lets shutdown
	// join a worker without waiting out the full network timeout.
	using HttpAbortSlot = std::atomic<void*>;
	void HttpAbort(HttpAbortSlot* slot);

	// Rich result of a GET: HTTP status, body, and a parsed Retry-After (for
	// HTTP 429 rate-limiting). Status == 0 means the transport itself failed
	// (offline, DNS, TLS) — see Error. RetryAfterSeconds is 0 when the server
	// sent no Retry-After header.
	struct HttpResponse
	{
		long        Status            = 0;   // HTTP status code (200, 404, 429, ...)
		std::string Body;
		int         RetryAfterSeconds = 0;   // from the Retry-After header, if any
		std::string Error;                   // populated on transport failure

		bool Ok() const { return Status == 200 && !Body.empty(); }
	};

	// Blocking GET https://<host><path>. Fills `out`. Returns true only on a
	// 200 with a non-empty body; false otherwise (out.Status / out.Error tell
	// you which). Call from a worker thread; it can take seconds.
	bool HttpsGet(const std::wstring& host, const std::wstring& path, HttpResponse& out,
	              HttpAbortSlot* abort = nullptr);

	// Back-compat convenience wrapper (used by the bootstrap): body-or-error.
	bool HttpsGetToString(const std::wstring& host, const std::wstring& path,
	                      std::string& body, std::string& error,
	                      HttpAbortSlot* abort = nullptr);

	// Blocking POST https://<host><path> with a request body. `headers` is a
	// CRLF-separated block of "Name: value" lines (e.g. auth + content-type);
	// `body` is the raw request payload (UTF-8 JSON for LLM APIs). Same result
	// and abort semantics as HttpsGet. Used by the LLM (Anthropic) client.
	bool HttpsPost(const std::wstring& host, const std::wstring& path,
	               const std::wstring& headers, const std::string& body,
	               HttpResponse& out, HttpAbortSlot* abort = nullptr);

	// M121: scheme/port-general variants. `secure=false` speaks plain HTTP —
	// required for LOCAL model servers (Ollama on 127.0.0.1:11434, LM Studio
	// on 1234, llama.cpp server on 8080), which do not serve TLS. The classic
	// HttpsGet/HttpsPost above are now thin wrappers over these (443 + TLS).
	bool HttpGetEx(const std::wstring& host, unsigned short port, bool secure,
	               const std::wstring& path, HttpResponse& out,
	               HttpAbortSlot* abort = nullptr);
	bool HttpPostEx(const std::wstring& host, unsigned short port, bool secure,
	                const std::wstring& path, const std::wstring& headers,
	                const std::string& body, HttpResponse& out,
	                HttpAbortSlot* abort = nullptr);

} // namespace HistoricalMap
