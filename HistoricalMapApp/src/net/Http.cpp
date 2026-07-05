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
#endif

namespace HistoricalMap {

#ifdef HZ_PLATFORM_WINDOWS

	bool HttpsGetToString(const std::wstring& host, const std::wstring& path,
	                      std::string& body, std::string& error)
	{
		body.clear();

		HINTERNET session = WinHttpOpen(
			L"HistoricalMapApp/1.0 (Hazel; educational)",
			WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
		if (!session) { error = "WinHttpOpen failed"; return false; }

		bool ok = false;
		HINTERNET connect = WinHttpConnect(session, host.c_str(),
			INTERNET_DEFAULT_HTTPS_PORT, 0);
		HINTERNET request = nullptr;
		if (!connect) error = "WinHttpConnect failed";
		else
		{
			request = WinHttpOpenRequest(connect, L"GET", path.c_str(),
				nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
				WINHTTP_FLAG_SECURE);
			if (!request) error = "WinHttpOpenRequest failed";
		}

		if (request)
		{
			// Generous read timeout: basemap slices are megabytes.
			WinHttpSetTimeouts(request, 8000, 8000, 30000, 60000);

			if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
					WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
				error = "WinHttpSendRequest failed (offline?)";
			else if (!WinHttpReceiveResponse(request, nullptr))
				error = "WinHttpReceiveResponse failed";
			else
			{
				DWORD status = 0, statusSize = sizeof(status);
				WinHttpQueryHeaders(request,
					WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
					WINHTTP_NO_HEADER_INDEX);
				if (status != 200)
				{
					error = "HTTP " + std::to_string(status);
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
						body += chunk;
					} while (avail > 0);
					ok = !body.empty();
					if (!ok && error.empty()) error = "empty response body";
				}
			}
		}

		if (request) WinHttpCloseHandle(request);
		if (connect) WinHttpCloseHandle(connect);
		WinHttpCloseHandle(session);
		return ok;
	}

#else // !HZ_PLATFORM_WINDOWS

	bool HttpsGetToString(const std::wstring&, const std::wstring&,
	                      std::string& body, std::string& error)
	{
		body.clear();
		error = "HTTPS is only implemented on Windows (WinHTTP).";
		return false;
	}

#endif

} // namespace HistoricalMap
