#include "HttpsWikipediaClient.h"
#include "Localization.h"   // WikiLang(): fetches follow the UI language

#include <Hazel/Core/Application.h>

#include <thread>
#include <cstdint>
#include <cstdlib>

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

	// Percent-encode a path segment (UTF-8 bytes; unreserved chars pass through).
	static std::string UrlEncodeSegment(const std::string& s)
	{
		static const char* hex = "0123456789ABCDEF";
		std::string out;
		out.reserve(s.size());
		for (unsigned char c : s)
		{
			const bool unreserved =
				(c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				(c >= '0' && c <= '9') ||
				c == '-' || c == '_' || c == '.' || c == '~';
			if (unreserved) out += (char)c;
			else { out += '%'; out += hex[c >> 4]; out += hex[c & 0xF]; }
		}
		return out;
	}

	// Append a Unicode code point as UTF-8.
	static void AppendUtf8(std::string& out, uint32_t cp)
	{
		if (cp < 0x80) out += (char)cp;
		else if (cp < 0x800)
		{
			out += (char)(0xC0 | (cp >> 6));
			out += (char)(0x80 | (cp & 0x3F));
		}
		else if (cp < 0x10000)
		{
			out += (char)(0xE0 | (cp >> 12));
			out += (char)(0x80 | ((cp >> 6) & 0x3F));
			out += (char)(0x80 | (cp & 0x3F));
		}
		else
		{
			out += (char)(0xF0 | (cp >> 18));
			out += (char)(0x80 | ((cp >> 12) & 0x3F));
			out += (char)(0x80 | ((cp >> 6) & 0x3F));
			out += (char)(0x80 | (cp & 0x3F));
		}
	}

	// Minimal JSON string-field extractor: finds "key":"..." at top level of
	// the payload text and unescapes the value. Good enough for the summary
	// endpoint; swap for a real JSON parser if the schema use grows.
	static bool ExtractJsonString(const std::string& json, const std::string& key,
	                              std::string& out)
	{
		const std::string needle = "\"" + key + "\":\"";
		const size_t start = json.find(needle);
		if (start == std::string::npos) return false;

		out.clear();
		size_t i = start + needle.size();
		while (i < json.size())
		{
			const char c = json[i];
			if (c == '"') return true;   // unescaped terminator
			if (c == '\\' && i + 1 < json.size())
			{
				const char e = json[i + 1];
				switch (e)
				{
					case 'n': out += '\n'; i += 2; break;
					case 't': out += '\t'; i += 2; break;
					case 'r': i += 2; break;
					case '"': out += '"';  i += 2; break;
					case '\\': out += '\\'; i += 2; break;
					case '/': out += '/';  i += 2; break;
					case 'u':
						if (i + 5 < json.size())
						{
							uint32_t cp = (uint32_t)std::strtoul(
								json.substr(i + 2, 4).c_str(), nullptr, 16);
							// Surrogate pair?
							if (cp >= 0xD800 && cp <= 0xDBFF &&
							    i + 11 < json.size() &&
							    json[i + 6] == '\\' && json[i + 7] == 'u')
							{
								const uint32_t lo = (uint32_t)std::strtoul(
									json.substr(i + 8, 4).c_str(), nullptr, 16);
								cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
								i += 12;
							}
							else
							{
								i += 6;
							}
							AppendUtf8(out, cp);
						}
						else
						{
							i += 2;
						}
						break;
					default: out += e; i += 2; break;
				}
				continue;
			}
			out += c;
			++i;
		}
		return false;   // ran off the end — malformed
	}

#ifdef HZ_PLATFORM_WINDOWS

	// Blocking GET https://<host><path>. Returns false + error on any
	// failure. Runs on the worker thread only.
	static bool HttpsGet(const std::wstring& host, const std::wstring& path,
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
			// Reasonable timeouts so a dead network fails the fetch, not the app.
			WinHttpSetTimeouts(request, 5000, 5000, 8000, 8000);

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
					error = "HTTP " + std::to_string(status) +
					        (status == 404 ? " — no such article" : "");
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

	void HttpsWikipediaClient::FetchSummaryAsync(const std::string& title, Callback callback)
	{
		// Snapshot the UI language on the main thread; the worker uses it.
		const std::string lang = WikiLang();
		std::thread([title, lang, cb = std::move(callback)]() mutable {
			WikipediaSummary r;

			const std::string hostUtf8 = lang + ".wikipedia.org";
			std::wstring host(hostUtf8.begin(), hostUtf8.end());
			const std::string pathUtf8 =
				"/api/rest_v1/page/summary/" + UrlEncodeSegment(title);
			std::wstring path(pathUtf8.begin(), pathUtf8.end());  // ASCII after encoding

			std::string body, error;
			if (!HttpsGet(host, path, body, error))
			{
				r.Ok    = false;
				r.Error = "Wikipedia fetch failed: " + error;
			}
			else
			{
				std::string extract, niceTitle;
				if (ExtractJsonString(body, "extract", extract) && !extract.empty())
				{
					r.Ok      = true;
					r.Extract = extract;
					r.Title   = ExtractJsonString(body, "title", niceTitle) ? niceTitle : title;
					r.PageUrl = "https://" + lang + ".wikipedia.org/wiki/" + title;
				}
				else
				{
					r.Ok    = false;
					r.Error = "Response had no 'extract' field (disambiguation page?)";
				}
			}

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable {
					cb(std::move(r));
				});
		}).detach();
	}

	void HttpsWikipediaClient::FetchArticleAsync(const std::string& query, ArticleCallback callback)
	{
		// Snapshot the UI language on the main thread; the worker uses it.
		// 中文 UI → zh.wikipedia.org, so articles arrive in Chinese.
		const std::string lang = WikiLang();
		std::thread([query, lang, cb = std::move(callback)]() mutable {
			WikipediaArticle r;

			const std::string hostUtf8 = lang + ".wikipedia.org";
			std::wstring host(hostUtf8.begin(), hostUtf8.end());

			// One round-trip: resolve the query via search AND pull the full
			// plaintext extract of the best match. formatversion=2 keeps the
			// JSON flat: query.pages[0].{title, extract}.
			const std::string pathUtf8 =
				"/w/api.php?action=query&generator=search"
				"&gsrsearch=" + UrlEncodeSegment(query) +
				"&gsrlimit=1&prop=extracts&explaintext=1&redirects=1"
				"&format=json&formatversion=2";
			std::wstring path(pathUtf8.begin(), pathUtf8.end());  // ASCII after encoding

			std::string body, error;
			if (!HttpsGet(host, path, body, error))
			{
				r.Ok    = false;
				r.Error = "Article fetch failed: " + error;
			}
			else
			{
				std::string text, title;
				if (ExtractJsonString(body, "extract", text) && !text.empty())
				{
					// Keep the Reader responsive on very long articles.
					constexpr size_t kMaxChars = 60000;
					if (text.size() > kMaxChars)
					{
						text.resize(kMaxChars);
						text += "\n\n[Article truncated - use 'Open in browser' for the rest.]";
					}
					r.Ok    = true;
					r.Text  = std::move(text);
					r.Title = ExtractJsonString(body, "title", title) ? title : query;
				}
				else
				{
					r.Ok    = false;
					r.Error = "No article found for '" + query + "'.";
				}
			}

			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable {
					cb(std::move(r));
				});
		}).detach();
	}

#else // !HZ_PLATFORM_WINDOWS

	void HttpsWikipediaClient::FetchSummaryAsync(const std::string& title, Callback callback)
	{
		std::thread([title, cb = std::move(callback)]() mutable {
			WikipediaSummary r;
			r.Ok    = false;
			r.Error = "HttpsWikipediaClient is only implemented on Windows "
			          "(WinHTTP). Use StubWikipediaClient on this platform.";
			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable {
					cb(std::move(r));
				});
		}).detach();
	}

	void HttpsWikipediaClient::FetchArticleAsync(const std::string& query, ArticleCallback callback)
	{
		std::thread([query, cb = std::move(callback)]() mutable {
			WikipediaArticle r;
			r.Ok    = false;
			r.Error = "In-app article fetch is only implemented on Windows (WinHTTP).";
			Hazel::Application::Get().SubmitToMainThread(
				[cb = std::move(cb), r = std::move(r)]() mutable {
					cb(std::move(r));
				});
		}).detach();
	}

#endif

} // namespace HistoricalMap
