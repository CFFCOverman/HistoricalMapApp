#include "EventLoader.h"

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
	static int PropInt(const YAML::Node& p, const char* key, int fallback)
	{
		if (!p || !p[key]) return fallback;
		try { return p[key].as<int>(); } catch (...) { return fallback; }
	}

	bool EventLoader::LoadGeoJsonFile(const std::string& path, EventDatabase& outDb)
	{
		std::ifstream in(path);
		if (!in)
		{
			HZ_WARN("EventLoader: could not open '{}'", path);
			return false;
		}
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e)
		{
			HZ_WARN("EventLoader: parse error in '{}': {}", path, e.what());
			return false;
		}
		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("EventLoader: '{}' has no 'features' array", path);
			return false;
		}

		std::vector<HistoricalEvent> events;
		for (const YAML::Node& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Point") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() < 2) continue;

			const YAML::Node props = feat["properties"];
			HistoricalEvent e;
			e.Name        = PropString(props, "name");
			e.Description = PropString(props, "description");
			e.CivName     = PropString(props, "civ");
			e.Kind        = PropString(props, "kind");
			e.Year        = PropInt   (props, "year", 0);
			if (props && props["current"])
				try { e.Current = props["current"].as<bool>(); } catch (...) {}
			e.Location.Longitude = coords[0].as<float>();
			e.Location.Latitude  = coords[1].as<float>();
			if (e.Name.empty()) continue;
			events.push_back(std::move(e));
		}

		if (events.empty())
		{
			HZ_WARN("EventLoader: '{}' produced 0 events", path);
			return false;
		}
		HZ_INFO("EventLoader: loaded {} event(s) from '{}'", events.size(), path);
		outDb.Set(std::move(events));
		return true;
	}

} // namespace HistoricalMap
