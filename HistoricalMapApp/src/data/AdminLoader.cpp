#include "AdminLoader.h"

#include <Hazel/Core/Log.h>
#include <yaml-cpp/yaml.h>

#include <fstream>
#include <sstream>

namespace HistoricalMap {

	static std::string PropString(const YAML::Node& p, const char* key)
	{
		if (!p || !p[key]) return {};
		return p[key].as<std::string>("");
	}

	bool AdminLoader::LoadGeoJsonFile(const std::string& path, AdminDatabase& outDb)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("AdminLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e) { HZ_WARN("AdminLoader: parse error in '{}': {}", path, e.what()); return false; }

		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("AdminLoader: '{}' has no features array", path);
			return false;
		}

		std::vector<AdminDiv> divs;
		for (const auto& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Point") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() < 2) continue;

			AdminDiv d;
			const YAML::Node p = feat["properties"];
			d.Name    = PropString(p, "name");
			d.Country = PropString(p, "country");
			d.Location.Longitude = coords[0].as<float>();
			d.Location.Latitude  = coords[1].as<float>();
			if (!d.Name.empty()) divs.push_back(std::move(d));
		}

		if (divs.empty()) { HZ_WARN("AdminLoader: '{}' produced 0 divisions", path); return false; }
		HZ_INFO("AdminLoader: loaded {} division(s) from '{}'", divs.size(), path);
		outDb.Set(std::move(divs));
		return true;
	}

} // namespace HistoricalMap
