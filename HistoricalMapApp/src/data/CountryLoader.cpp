#include "CountryLoader.h"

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
	static long long PropLL(const YAML::Node& p, const char* key)
	{
		if (!p || !p[key]) return 0;
		try { return p[key].as<long long>(); } catch (...) { return 0; }
	}
	static std::vector<std::string> PropStrArray(const YAML::Node& p, const char* key)
	{
		std::vector<std::string> out;
		if (!p || !p[key] || !p[key].IsSequence()) return out;
		for (const auto& s : p[key])
			try { out.push_back(s.as<std::string>()); } catch (...) {}
		return out;
	}

	bool CountryLoader::LoadGeoJsonFile(const std::string& path, CountryDatabase& outDb)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("CountryLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e) { HZ_WARN("CountryLoader: parse error in '{}': {}", path, e.what()); return false; }

		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("CountryLoader: '{}' has no features array", path);
			return false;
		}

		std::vector<Country> countries;
		for (const auto& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Point") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() < 2) continue;

			Country c;
			const YAML::Node p = feat["properties"];
			c.Name       = PropString(p, "name");
			c.Capital    = PropString(p, "capital");
			c.Population  = PropLL   (p, "population");
			c.AreaKm2     = PropLL   (p, "area_km2");
			c.Region      = PropString(p, "region");
			c.Government   = PropString(p, "government");
			c.Currency     = PropString(p, "currency");
			c.Languages    = PropStrArray(p, "languages");
			c.StartYear = (int)PropLL(p, "startYear");   // M170: polity span (0 = timeless)
			c.EndYear   = (int)PropLL(p, "endYear");
			c.FromAi    = (bool)(p["ingest"] && p["ingest"].as<bool>(false));
			c.Location.Longitude = coords[0].as<float>();
			c.Location.Latitude  = coords[1].as<float>();
			if (!c.Name.empty()) countries.push_back(std::move(c));
		}

		if (countries.empty()) { HZ_WARN("CountryLoader: '{}' produced 0 countries", path); return false; }
		HZ_INFO("CountryLoader: loaded {} country(ies) from '{}'", countries.size(), path);
		outDb.Set(std::move(countries));
		return true;
	}

} // namespace HistoricalMap
