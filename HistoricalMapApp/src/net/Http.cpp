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

	// M151: WinHTTP with AUTOMATIC_PROXY routes EVERY request through the system
	// proxy - including 127.0.0.1 - so a local AI model (Ollama / LM Studio) fails
	// with "WinHttpSendRequest failed" whenever a proxy/WPAD is configured. For
	// loopback + private-LAN + dotless hosts we open the session with NO_PROXY so
	// the local endpoint is reached directly.
	static bool IsLocalHost(const std::wstring& host)
	{
		if (host == L"localhost" || host == L"127.0.0.1" ||
		    host == L"::1"       || host == L"0.0.0.0") return true;
		if (host.find(L'.') == std::wstring::npos) return true;      // dotless service name
		if (host.rfind(L"127.", 0) == 0) return true;
		if (host.rfind(L"10.",  0) == 0) return true;
		if (host.rfind(L"192.168.", 0) == 0) return true;
		if (host.rfind(L"172.", 0) == 0)                             // 172.16-31.x.x
		{
			const int second = _wtoi(host.c_str() + 4);
			if (second >= 16 && second <= 31) return true;
		}
		return false;
	}

	static DWORD ProxyAccessFor(const std::wstring& host)
	{
		return IsLocalHost(host) ? WINHTTP_ACCESS_TYPE_NO_PROXY
		                         : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
	}

	// Append the live Win32/WinHTTP error code so failures are diagnosable
	// (12029 = cannot connect, 12002 = timeout, 12007 = name not resolved,
	// 12175 = TLS failure, 12030 = connection reset). Call IMMEDIATELY after
	// the failing API, before any other Win32 call clobbers GetLastError().
	static std::string WinErr(const char* what)
	{
		const DWORD e = GetLastError();
		return std::string(what) + " (err " + std::to_string((unsigned long)e) + ")";
	}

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
			ProxyAccessFor(host),
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) { out.Error = "WinHttpOpen failed"; return false; }

		bool ok = false;
		HINTERNET connect = WinHttpConnect(session, host.c_str(),
			(INTERNET_PORT)port, 0);
		HINTERNET request = nullptr;
		if (!connect) out.Error = WinErr("WinHttpConnect failed");
		else
		{
			request = WinHttpOpenRequest(connect, L"GET", path.c_str(),
				nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				secure ? WINHTTP_FLAG_SECURE : 0);
			if (!request) out.Error = WinErr("WinHttpOpenRequest failed");
		}

		if (request)
		{
			// Generous read timeout: basemap slices are megabytes.
			WinHttpSetTimeouts(request, 8000, 8000, 30000, 60000);

			// Publish the handle so another thread can abort this request.
			if (abort) abort->store(request);

			if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
				out.Error = WinErr("WinHttpSendRequest failed");
			else if (!WinHttpReceiveResponse(request, nullptr))
				out.Error = WinErr("WinHttpReceiveResponse failed");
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

		HINTERNET session = WinHttpOpen(kUserAgent, ProxyAccessFor(host),
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) { out.Error = "WinHttpOpen failed"; return false; }

		bool ok = false;
		HINTERNET connect = WinHttpConnect(session, host.c_str(), (INTERNET_PORT)port, 0);
		HINTERNET request = nullptr;
		if (!connect) out.Error = WinErr("WinHttpConnect failed");
		else
		{
			request = WinHttpOpenRequest(connect, L"POST", path.c_str(), nullptr,
				WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				secure ? WINHTTP_FLAG_SECURE : 0);
			if (!request) out.Error = WinErr("WinHttpOpenRequest failed");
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
				out.Error = WinErr("WinHttpSendRequest failed");
			else if (!WinHttpReceiveResponse(request, nullptr))
				out.Error = WinErr("WinHttpReceiveResponse failed");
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
