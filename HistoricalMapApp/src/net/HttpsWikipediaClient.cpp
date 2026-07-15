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

	// M165: fetch the REST summary for an exact title from a given edition.
	// Returns true and fills `out` only on a real hit (HTTP 200 + non-empty
	// extract). Used by the cross-language resolution below.
	static bool FetchRestSummary(const std::string& hostUtf8, const std::string& langForUrl,
	                             const std::string& title, WikipediaSummary& out)
	{
		const std::wstring host(hostUtf8.begin(), hostUtf8.end());
		const std::string p = "/api/rest_v1/page/summary/" + UrlEncodeSegment(title);
		HttpResponse resp;
		HttpsGet(host, std::wstring(p.begin(), p.end()), resp);
		if (resp.Status != 200) return false;
		std::string extract, niceTitle;
		if (!ExtractJsonString(resp.Body, "extract", extract) || extract.empty()) return false;
		out.Ok        = true;
		out.Extract   = extract;
		out.Title     = ExtractJsonString(resp.Body, "title", niceTitle) ? niceTitle : title;
		out.PageUrl   = "https://" + langForUrl + ".wikipedia.org/wiki/" + title;
		out.HasCoords = ExtractCoordinates(resp.Body, out.Lat, out.Lon);
		return true;
	}

	// M165: given an English article title, return the linked title in
	// `targetLang` via the MediaWiki langlinks API (empty if none). Lets the
	// ingest show a Chinese article when one exists for an English-named event.
	static std::string ResolveLangLink(const std::string& hostUtf8,
	                                   const std::string& enTitle,
	                                   const std::string& targetLang)
	{
		const std::wstring host(hostUtf8.begin(), hostUtf8.end());
		const std::string path =
			"/w/api.php?action=query&format=json&formatversion=2&prop=langlinks&lllang=" +
			targetLang + "&redirects=1&titles=" + UrlEncodeSegment(enTitle);
		HttpResponse resp;
		HttpsGet(host, std::wstring(path.begin(), path.end()), resp);
		if (resp.Status != 200 || resp.Body.empty()) return std::string();
		const size_t ll = resp.Body.find("\"langlinks\"");
		if (ll == std::string::npos) return std::string();
		std::string linked;
		if (ExtractJsonString(resp.Body.substr(ll), "title", linked)) return linked;
		return std::string();
	}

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
				// 404 / no extract → not found (no fuzzy fallback).
			}

			// M165: cross-language handling. The event name is a canonical
			// ENGLISH title. On a miss in the primary edition, resolve it on
			// English Wikipedia (largest corpus); and when the UI is Chinese,
			// PREFER the Chinese article if one exists (found via en->zh
			// langlinks) so the display text is Chinese - falling back to the
			// English summary only when there is no Chinese article.
			if (lang != "en")
			{
				WikipediaSummary en;
				if (FetchRestSummary("en.wikipedia.org", "en", title, en))
				{
					if (lang == "zh")
					{
						const std::string enTitle = en.Title.empty() ? title : en.Title;
						const std::string zhTitle =
							ResolveLangLink("en.wikipedia.org", enTitle, "zh");
						WikipediaSummary zh;
						if (!zhTitle.empty() &&
						    FetchRestSummary("zh.wikipedia.org", "zh", zhTitle, zh))
						{
							if (!zh.HasCoords && en.HasCoords)
							{ zh.HasCoords = true; zh.Lat = en.Lat; zh.Lon = en.Lon; }
							submit(std::move(zh));
							return;
						}
					}
					submit(std::move(en));
					return;
				}
			}

			// No exact-title article - report "not found". No fuzzy search: the
			// caller (the Concept-Lens ingest) treats a miss as "skip", so only an
			// exact page-title match ever succeeds - search the event's own name,
			// persist it if that page exists, otherwise nothing.
			if (r.Error.empty())
				r.Error = "No article found for '" + title + "'.";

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

			// Resolve the article. Prefer an EXACT title match (following
			// redirects) so an entity name like "宋朝" returns the dynasty
			// article, not a tangential search hit such as a TV drama about it.
			// Only when there is no exact article do we fall back to fuzzy search.
			auto tryPath = [&](const std::string& pth) -> bool
			{
				std::string body, error;
				if (!HttpsGetToString(host, std::wstring(pth.begin(), pth.end()), body, error))
				{
					r.Ok = false;
					r.Error = "Article fetch failed: " + error;
					return false;
				}
				std::string text, title;
				if (!ExtractJsonString(body, "extract", text) || text.empty())
					return false;   // no article on this path
				constexpr size_t kMaxChars = 60000;
				if (text.size() > kMaxChars)
				{
					text.resize(kMaxChars);
					text += "\n\n[Article truncated - use 'Open in browser' for the rest.]";
				}
				r.Ok    = true;
				r.Text  = std::move(text);
				r.Title = ExtractJsonString(body, "title", title) ? title : query;
				return true;
			};

			// 1) Exact title (redirects followed) — formatversion=2 flattens to
			//    query.pages[0].{title, extract}. Missing title => no extract.
			const std::string exactPath =
				"/w/api.php?action=query&prop=extracts&explaintext=1&redirects=1"
				"&titles=" + UrlEncodeSegment(query) +
				"&format=json&formatversion=2";
			// No fuzzy-search fallback: a query with no exact article reports
			// "not found" rather than risk a tangential wrong page.
			if (!tryPath(exactPath) && r.Error.empty())
				r.Error = "No article found for '" + query + "'.";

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
