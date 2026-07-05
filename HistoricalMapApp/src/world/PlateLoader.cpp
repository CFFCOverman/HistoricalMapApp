#include "PlateDatabase.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>

namespace HistoricalMap {

	bool PlateLoader::LoadGeoJsonFile(const std::string& path,
	                                  std::vector<TectonicPlate>& outPlates)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("PlateLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("PlateLoader: parse error in '{}': {}", path, e.what());
			return false;
		}
		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("PlateLoader: '{}' has no features array", path);
			return false;
		}

		std::vector<TectonicPlate> plates;
		for (const auto& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Polygon") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() == 0) continue;

			TectonicPlate p;
			const YAML::Node props = feat["properties"];
			if (props)
			{
				if (props["name"])        p.Name        = props["name"].as<std::string>("");
				if (props["description"]) p.Description = props["description"].as<std::string>("");
				if (props["driftLon"])    p.DriftLonDegPerMyr = props["driftLon"].as<float>(0.0f);
				if (props["driftLat"])    p.DriftLatDegPerMyr = props["driftLat"].as<float>(0.0f);
			}

			for (const YAML::Node& pt : coords[0])
			{
				if (!pt.IsSequence() || pt.size() < 2) continue;
				p.Ring.push_back({ pt[1].as<float>(), pt[0].as<float>() });  // [lon,lat] → LatLon
			}
			if (p.Ring.size() < 3 || p.Name.empty()) continue;

			p.RecomputeTriangles();
			plates.push_back(std::move(p));
		}

		if (plates.empty())
		{
			HZ_WARN("PlateLoader: '{}' produced 0 plates", path);
			return false;
		}
		HZ_INFO("PlateLoader: loaded {} tectonic plate(s) from '{}'", plates.size(), path);
		outPlates = std::move(plates);
		return true;
	}

} // namespace HistoricalMap
