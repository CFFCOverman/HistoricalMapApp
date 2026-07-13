#include "HttpsWikipediaClient.h"
#include "Localization.h"   // WikiLang(): fetches follow the UI language

#include <Hazel/Core/Application.h>

#include <thread>
#include <cstdint>
#include <cstdlib>

#include "Http.h"   // shared HTTPS GET (M65)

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

	// Parse the REST summary "coordinates":{"lat":..,"lon":..} block, if present.
	// Returns true and fills lat/lon on success. Abstract topics omit the block,
	// in which case we return false and the summary stays non-geolocated.
	static bool ExtractCoordinates(const std::string& json, float& lat, float& lon)
	{
		const size_t block = json.find("\"coordinates\"");
		if (block == std::string::npos) return false;
		const size_t open = json.find('{', block);
		if (open == std::string::npos) return false;
		const size_t close = json.find('}', open);
		if (close == std::string::npos) return false;
		const std::string obj = json.substr(open, close - open + 1);

		auto num = [&obj](const char* key, float& out) -> bool {
			const std::string needle = std::string("\"") + key + "\":";
			const size_t k = obj.find(needle);
			if (k == std::string::npos) return false;
			out = (float)std::strtod(obj.c_str() + k + needle.size(), nullptr);
			return true;
		};
		return num("lat", lat) && num("lon", lon);
	}

#ifdef HZ_PLATFORM_WINDOWS

	void HttpsWikipediaClient::FetchSummaryAsync(const std::string& title, Callback callback)
	{
		// Snapshot the UI language on the main thread; the worker uses it.
		const std::string lang = WikiLang();
		std::thread([title, lang, cb = std::move(callback)]() mutable {
			WikipediaSummary r;

			const std::string hostUtf8 = lang + ".wikipedia.org";
			const std::wstring host(hostUtf8.begin(), hostUtf8.end());

			auto submit = [&cb](WikipediaSummary res) {
				Hazel::Application::Get().SubmitToMainThread(
					[cb = std::move(cb), res = std::move(res)]() mutable { cb(std::move(res)); });
			};

			// 1) Fast path: REST summary by exact title.
			{
				const std::string p = "/api/rest_v1/page/summary/" + UrlEncodeSegment(title);
				HttpResponse resp;
				HttpsGet(host, std::wstring(p.begin(), p.end()), resp);

				if (resp.Status == 429)
				{
					r.Ok    = false;
					r.Error = "Wikipedia fetch failed: HTTP 429 (rate limited — try again shortly)";
					submit(std::move(r));
					return;
				}
				if (resp.Status == 200)
				{
					std::string extract, niceTitle;
					if (ExtractJsonString(resp.Body, "extract", extract) && !extract.empty())
					{
						r.Ok      = true;
						r.Extract = extract;
						r.Title   = ExtractJsonString(resp.Body, "title", niceTitle) ? niceTitle : title;
						r.PageUrl = "https://" + lang + ".wikipedia.org/wiki/" + title;
						r.HasCoords = ExtractCoordinates(resp.Body, r.Lat, r.Lon);
						submit(std::move(r));
						return;
					}
				}
				// 404 / no extract → fall through to search.
			}

			// 2) Search fallback: resolve the best-matching article and pull its
			//    intro. Recovers polities whose name isn't the exact page title.
			{
				const std::string p =
					"/w/api.php?action=query&generator=search&gsrsearch=" + UrlEncodeSegment(title) +
					"&gsrlimit=1&prop=extracts&exintro=1&explaintext=1&redirects=1"
					"&format=json&formatversion=2";
				HttpResponse resp;
				HttpsGet(host, std::wstring(p.begin(), p.end()), resp);

				std::string extract, niceTitle;
				if (resp.Status == 200 &&
				    ExtractJsonString(resp.Body, "extract", extract) && !extract.empty())
				{
					r.Ok      = true;
					r.Extract = extract;
					r.Title   = ExtractJsonString(resp.Body, "title", niceTitle) ? niceTitle : title;
					std::string urlTitle = r.Title;
					for (auto& c : urlTitle) if (c == ' ') c = '_';
					r.PageUrl = "https://" + lang + ".wikipedia.org/wiki/" + UrlEncodeSegment(urlTitle);
				}
				else if (resp.Status == 429)
				{
					r.Ok    = false;
					r.Error = "Wikipedia fetch failed: HTTP 429 (rate limited — try again shortly)";
				}
				else if (resp.Status == 0)
				{
					r.Ok    = false;
					r.Error = "Wikipedia fetch failed: " + resp.Error;
				}
				else
				{
					r.Ok    = false;
					r.Error = "No article found (HTTP 404).";
				}
			}

			submit(std::move(r));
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
			if (!HttpsGetToString(host, path, body, error))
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
