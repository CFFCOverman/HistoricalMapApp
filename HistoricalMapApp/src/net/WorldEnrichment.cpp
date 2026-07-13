#include "WorldEnrichment.h"
#include "Http.h"
#include "RegionDatabase.h"
#include "DataLocalization.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace HistoricalMap {

	static const char* kCachePath = "assets/data/regions_enrichment.json";
	static const size_t kMaxSummaryChars = 2000;   // intro only; keep the cache lean
	static const size_t kMaxMentions     = 6;
	static const int    kPolitenessMs    = 300;     // between polities, be gentle to WP

	const char* WorldEnrichment::CachePath() { return kCachePath; }

	// ------------------------------------------------------------------
	//  Small UTF-8 + JSON helpers (self-contained: no dependency on the
	//  Wikipedia client's private helpers).
	// ------------------------------------------------------------------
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

	// Percent-encode a UTF-8 path/query segment (unreserved chars pass through).
	static std::string UrlEncode(const std::string& s)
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

	// Drop an incomplete trailing UTF-8 sequence so a length-capped summary
	// never ends mid-character (which would emit invalid bytes to the cache).
	static void TrimToUtf8Boundary(std::string& s)
	{
		size_t i = s.size(), cont = 0;
		while (i > 0 && cont < 4)
		{
			const unsigned char c = (unsigned char)s[i - 1];
			if ((c & 0xC0) == 0x80) { --i; ++cont; continue; }   // continuation byte
			size_t need = 1;
			if      ((c & 0x80) == 0x00) need = 1;   // ASCII
			else if ((c & 0xE0) == 0xC0) need = 2;
			else if ((c & 0xF0) == 0xE0) need = 3;
			else if ((c & 0xF8) == 0xF0) need = 4;
			if (cont + 1 < need) s.resize(i - 1);    // incomplete tail — drop lead too
			return;
		}
	}

	// Find "key":"<value>" at/after `from`, unescape the value into `out`.
	// Returns the index just past the closing quote, or npos if not found.
	static size_t FindJsonString(const std::string& json, const std::string& key,
	                             size_t from, std::string& out)
	{
		const std::string needle = "\"" + key + "\":\"";
		const size_t start = json.find(needle, from);
		if (start == std::string::npos) return std::string::npos;

		out.clear();
		size_t i = start + needle.size();
		while (i < json.size())
		{
			const char c = json[i];
			if (c == '"') return i + 1;   // unescaped terminator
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
							if (cp >= 0xD800 && cp <= 0xDBFF && i + 11 < json.size() &&
							    json[i + 6] == '\\' && json[i + 7] == 'u')
							{
								const uint32_t lo = (uint32_t)std::strtoul(
									json.substr(i + 8, 4).c_str(), nullptr, 16);
								cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
								i += 12;
							}
							else i += 6;
							AppendUtf8(out, cp);
						}
						else i += 2;
						break;
					default: out += e; i += 2; break;
				}
				continue;
			}
			out += c;
			++i;
		}
		return std::string::npos;   // ran off the end — malformed
	}

	// Escape a UTF-8 string as a JSON string body (UTF-8 bytes pass through).
	static std::string JsonEscape(const std::string& s)
	{
		std::string out;
		out.reserve(s.size() + 8);
		for (unsigned char c : s)
		{
			switch (c)
			{
				case '"':  out += "\\\""; break;
				case '\\': out += "\\\\"; break;
				case '\n': out += "\\n";  break;
				case '\r': out += "\\r";  break;
				case '\t': out += "\\t";  break;
				default:
					if (c < 0x20)
					{
						char buf[8];
						std::snprintf(buf, sizeof(buf), "\\u%04x", (int)c);
						out += buf;
					}
					else out += (char)c;   // includes UTF-8 continuation bytes
			}
		}
		return out;
	}

	// ------------------------------------------------------------------
	//  Cache file <-> in-memory map
	// ------------------------------------------------------------------
	// Populate one record from a parsed map node. Returns false if unusable.
	static bool ReadEntryNode(const std::string& name, const YAML::Node& v,
	                          EnrichmentEntry& e)
	{
		if (name.empty() || !v.IsMap()) return false;
		e = EnrichmentEntry{};
		e.Name = name;
		try
		{
			if (v["summary"])    e.Summary    = v["summary"].as<std::string>("");
			if (v["wikipedia"])  e.Wikipedia  = v["wikipedia"].as<std::string>("");
			if (v["name_zh"])    e.NameZh     = v["name_zh"].as<std::string>("");
			if (v["summary_zh"]) e.SummaryZh  = v["summary_zh"].as<std::string>("");
			if (v["mentions"] && v["mentions"].IsSequence())
				for (const auto& m : v["mentions"])
					try { e.Mentions.push_back(m.as<std::string>()); } catch (...) {}
		}
		catch (...) { return false; }
		return true;
	}

	// Line-by-line salvage: the cache is written one record per line, so even
	// if the file was truncated mid-write (e.g. a hard kill) every COMPLETE
	// line still parses. This guarantees a corrupt tail never wipes the whole
	// cache — we keep everything up to the damaged line.
	static void SalvageLines(const std::string& text,
	                         std::unordered_map<std::string, EnrichmentEntry>& out)
	{
		int recovered = 0;
		std::istringstream lines(text);
		std::string line;
		while (std::getline(lines, line))
		{
			// Trim, drop wrapping braces / trailing comma, keep only "k":{...}.
			size_t a = line.find('"');
			if (a == std::string::npos) continue;
			size_t b = line.rfind('}');
			if (b == std::string::npos || b < a) continue;
			const std::string one = "{" + line.substr(a, b - a + 1) + "}";
			try
			{
				YAML::Node node = YAML::Load(one);
				if (!node || !node.IsMap()) continue;
				for (const auto& kv : node)
				{
					EnrichmentEntry e;
					if (ReadEntryNode(kv.first.as<std::string>(""), kv.second, e))
					{
						out[e.Name] = std::move(e);
						++recovered;
					}
				}
			}
			catch (...) { /* damaged line — skip, keep going */ }
		}
		HZ_WARN("Enrichment: cache was malformed - salvaged {} record(s) line-by-line.",
			recovered);
	}

	static void ReadCache(std::unordered_map<std::string, EnrichmentEntry>& out)
	{
		std::ifstream in(kCachePath);
		if (!in) return;
		std::stringstream ss; ss << in.rdbuf();
		const std::string text = ss.str();

		YAML::Node root;
		bool ok = false;
		try { root = YAML::Load(text); ok = (root && root.IsMap()); }
		catch (...) { ok = false; }

		if (!ok)
		{
			// Whole-file parse failed (truncated / corrupt) — recover what we can.
			SalvageLines(text, out);
			return;
		}

		for (const auto& kv : root)
		{
			EnrichmentEntry e;
			if (ReadEntryNode(kv.first.as<std::string>(""), kv.second, e))
				out[e.Name] = std::move(e);
		}
	}

	// Atomic write: serialize to a sibling ".tmp" then rename over the real
	// file. rename is atomic on both Windows (MoveFileEx-backed) and POSIX, so
	// a reader — or a crash — never sees a half-written cache.
	static void WriteCache(const std::unordered_map<std::string, EnrichmentEntry>& map)
	{
		const std::string tmpPath = std::string(kCachePath) + ".tmp";
		{
			std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
			if (!out) { HZ_WARN("Enrichment: cannot write {}", tmpPath); return; }
			out << "{\n";
			bool first = true;
			for (const auto& kv : map)
			{
				const EnrichmentEntry& e = kv.second;
				if (!first) out << ",\n";
				first = false;
				out << "  \"" << JsonEscape(e.Name) << "\": {";
				out << "\"summary\":\""    << JsonEscape(e.Summary)   << "\",";
				out << "\"wikipedia\":\""  << JsonEscape(e.Wikipedia) << "\",";
				out << "\"name_zh\":\""    << JsonEscape(e.NameZh)    << "\",";
				out << "\"summary_zh\":\"" << JsonEscape(e.SummaryZh) << "\",";
				out << "\"mentions\":[";
				for (size_t i = 0; i < e.Mentions.size(); ++i)
				{
					if (i) out << ",";
					out << "\"" << JsonEscape(e.Mentions[i]) << "\"";
				}
				out << "]}";
			}
			out << "\n}\n";
			out.flush();
			if (!out) { HZ_WARN("Enrichment: write to {} failed.", tmpPath); return; }
		}   // ofstream closed here — file fully flushed before the rename

		std::error_code ec;
		std::filesystem::rename(tmpPath, kCachePath, ec);
		if (ec)
		{
			// Some filesystems refuse rename-over-existing; retry via replace.
			std::filesystem::remove(kCachePath, ec);
			std::filesystem::rename(tmpPath, kCachePath, ec);
			if (ec)
				HZ_WARN("Enrichment: could not replace cache file: {}", ec.message());
		}
	}

	// ------------------------------------------------------------------
	//  Startup apply (main thread)
	// ------------------------------------------------------------------
	int WorldEnrichment::ApplyCacheFile(RegionDatabase& db)
	{
		std::unordered_map<std::string, EnrichmentEntry> map;
		ReadCache(map);
		int applied = 0;
		for (auto& kv : map)
		{
			const EnrichmentEntry& e = kv.second;
			if (db.ApplyEnrichment(e.Name, e.Summary, e.Wikipedia, e.Mentions))
			{
				DataLocalization::AddRuntime(e.Name, e.NameZh);
				DataLocalization::AddRuntime(e.Summary, e.SummaryZh);
				++applied;
			}
		}
		if (applied)
			HZ_INFO("Enrichment: applied {} cached record(s) from '{}'.", applied, kCachePath);
		return applied;
	}

	std::vector<EnrichmentEntry> WorldEnrichment::ParseCache()
	{
		std::unordered_map<std::string, EnrichmentEntry> map;
		ReadCache(map);
		std::vector<EnrichmentEntry> out;
		out.reserve(map.size());
		for (auto& kv : map) out.push_back(std::move(kv.second));
		return out;
	}

	// ------------------------------------------------------------------
	//  Mentions: which other polity names appear in this summary?
	// ------------------------------------------------------------------
	static bool IsWordChar(char c)
	{
		return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
		       (c >= '0' && c <= '9');
	}

	static std::vector<std::string> DeriveMentions(const std::string& summary,
	                                               const std::string& self,
	                                               const std::vector<std::string>& known)
	{
		std::vector<std::string> hits;
		if (summary.empty()) return hits;
		for (const std::string& name : known)
		{
			if (name == self || name.size() < 4) continue;
			size_t pos = summary.find(name);
			while (pos != std::string::npos)
			{
				const bool leftOk  = (pos == 0) || !IsWordChar(summary[pos - 1]);
				const size_t after = pos + name.size();
				const bool rightOk = (after >= summary.size()) || !IsWordChar(summary[after]);
				if (leftOk && rightOk)
				{
					if (std::find(hits.begin(), hits.end(), name) == hits.end())
						hits.push_back(name);
					break;
				}
				pos = summary.find(name, pos + 1);
			}
			if (hits.size() >= kMaxMentions) break;
		}
		return hits;
	}

	// ------------------------------------------------------------------
	//  Network: one polity → an EnrichmentEntry (English + Chinese).
	// ------------------------------------------------------------------
	enum class FetchStatus { Ok, NoArticle, NetworkError, RateLimited };

	static std::wstring ToWide(const std::string& asciiPath)
	{
		return std::wstring(asciiPath.begin(), asciiPath.end());   // ASCII after URL-encode
	}

	// Cap + boundary-trim a summary in place.
	static void CapSummary(std::string& s)
	{
		if (s.size() > kMaxSummaryChars)
		{
			s.resize(kMaxSummaryChars);
			TrimToUtf8Boundary(s);
			s += "\xE2\x80\xA6";   // …
		}
	}

	// One GET to en.wikipedia; classify the transport/HTTP outcome.
	static FetchStatus GetEn(const std::string& asciiPath, std::string& body, int& retryAfter,
	                         HttpAbortSlot* http)
	{
		HttpResponse r;
		HttpsGet(L"en.wikipedia.org", ToWide(asciiPath), r, http);
		body = std::move(r.Body);
		if (r.Status == 200 && !body.empty()) return FetchStatus::Ok;
		if (r.Status == 429) { retryAfter = r.RetryAfterSeconds; return FetchStatus::RateLimited; }
		if (r.Status == 0)   return FetchStatus::NetworkError;   // offline / DNS / TLS
		return FetchStatus::NoArticle;                            // 404 / disambig / etc.
	}

	// Pull extract + resolved title + zh langlink out of an action-API body.
	static bool ParseEnBody(const std::string& body, std::string& extract,
	                        std::string& pageTitle, std::string& zhTitle)
	{
		size_t p  = FindJsonString(body, "title",   0, pageTitle);
		size_t ex = FindJsonString(body, "extract", 0, extract);
		if (ex == std::string::npos || extract.empty()) return false;
		zhTitle.clear();
		const size_t llPos = body.find("\"langlinks\"", p == std::string::npos ? 0 : p);
		if (llPos != std::string::npos)
			FindJsonString(body, "title", llPos, zhTitle);
		return true;
	}

	static FetchStatus FetchOne(const std::string& name,
	                            const std::vector<std::string>& known,
	                            EnrichmentEntry& out,
	                            int& retryAfter,
	                            HttpAbortSlot* http)
	{
		out = EnrichmentEntry{};
		out.Name = name;
		retryAfter = 0;
		const std::string enc = UrlEncode(name);

		std::string extract, pageTitle, zhTitle;
		bool got = false;

		// 1) Direct title lookup (cheap + exact): extract + zh langlink in one hit.
		{
			std::string body;
			const std::string path =
				"/w/api.php?action=query&prop=extracts%7Clanglinks"
				"&exintro=1&explaintext=1&lllang=zh&redirects=1"
				"&format=json&formatversion=2&titles=" + enc;
			FetchStatus st = GetEn(path, body, retryAfter, http);
			if (st == FetchStatus::RateLimited || st == FetchStatus::NetworkError)
				return st;
			if (st == FetchStatus::Ok)
				got = ParseEnBody(body, extract, pageTitle, zhTitle);
		}

		// 2) Search fallback: the polity name often isn't the exact article
		//    title ("Mutapa" → "Kingdom of Mutapa"). generator=search resolves
		//    the best match and returns its extract + langlink in one call.
		if (!got)
		{
			std::string body;
			const std::string path =
				"/w/api.php?action=query&generator=search&gsrsearch=" + enc +
				"&gsrlimit=1&prop=extracts%7Clanglinks"
				"&exintro=1&explaintext=1&lllang=zh&redirects=1"
				"&format=json&formatversion=2";
			FetchStatus st = GetEn(path, body, retryAfter, http);
			if (st == FetchStatus::RateLimited || st == FetchStatus::NetworkError)
				return st;
			if (st == FetchStatus::Ok)
				got = ParseEnBody(body, extract, pageTitle, zhTitle);
		}

		if (!got)
			return FetchStatus::NoArticle;   // genuinely nothing on Wikipedia

		CapSummary(extract);
		out.Summary = extract;

		std::string urlTitle = pageTitle.empty() ? name : pageTitle;
		for (auto& ch : urlTitle) if (ch == ' ') ch = '_';
		out.Wikipedia = "https://en.wikipedia.org/wiki/" + UrlEncode(urlTitle);
		out.Mentions  = DeriveMentions(out.Summary, name, known);
		out.NameZh    = zhTitle;

		// 3) Chinese intro (best-effort; a failure here just skips 中文, it does
		//    not fail the whole record — the English side is already good).
		if (!zhTitle.empty())
		{
			const std::string zhPath =
				"/w/api.php?action=query&prop=extracts"
				"&exintro=1&explaintext=1&redirects=1"
				"&format=json&formatversion=2&titles=" + UrlEncode(zhTitle);
			HttpResponse zr;
			HttpsGet(L"zh.wikipedia.org", ToWide(zhPath), zr, http);
			if (zr.Status == 200)
			{
				std::string zhExtract;
				if (FindJsonString(zr.Body, "extract", 0, zhExtract) != std::string::npos &&
				    !zhExtract.empty())
				{
					CapSummary(zhExtract);
					out.SummaryZh = zhExtract;
				}
			}
		}
		return FetchStatus::Ok;
	}

	// ------------------------------------------------------------------
	//  Lifecycle
	// ------------------------------------------------------------------
	void WorldEnrichment::Start(std::vector<std::string> needing,
	                            std::vector<std::string> knownNames,
	                            ApplyFn apply)
	{
		if (m_Running.load()) return;
		// A previous worker may have finished (m_Running == false) after a
		// RequestStop() without ever being joined. Assigning over a joinable
		// std::thread calls std::terminate — so reap it first. join() is
		// immediate here since that thread has already returned.
		if (m_Thread.joinable())
			m_Thread.join();
		if (needing.empty()) return;
		m_Cancel.store(false);
		m_Running.store(true);
		m_Thread = std::thread(&WorldEnrichment::RunWorker, this,
			std::move(needing), std::move(knownNames), std::move(apply));
	}

	void WorldEnrichment::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);   // cancel any in-flight request so join() is fast
		if (m_Thread.joinable())
			m_Thread.join();
		m_Running.store(false);
	}

	void WorldEnrichment::RunWorker(std::vector<std::string> needing,
	                                std::vector<std::string> knownNames,
	                                ApplyFn apply)
	{
		// Resume: load whatever's already cached, skip those names.
		std::unordered_map<std::string, EnrichmentEntry> cache;
		ReadCache(cache);

		std::vector<std::string> todo;
		todo.reserve(needing.size());
		for (auto& n : needing)
			if (cache.find(n) == cache.end())
				todo.push_back(n);

		m_Total.store((int)todo.size());
		m_Done.store(0);

		// A single transient hiccup (rate-limit, dropped connection) must not
		// abort the whole run. We retry each name a few times with backoff, and
		// only conclude we're truly offline after many names fail in a row.
		const int kMaxTries          = 4;    // per-name attempts on transient error
		const int kAbortAfterInARow  = 10;   // consecutive failed names ⇒ offline

		auto interruptibleSleep = [this](int ms)
		{
			for (int slept = 0; slept < ms && !m_Cancel.load(); slept += 20)
				std::this_thread::sleep_for(std::chrono::milliseconds(20));
		};

		int sinceFlush = 0;
		int failuresInARow = 0;
		for (const std::string& name : todo)
		{
			if (m_Cancel.load()) break;
			SetMessage("Enriching " + name + "...");

			EnrichmentEntry e;
			FetchStatus status = FetchStatus::NetworkError;
			for (int attempt = 0; attempt < kMaxTries && !m_Cancel.load(); ++attempt)
			{
				int retryAfter = 0;
				status = FetchOne(name, knownNames, e, retryAfter, &m_Http);
				if (status == FetchStatus::RateLimited)
				{
					// Honor the server's Retry-After (bounded), or back off.
					int waitMs = retryAfter > 0 ? std::min(retryAfter, 30) * 1000
					                            : 2000 * (attempt + 1);
					SetMessage("Rate-limited by Wikipedia, waiting...");
					interruptibleSleep(waitMs);
					continue;   // retry the same name
				}
				if (status == FetchStatus::NetworkError)
				{
					interruptibleSleep(500 * (attempt + 1));   // 0.5s, 1s, ...
					continue;
				}
				break;   // Ok or NoArticle
			}

			if (status == FetchStatus::NetworkError || status == FetchStatus::RateLimited)
			{
				// Still failing after retries: don't cache — retry next launch.
				if (++failuresInARow >= kAbortAfterInARow)
				{
					HZ_WARN("Enrichment: {} consecutive failures - pausing "
					        "(resumes next launch).", failuresInARow);
					break;
				}
				m_Done.fetch_add(1);   // keep the progress bar advancing
				continue;
			}
			failuresInARow = 0;   // Ok or NoArticle both mean the network is up

			cache[name] = e;   // may be an empty attempt (no article) — that's fine
			++sinceFlush;

			// Push the result to the live app (main thread) if it has content.
			if (!e.Summary.empty() && apply)
			{
				EnrichmentEntry copy = e;
				Hazel::Application::Get().SubmitToMainThread(
					[apply, copy = std::move(copy)]() mutable { apply(copy); });
			}

			m_Done.fetch_add(1);

			if (sinceFlush >= 10)
			{
				WriteCache(cache);
				sinceFlush = 0;
			}

			// Be polite to Wikipedia; bail promptly if asked to stop.
			interruptibleSleep(kPolitenessMs);
		}

		if (sinceFlush > 0)
			WriteCache(cache);

		SetMessage("");
		m_Running.store(false);
		HZ_INFO("Enrichment: worker finished ({} cached total).", (int)cache.size());
	}

} // namespace HistoricalMap
