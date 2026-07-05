#include "CoastlineLoader.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>

namespace HistoricalMap {

	static std::vector<LatLon> ReadPolyline(const YAML::Node& coords)
	{
		std::vector<LatLon> out;
		if (!coords || !coords.IsSequence()) return out;
		out.reserve(coords.size());
		for (const YAML::Node& pt : coords)
		{
			if (!pt.IsSequence() || pt.size() < 2) continue;
			const float lon = pt[0].as<float>();
			const float lat = pt[1].as<float>();
			out.push_back({ lat, lon });
		}
		return out;
	}

	bool CoastlineLoader::LoadGeoJsonFile(const std::string& path,
	                                      std::vector<Coastline>& outLines)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("CoastlineLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("CoastlineLoader: parse error in '{}': {}", path, e.what());
			return false;
		}
		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("CoastlineLoader: '{}' has no 'features' array", path);
			return false;
		}

		outLines.clear();
		for (const YAML::Node& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom) continue;
			const std::string gtype = geom["type"].as<std::string>("");
			const std::string name  = feat["properties"]
			                            ? feat["properties"]["name"].as<std::string>("")
			                            : std::string{};

			if (gtype == "LineString")
			{
				auto pts = ReadPolyline(geom["coordinates"]);
				if (pts.size() >= 2) outLines.push_back({ name, std::move(pts) });
			}
			else if (gtype == "MultiLineString")
			{
				const YAML::Node strands = geom["coordinates"];
				if (!strands || !strands.IsSequence()) continue;
				for (const auto& strand : strands)
				{
					auto pts = ReadPolyline(strand);
					if (pts.size() >= 2) outLines.push_back({ name, std::move(pts) });
				}
			}
		}

		if (outLines.empty())
		{
			HZ_WARN("CoastlineLoader: '{}' produced 0 polylines", path);
			return false;
		}
		HZ_INFO("CoastlineLoader: loaded {} polyline(s) from '{}'", outLines.size(), path);
		return true;
	}

} // namespace HistoricalMap
