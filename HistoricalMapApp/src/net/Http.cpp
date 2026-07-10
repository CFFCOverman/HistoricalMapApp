#include "Http.h"

#ifdef HZ_PLATFORM_WINDOWS
	#ifndef WIN32_LEAN_AND_MEAN
		#define WIN32_LEAN_AND_MEAN
	#endif
	#ifndef NOMINMAX
		#define NOMINMAX
	#endif
	#include <windows.h>
	#include <winhttp.h>
	#include <cstdlib>
#endif

namespace HistoricalMap {

#ifdef HZ_PLATFORM_WINDOWS

	// Wikipedia's API etiquette asks for a descriptive User-Agent that
	// identifies the app and a contact. A good UA measurably reduces the
	// chance of being throttled (HTTP 429).
	static const wchar_t* kUserAgent =
		L"HistoricalMapApp/1.0 (https://github.com/; educational; contact: app@example.com)";

	void HttpAbort(HttpAbortSlot* slot)
	{
		if (!slot) return;
		// Take ownership of the in-flight request handle (if any) and close it;
		// that cancels the blocking WinHTTP call on the worker thread.
		HINTERNET h = (HINTERNET)slot->exchange(nullptr);
		if (h) WinHttpCloseHandle(h);
	}

	bool HttpGetEx(const std::wstring& host, unsigned short port, bool secure,
	               const std::wstring& path, HttpResponse& out, HttpAbortSlot* abort)
	{
		out = HttpResponse{};

		HINTERNET session = WinHttpOpen(
			kUserAgent,
			WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) { out.Error = "WinHttpOpen failed"; return false; }

		bool ok = false;
		HINTERNET connect = WinHttpConnect(session, host.c_str(),
			(INTERNET_PORT)port, 0);
		HINTERNET request = nullptr;
		if (!connect) out.Error = "WinHttpConnect failed";
		else
		{
			request = WinHttpOpenRequest(connect, L"GET", path.c_str(),
				nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				secure ? WINHTTP_FLAG_SECURE : 0);
			if (!request) out.Error = "WinHttpOpenRequest failed";
		}

		if (request)
		{
			// Generous read timeout: basemap slices are megabytes.
			WinHttpSetTimeouts(request, 8000, 8000, 30000, 60000);

			// Publish the handle so another thread can abort this request.
			if (abort) abort->store(request);

			if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
				out.Error = "WinHttpSendRequest failed (offline?)";
			else if (!WinHttpReceiveResponse(request, nullptr))
				out.Error = "WinHttpReceiveResponse failed";
			else
			{
				DWORD status = 0, statusSize = sizeof(status);
				WinHttpQueryHeaders(request,
					WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
					WINHTTP_NO_HEADER_INDEX);
				out.Status = (long)status;

				// Retry-After (seconds) — present on many 429/503 responses.
				{
					DWORD retry = 0, retrySize = sizeof(retry);
					if (WinHttpQueryHeaders(request,
							WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
							WINHTTP_HEADER_NAME_BY_INDEX, &retry, &retrySize,
							WINHTTP_NO_HEADER_INDEX))
						out.RetryAfterSeconds = (int)retry;
				}

				if (status != 200)
				{
					out.Error = "HTTP " + std::to_string(status);
				}
				else
				{
					DWORD avail = 0;
					do
					{
						avail = 0;
						if (!WinHttpQueryDataAvailable(request, &avail)) break;
						if (avail == 0) break;
						std::string chunk(avail, '\0');
						DWORD read = 0;
						if (!WinHttpReadData(request, chunk.data(), avail, &read)) break;
						chunk.resize(read);
						out.Body += chunk;
					} while (avail > 0);
					ok = !out.Body.empty();
					if (!ok && out.Error.empty()) out.Error = "empty response body";
				}
			}
		}

		// Close the request handle exactly once: whoever wins the exchange
		// (this thread, or HttpAbort on another thread) owns the close.
		if (request)
		{
			HINTERNET r = abort ? (HINTERNET)abort->exchange(nullptr) : request;
			if (r) WinHttpCloseHandle(r);
		}
		if (connect) WinHttpCloseHandle(connect);
		WinHttpCloseHandle(session);
		return ok;
	}

	bool HttpPostEx(const std::wstring& host, unsigned short port, bool secure,
	                const std::wstring& path, const std::wstring& headers,
	                const std::string& body, HttpResponse& out, HttpAbortSlot* abort)
	{
		out = HttpResponse{};

		HINTERNET session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) { out.Error = "WinHttpOpen failed"; return false; }

		bool ok = false;
		HINTERNET connect = WinHttpConnect(session, host.c_str(), (INTERNET_PORT)port, 0);
		HINTERNET request = nullptr;
		if (!connect) out.Error = "WinHttpConnect failed";
		else
		{
			request = WinHttpOpenRequest(connect, L"POST", path.c_str(), nullptr,
				WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				secure ? WINHTTP_FLAG_SECURE : 0);
			if (!request) out.Error = "WinHttpOpenRequest failed";
		}

		if (request)
		{
			// LLM completions can take a while; be generous on receive.
			WinHttpSetTimeouts(request, 8000, 8000, 30000, 120000);
			if (abort) abort->store(request);

			LPCWSTR hdr = headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str();
			DWORD hdrLen = headers.empty() ? 0 : (DWORD)-1L;   // -1 = null-terminated
			if (!WinHttpSendRequest(request, hdr, hdrLen,
					(LPVOID)body.data(), (DWORD)body.size(), (DWORD)body.size(), 0))
				out.Error = "WinHttpSendRequest failed (offline?)";
			else if (!WinHttpReceiveResponse(request, nullptr))
				out.Error = "WinHttpReceiveResponse failed";
			else
			{
				DWORD status = 0, sz = sizeof(status);
				WinHttpQueryHeaders(request,
					WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
				out.Status = (long)status;
				{
					DWORD retry = 0, rs = sizeof(retry);
					if (WinHttpQueryHeaders(request,
							WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
							WINHTTP_HEADER_NAME_BY_INDEX, &retry, &rs, WINHTTP_NO_HEADER_INDEX))
						out.RetryAfterSeconds = (int)retry;
				}
				// Read the body even on error — API error responses carry JSON detail.
				DWORD avail = 0;
				do
				{
					avail = 0;
					if (!WinHttpQueryDataAvailable(request, &avail)) break;
					if (avail == 0) break;
					std::string chunk(avail, '\0');
					DWORD read = 0;
					if (!WinHttpReadData(request, chunk.data(), avail, &read)) break;
					chunk.resize(read);
					out.Body += chunk;
				} while (avail > 0);
				ok = (status == 200) && !out.Body.empty();
				if (status != 200 && out.Error.empty())
					out.Error = "HTTP " + std::to_string(status);
			}
		}

		if (request)
		{
			HINTERNET r = abort ? (HINTERNET)abort->exchange(nullptr) : request;
			if (r) WinHttpCloseHandle(r);
		}
		if (connect) WinHttpCloseHandle(connect);
		WinHttpCloseHandle(session);
		return ok;
	}

	// M121: the classic HTTPS entry points are wrappers over the Ex versions.
	bool HttpsGet(const std::wstring& host, const std::wstring& path, HttpResponse& out,
	              HttpAbortSlot* abort)
	{
		return HttpGetEx(host, 443, /*secure=*/true, path, out, abort);
	}

	bool HttpsPost(const std::wstring& host, const std::wstring& path,
	               const std::wstring& headers, const std::string& body,
	               HttpResponse& out, HttpAbortSlot* abort)
	{
		return HttpPostEx(host, 443, /*secure=*/true, path, headers, body, out, abort);
	}

#else // !HZ_PLATFORM_WINDOWS

	void HttpAbort(HttpAbortSlot*) {}

	bool HttpGetEx(const std::wstring&, unsigned short, bool,
	               const std::wstring&, HttpResponse& out, HttpAbortSlot*)
	{
		out = HttpResponse{};
		out.Error = "HTTP is only implemented on Windows (WinHTTP).";
		return false;
	}

	bool HttpPostEx(const std::wstring&, unsigned short, bool,
	                const std::wstring&, const std::wstring&,
	                const std::string&, HttpResponse& out, HttpAbortSlot*)
	{
		out = HttpResponse{};
		out.Error = "HTTP is only implemented on Windows (WinHTTP).";
		return false;
	}

	bool HttpsGet(const std::wstring&, const std::wstring&, HttpResponse& out, HttpAbortSlot*)
	{
		out = HttpResponse{};
		out.Error = "HTTPS is only implemented on Windows (WinHTTP).";
		return false;
	}

	bool HttpsPost(const std::wstring&, const std::wstring&, const std::wstring&,
	               const std::string&, HttpResponse& out, HttpAbortSlot*)
	{
		out = HttpResponse{};
		out.Error = "HTTPS is only implemented on Windows (WinHTTP).";
		return false;
	}

#endif

	bool HttpsGetToString(const std::wstring& host, const std::wstring& path,
	                      std::string& body, std::string& error,
	                      HttpAbortSlot* abort)
	{
		HttpResponse r;
		const bool ok = HttpsGet(host, path, r, abort);
		body  = std::move(r.Body);
		error = std::move(r.Error);
		return ok;
	}

} // namespace HistoricalMap
