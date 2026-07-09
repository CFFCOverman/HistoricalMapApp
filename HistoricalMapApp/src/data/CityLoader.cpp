#include "CityLoader.h"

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
	static int PropInt(const YAML::Node& p, const char* key, int fb)
	{
		if (!p || !p[key]) return fb;
		try { return p[key].as<int>(); } catch (...) { return fb; }
	}
	static std::vector<std::string> PropStringArray(const YAML::Node& p, const char* key)
	{
		std::vector<std::string> out;
		if (!p || !p[key] || !p[key].IsSequence()) return out;
		for (const auto& s : p[key])
			try { out.push_back(s.as<std::string>()); } catch (...) {}
		return out;
	}
	static bool PropBool(const YAML::Node& p, const char* key, bool fb)
	{
		if (!p || !p[key]) return fb;
		try { return p[key].as<bool>(); } catch (...) { return fb; }
	}

	bool CityLoader::LoadGeoJsonFile(const std::string& path, CityDatabase& outDb)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("CityLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e) { HZ_WARN("CityLoader: parse error in '{}': {}", path, e.what()); return false; }

		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("CityLoader: '{}' has no features array", path);
			return false;
		}

		std::vector<City> cities;
		for (const auto& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Point") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() < 2) continue;

			City c;
			const YAML::Node p = feat["properties"];
			c.Name        = PropString(p, "name");
			c.Description = PropString(p, "description");
			c.FoundedYear = PropInt   (p, "foundedYear", 0);
			c.Keywords    = PropStringArray(p, "keywords");
			c.Country     = PropString(p, "country");
			c.Population   = PropInt  (p, "population", 0);
			c.Capital      = PropBool (p, "capital", false);
			c.Location.Longitude = coords[0].as<float>();
			c.Location.Latitude  = coords[1].as<float>();
			if (!c.Name.empty()) cities.push_back(std::move(c));
		}

		if (cities.empty()) { HZ_WARN("CityLoader: '{}' produced 0 cities", path); return false; }
		HZ_INFO("CityLoader: loaded {} city(ies) from '{}'", cities.size(), path);
		outDb.Set(std::move(cities));
		return true;
	}

} // namespace HistoricalMap
