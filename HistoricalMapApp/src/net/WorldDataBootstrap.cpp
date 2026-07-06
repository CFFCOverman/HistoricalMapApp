#include "WorldDataBootstrap.h"
#include "Http.h"

#include <Hazel/Core/Application.h>
#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <vector>

namespace HistoricalMap {

	static const char* kEarthPath = "assets/textures/earth_terrain.jpg";
	static const char* kWorldPath = "assets/data/regions_world.geojson";
	static const int   kMinYear   = -3000;    // app timeline start
	static const float kTolerance = 0.7f;     // simplification, degrees

	bool WorldDataBootstrap::EarthFileExists()
	{
		std::error_code ec;
		return std::filesystem::exists(kEarthPath, ec);
	}
	bool WorldDataBootstrap::WorldFileExists()
	{
		std::error_code ec;
		return std::filesystem::exists(kWorldPath, ec);
	}

	void WorldDataBootstrap::Start(std::function<void()> onEarthReady,
	                               std::function<void()> onWorldReady)
	{
		if (m_Running.load()) return;
		if (EarthFileExists() && WorldFileExists()) return;
		m_Cancel.store(false);
		m_Running.store(true);
		m_Thread = std::thread(&WorldDataBootstrap::RunWorker, this,
			std::move(onEarthReady), std::move(onWorldReady));
	}

	void WorldDataBootstrap::Stop()
	{
		m_Cancel.store(true);
		HttpAbort(&m_Http);   // cancel any in-flight download so join() is fast
		if (m_Thread.joinable())
			m_Thread.join();
		m_Running.store(false);
	}

	void WorldDataBootstrap::RunWorker(std::function<void()> onEarthReady,
	                                   std::function<void()> onWorldReady)
	{
		if (!EarthFileExists() && !m_Cancel.load())
			DownloadEarth(onEarthReady);
		if (!WorldFileExists() && !m_Cancel.load())
			DownloadWorld(onWorldReady);
		SetMessage("");
		m_Running.store(false);
	}

	// ------------------------------------------------------------------
	// 1. Terrain: NASA Blue Marble (public domain, true equirectangular).
	// ------------------------------------------------------------------
	void WorldDataBootstrap::DownloadEarth(std::function<void()>& onEarthReady)
	{
		SetMessage("Downloading NASA terrain...");
		std::string body, error;
		if (!HttpsGetToString(L"eoimages.gsfc.nasa.gov",
				L"/images/imagerecords/57000/57752/land_shallow_topo_2048.jpg",
				body, error, &m_Http))
		{
			HZ_WARN("Bootstrap: terrain download failed: {}", error);
			return;
		}
		if (body.size() < 100000 || (unsigned char)body[0] != 0xFF ||
		    (unsigned char)body[1] != 0xD8)
		{
			HZ_WARN("Bootstrap: terrain response was not a JPEG.");
			return;
		}
		std::ofstream out(kEarthPath, std::ios::binary);
		if (!out) { HZ_WARN("Bootstrap: cannot write {}", kEarthPath); return; }
		out.write(body.data(), (std::streamsize)body.size());
		out.close();
		HZ_INFO("Bootstrap: terrain installed ({} KB).", body.size() / 1024);
		if (onEarthReady)
			Hazel::Application::Get().SubmitToMainThread(onEarthReady);
	}

	// ------------------------------------------------------------------
	// 2. World borders: historical-basemaps, every slice.
	// ------------------------------------------------------------------
	static std::string SliceLabel(int year)
	{
		return year < 0 ? ("bc" + std::to_string(-year)) : std::to_string(year);
	}

	static std::vector<int> DiscoverSlices(HttpAbortSlot* http)
	{
		// Ask GitHub for the folder listing; fall back to a known list.
		std::string body, error;
		std::vector<int> years;
		if (HttpsGetToString(L"api.github.com",
				L"/repos/aourednik/historical-basemaps/contents/geojson",
				body, error, http))
		{
			std::regex re("world_(bc)?([0-9]+)\\.geojson");
			for (std::sregex_iterator it(body.begin(), body.end(), re), end;
			     it != end; ++it)
			{
				const int y = std::stoi((*it)[2].str());
				years.push_back((*it)[1].matched ? -y : y);
			}
			std::sort(years.begin(), years.end());
			years.erase(std::unique(years.begin(), years.end()), years.end());
		}
		if (years.empty())
		{
			HZ_WARN("Bootstrap: slice listing failed ({}) - using fallback list.", error);
			const int bc[] = { 3000, 2000, 1500, 1000, 700, 500, 400, 323, 300, 200, 100, 1 };
			const int ad[] = { 100, 200, 300, 400, 500, 600, 700, 800, 900, 1000, 1100,
			                   1200, 1279, 1300, 1400, 1492, 1500, 1530, 1600, 1650,
			                   1700, 1715, 1783, 1800, 1815, 1880, 1900, 1914, 1920,
			                   1930, 1938, 1945, 1960, 1994, 2000, 2010 };
			for (int y : bc) years.push_back(-y);
			for (int y : ad) years.push_back(y);
			std::sort(years.begin(), years.end());
		}
		return years;
	}

	// Ramer-Douglas-Peucker on a lon/lat ring.
	static void Rdp(const std::vector<std::pair<float, float>>& pts,
	                size_t lo, size_t hi, float tol,
	                std::vector<bool>& keep)
	{
		if (hi <= lo + 1) return;
		const float x1 = pts[lo].first, y1 = pts[lo].second;
		const float x2 = pts[hi].first, y2 = pts[hi].second;
		const float dx = x2 - x1, dy = y2 - y1;
		const float norm = std::sqrt(dx * dx + dy * dy) + 1e-12f;
		float dmax = 0.0f; size_t idx = lo;
		for (size_t i = lo + 1; i < hi; ++i)
		{
			const float d = std::fabs(dy * pts[i].first - dx * pts[i].second +
				x2 * y1 - y2 * x1) / norm;
			if (d > dmax) { dmax = d; idx = i; }
		}
		if (dmax > tol)
		{
			keep[idx] = true;
			Rdp(pts, lo, idx, tol, keep);
			Rdp(pts, idx, hi, tol, keep);
		}
	}

	static void SimplifyRing(const YAML::Node& ring, std::string& outJson, int& outPts)
	{
		std::vector<std::pair<float, float>> pts;
		for (const auto& p : ring)
		{
			if (!p.IsSequence() || p.size() < 2) continue;
			pts.push_back({ p[0].as<float>(0.0f), p[1].as<float>(0.0f) });
		}
		if (pts.size() >= 2 && pts.front() == pts.back())
			pts.pop_back();
		if (pts.size() < 3) return;

		std::vector<bool> keep(pts.size(), false);
		keep.front() = keep.back() = true;
		if (pts.size() > 8)
			Rdp(pts, 0, pts.size() - 1, kTolerance, keep);
		else
			std::fill(keep.begin(), keep.end(), true);

		std::string ringJson;
		int n = 0;
		char buf[64];
		for (size_t i = 0; i < pts.size(); ++i)
		{
			if (!keep[i]) continue;
			std::snprintf(buf, sizeof(buf), "%s[%.3f,%.3f]",
				n ? "," : "", pts[i].first, pts[i].second);
			ringJson += buf;
			++n;
		}
		if (n < 3) return;
		if (!outJson.empty()) outJson += ",";
		outJson += "[[" + ringJson + "]]";
		outPts += n;
	}

	static std::string JsonEscape(const std::string& s)
	{
		std::string out;
		for (char c : s)
		{
			if (c == '"' || c == '\\') { out += '\\'; out += c; }
			else if ((unsigned char)c >= 0x20) out += c;
		}
		return out;
	}

	void WorldDataBootstrap::DownloadWorld(std::function<void()>& onWorldReady)
	{
		SetMessage("Listing world time slices...");
		std::vector<int> years = DiscoverSlices(&m_Http);

		// Keep only slices whose span reaches the app timeline.
		std::vector<int> kept;
		for (size_t i = 0; i < years.size(); ++i)
		{
			const int end = (i + 1 < years.size()) ? years[i + 1] - 1 : 2025;
			if (end >= kMinYear) kept.push_back(years[i]);
		}
		years = kept;
		m_Total.store((int)years.size());
		m_Done.store(0);

		std::string outJson = "{\"type\":\"FeatureCollection\",\"features\":[";
		bool first = true;
		int totalFeatures = 0;

		for (size_t i = 0; i < years.size(); ++i)
		{
			if (m_Cancel.load()) return;
			const int year = years[i];
			const int end  = (i + 1 < years.size()) ? years[i + 1] - 1 : 2025;
			SetMessage("Downloading borders " + SliceLabel(year) + "...");

			std::string body, error;
			const std::string pathUtf8 =
				"/aourednik/historical-basemaps/master/geojson/world_" +
				SliceLabel(year) + ".geojson";
			std::wstring path(pathUtf8.begin(), pathUtf8.end());
			if (!HttpsGetToString(L"raw.githubusercontent.com", path, body, error, &m_Http))
			{
				HZ_WARN("Bootstrap: slice {} failed ({}) - skipped.",
					SliceLabel(year), error);
				m_Done.fetch_add(1);
				continue;
			}

			YAML::Node root;
			try { root = YAML::Load(body); }
			catch (...) { m_Done.fetch_add(1); continue; }
			if (!root["features"] || !root["features"].IsSequence())
			{ m_Done.fetch_add(1); continue; }

			for (const auto& feat : root["features"])
			{
				const YAML::Node props = feat["properties"];
				std::string name;
				if (props && props["NAME"]) name = props["NAME"].as<std::string>("");
				if (name.empty() && props && props["name"])
					name = props["name"].as<std::string>("");
				if (name.empty() || name == "Antarctica" || name == "unclaimed")
					continue;

				const YAML::Node geom = feat["geometry"];
				if (!geom) continue;
				const std::string gtype = geom["type"].as<std::string>("");
				const YAML::Node coords = geom["coordinates"];
				if (!coords || !coords.IsSequence()) continue;

				std::string polysJson;
				int pts = 0;
				if (gtype == "Polygon" && coords.size() > 0)
					SimplifyRing(coords[0], polysJson, pts);
				else if (gtype == "MultiPolygon")
					for (const auto& poly : coords)
						if (poly.IsSequence() && poly.size() > 0)
							SimplifyRing(poly[0], polysJson, pts);
				if (polysJson.empty()) continue;

				char head[256];
				std::snprintf(head, sizeof(head),
					"%s{\"type\":\"Feature\",\"properties\":{\"name\":\"%s\","
					"\"startYear\":%d,\"endYear\":%d},"
					"\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":[",
					first ? "" : ",",
					JsonEscape(name).c_str(),
					std::max(year, kMinYear), end);
				outJson += head;
				outJson += polysJson;
				outJson += "]}}";
				first = false;
				++totalFeatures;
			}
			m_Done.fetch_add(1);
		}
		outJson += "]}";

		if (totalFeatures == 0)
		{
			HZ_WARN("Bootstrap: no world features assembled - nothing written.");
			return;
		}
		std::ofstream out(kWorldPath, std::ios::binary);
		if (!out) { HZ_WARN("Bootstrap: cannot write {}", kWorldPath); return; }
		out << outJson;
		out.close();
		HZ_INFO("Bootstrap: world borders installed ({} features, {} slices).",
			totalFeatures, (int)years.size());
		if (onWorldReady)
			Hazel::Application::Get().SubmitToMainThread(onWorldReady);
	}

} // namespace HistoricalMap
