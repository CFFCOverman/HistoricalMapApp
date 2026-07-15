#pragma once

// FoundingEnricher (M164) — runtime enrichment of city founding years from
// Wikidata, so the bulk GeoNames layer (30k cities with no founding year)
// responds to the timeline with REAL dates instead of the year>=1 fallback.
//
// Why runtime: the build sandbox cannot reach Wikidata; the app (on the user's
// machine) can. So a background thread queries Wikidata SPARQL by GeoNames ID
// (P1566) -> inception (P571), parses the JSON with yaml-cpp (JSON is a YAML
// subset, same as WorldEnrichment), applies the years on the main thread, and
// caches results to disk so later runs are instant. Fail-safe: no network / no
// data just leaves the fallback in place — nothing breaks.

#include <string>
#include <vector>
#include <utility>
#include <unordered_map>
#include <thread>
#include <atomic>
#include <mutex>
#include <fstream>
#include <algorithm>
#include <cstdlib>

#include <yaml-cpp/yaml.h>
#include <Hazel/Core/Log.h>

#include "CityDatabase.h"
#include "Http.h"

namespace HistoricalMap {

	class FoundingEnricher
	{
	public:
		~FoundingEnricher() { Stop(); }

		// targets: (geonameid, population) for cities with an unknown founding
		// year. Sorted by population inside; only the top kMaxCities are queried.
		void Start(std::vector<std::pair<int, int>> targets)
		{
			if (m_Started) return;
			m_Started = true;
			m_Running.store(true);
			m_Worker = std::thread([this, t = std::move(targets)]() mutable
				{ Work(std::move(t)); });
		}

		void Stop()
		{
			m_Running.store(false);
			HttpAbort(&m_Abort);   // unblock a worker stuck in a Wikidata request
			if (m_Worker.joinable()) m_Worker.join();
		}

		// Main thread: apply any newly-resolved years to the live database.
		void Pump(CityDatabase& db)
		{
			std::unordered_map<int, int> batch;
			{
				std::lock_guard<std::mutex> lk(m_Mutex);
				if (m_Pending.empty()) return;
				batch.swap(m_Pending);
			}
			db.ApplyFoundingYears(batch);
		}

	private:
		static const char* CachePath() { return "assets/data/founding_cache.tsv"; }

		// Percent-encode for the SPARQL query string.
		static std::string Enc(const std::string& s)
		{
			static const char* hex = "0123456789ABCDEF";
			std::string o; o.reserve(s.size() * 3);
			for (unsigned char c : s)
			{
				if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
				    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
					o += (char)c;
				else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
			}
			return o;
		}

		void Work(std::vector<std::pair<int, int>> targets)
		{
			// 1) Load the on-disk cache (gid -> year; year 0 = queried, no date).
			std::unordered_map<int, int> cached;
			{
				std::ifstream in(CachePath());
				std::string line;
				while (std::getline(in, line))
				{
					if (line.empty() || line[0] == '#') continue;
					const size_t t = line.find('\t');
					if (t == std::string::npos) continue;
					const int gid = std::atoi(line.substr(0, t).c_str());
					const int yr  = std::atoi(line.substr(t + 1).c_str());
					if (gid > 0) cached[gid] = yr;
				}
			}
			// Apply cached (real) years immediately.
			{
				std::lock_guard<std::mutex> lk(m_Mutex);
				for (const auto& kv : cached)
					if (kv.second != 0) m_Pending[kv.first] = kv.second;
			}

			// 2) Query the highest-population uncached cities first.
			std::sort(targets.begin(), targets.end(),
				[](const std::pair<int,int>& a, const std::pair<int,int>& b)
				{ return a.second > b.second; });
			std::vector<int> todo;
			for (const auto& t : targets)
			{
				if ((int)todo.size() >= kMaxCities) break;
				if (t.first <= 0 || cached.count(t.first)) continue;
				todo.push_back(t.first);
			}
			if (todo.empty()) return;

			std::ofstream cache(CachePath(), std::ios::app);

			for (size_t i = 0; i < todo.size() && m_Running.load(); i += kBatch)
			{
				const size_t end = (todo.size() < i + kBatch) ? todo.size() : i + kBatch;
				std::string values;
				for (size_t j = i; j < end; ++j)
				{
					values += '"'; values += std::to_string(todo[j]); values += "\" ";
				}
				const std::string q =
					"SELECT ?gn ?y WHERE { VALUES ?gn { " + values + "} "
					"?i wdt:P1566 ?gn . ?i wdt:P571 ?d . BIND(YEAR(?d) AS ?y) }";
				const std::string path = "/sparql?format=json&query=" + Enc(q);

				HttpResponse resp;
				const bool ok = HttpsGet(L"query.wikidata.org",
				             std::wstring(path.begin(), path.end()), resp, &m_Abort) && resp.Ok();
				std::unordered_map<int, int> got;   // gid -> earliest year
				if (ok)
				{
					try
					{
						YAML::Node root = YAML::Load(resp.Body);
						YAML::Node b = root["results"]["bindings"];
						if (b && b.IsSequence())
						{
							for (std::size_t k = 0; k < b.size(); ++k)
							{
								YAML::Node n = b[k];
								if (!n["gn"] || !n["y"]) continue;
								const std::string gs = n["gn"]["value"].as<std::string>(std::string());
								const std::string ys = n["y"]["value"].as<std::string>(std::string());
								if (gs.empty() || ys.empty()) continue;
								const int gid = std::atoi(gs.c_str());
								const int yr  = std::atoi(ys.c_str());
								if (gid <= 0 || yr < -4000 || yr > 2100) continue;
								auto it = got.find(gid);
								if (it == got.end() || yr < it->second) got[gid] = yr;
							}
						}
					}
					catch (...) { /* bad JSON: treat batch as misses */ }
				}
				if (!ok) continue;   // transient failure: don't cache, retry next run

				// Record EVERY gid in the batch (found year, or 0 = miss) so the
				// cache is complete and misses are never re-queried.
				{
					std::lock_guard<std::mutex> lk(m_Mutex);
					for (size_t j = i; j < end; ++j)
					{
						const int gid = todo[j];
						const int yr  = got.count(gid) ? got[gid] : 0;
						cache << gid << '\t' << yr << '\n';
						if (yr != 0) m_Pending[gid] = yr;
					}
				}
				cache.flush();
			}
			HZ_INFO("FoundingEnricher: Wikidata pass complete ({} queried).", todo.size());
		}

		static constexpr int kBatch     = 50;
		static constexpr int kMaxCities = 8000;

		bool               m_Started = false;
		std::thread        m_Worker;
		std::atomic<bool>  m_Running{ false };
		HttpAbortSlot      m_Abort{ nullptr };   // M164: cancel in-flight fetch on Stop()
		std::mutex         m_Mutex;
		std::unordered_map<int, int> m_Pending;   // gid -> year, awaiting apply
	};

} // namespace HistoricalMap
