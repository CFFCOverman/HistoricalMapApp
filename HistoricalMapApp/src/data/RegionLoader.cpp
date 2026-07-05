#include "RegionLoader.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>
#include <unordered_map>

namespace HistoricalMap {

	// Pull an optional string property; returns empty string if missing.
	static std::string PropString(const YAML::Node& props, const char* key)
	{
		if (!props || !props[key]) return {};
		return props[key].as<std::string>("");
	}

	static int PropInt(const YAML::Node& props, const char* key, int fallback)
	{
		if (!props || !props[key]) return fallback;
		try { return props[key].as<int>(); }
		catch (...) { return fallback; }
	}

	bool RegionLoader::LoadGeoJsonFile(const std::string& path, RegionDatabase& outDb,
	                                   bool merge)
	{
		// 1. Slurp the file.
		std::ifstream in(path);
		if (!in)
		{
			HZ_WARN("RegionLoader: could not open '{}'", path);
			return false;
		}
		std::stringstream ss; ss << in.rdbuf();
		const std::string text = ss.str();

		// 2. Parse via yaml-cpp (JSON is a subset of YAML).
		YAML::Node root;
		try { root = YAML::Load(text); }
		catch (const std::exception& e)
		{
			HZ_WARN("RegionLoader: parse error in '{}': {}", path, e.what());
			return false;
		}

		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("RegionLoader: '{}' has no 'features' array", path);
			return false;
		}

		// 3. Walk features, grouping by civilization name.
		std::vector<Civilization> civs;
		std::unordered_map<std::string, size_t> nameToIdx;

		// Helper: convert a GeoJSON linear ring node ([[lon, lat], ...]) → vector<LatLon>.
		auto readRing = [](const YAML::Node& ring) -> std::vector<LatLon>
		{
			std::vector<LatLon> out;
			if (!ring.IsSequence()) return out;
			out.reserve(ring.size());
			for (const YAML::Node& pt : ring)
			{
				if (!pt.IsSequence() || pt.size() < 2) continue;
				const float lon = pt[0].as<float>();
				const float lat = pt[1].as<float>();
				out.push_back({ lat, lon });
			}
			return out;
		};

		for (const YAML::Node& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom) continue;
			const std::string gtype = geom["type"].as<std::string>("");

			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() == 0)
				continue;

			const YAML::Node props = feat["properties"];
			const std::string name = PropString(props, "name");
			if (name.empty()) continue;  // un-named features are useless to us

			// Build the snapshot. M9 supports both Polygon and MultiPolygon:
			//   Polygon       coords = [ outerRing, hole1, ... ]
			//   MultiPolygon  coords = [ [outerRing, hole1, ...], [outerRing, ...], ... ]
			// We only consume the outer rings; holes are TODO.
			RegionSnapshot snap;
			snap.StartYear = PropInt(props, "startYear", 0);
			snap.EndYear   = PropInt(props, "endYear",   0);

			if (gtype == "Polygon")
			{
				auto ring = readRing(coords[0]);
				if (ring.size() >= 3) snap.Rings.push_back(std::move(ring));
			}
			else if (gtype == "MultiPolygon")
			{
				for (const YAML::Node& poly : coords)
				{
					if (!poly.IsSequence() || poly.size() == 0) continue;
					auto ring = readRing(poly[0]);  // outer ring of this polygon
					if (ring.size() >= 3) snap.Rings.push_back(std::move(ring));
				}
			}
			else
			{
				continue;  // Point / LineString / etc. — not our jurisdiction
			}

			if (snap.Rings.empty()) continue;
			snap.RecomputeBBox();
			snap.RecomputeTriangles();

			// Helper to read the mentions array (if present).
			auto readMentions = [&props]() -> std::vector<std::string>
			{
				std::vector<std::string> out;
				if (!props || !props["mentions"] || !props["mentions"].IsSequence()) return out;
				for (const auto& m : props["mentions"])
				{
					try { out.push_back(m.as<std::string>()); } catch (...) {}
				}
				return out;
			};

			// Find or create the civilization.
			auto it = nameToIdx.find(name);
			if (it == nameToIdx.end())
			{
				Civilization c;
				c.Name         = name;
				c.Summary      = PropString(props, "summary");
				c.WikipediaUrl = PropString(props, "wikipedia");
				c.Mentions     = readMentions();
				nameToIdx.emplace(name, civs.size());
				civs.push_back(std::move(c));
				it = nameToIdx.find(name);
			}
			else
			{
				// First non-empty wins for civ-level metadata (so the order in
				// the GeoJSON file determines the "canonical" summary).
				Civilization& existing = civs[it->second];
				if (existing.Summary.empty())      existing.Summary      = PropString(props, "summary");
				if (existing.WikipediaUrl.empty()) existing.WikipediaUrl = PropString(props, "wikipedia");
				if (existing.Mentions.empty())     existing.Mentions     = readMentions();
			}

			civs[it->second].Snapshots.push_back(std::move(snap));
		}

		if (civs.empty())
		{
			HZ_WARN("RegionLoader: '{}' parsed but produced 0 civilizations", path);
			return false;
		}

		size_t totalSnaps = 0;
		for (const auto& c : civs) totalSnaps += c.Snapshots.size();
		HZ_INFO("RegionLoader: loaded {} civilization(s) ({} snapshot(s)) from '{}'",
			civs.size(), totalSnaps, path);

		if (merge) outDb.Merge(std::move(civs));
		else       outDb.Set(std::move(civs));
		return true;
	}

} // namespace HistoricalMap
