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
	static bool PropBool(const YAML::Node& p, const char* key, bool fb)
	{
		if (!p || !p[key]) return fb;
		try { return p[key].as<bool>(); } catch (...) { return fb; }
	}
	// M102: read the ingest-layer stamp. Curated files carry none of these keys,
	// so they parse as Ingested=false → read-only in the app.
	static Provenance PropProvenance(const YAML::Node& p)
	{
		Provenance pr;
		pr.Ingested  = PropBool  (p, "ingest",   false);
		pr.Verified  = PropBool  (p, "verified", false);
		pr.Source    = PropString(p, "source");
		pr.SourceUrl = PropString(p, "sourceUrl");
		pr.FetchedAt = PropString(p, "fetchedAt");
		pr.Owner     = PropString(p, "owner");            // M105
		pr.Locked    = PropBool  (p, "locked",   false);  // M105
		return pr;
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
			e.Prov        = PropProvenance(props);
			e.Name        = PropString(props, "name");
			e.Description = PropString(props, "description");
			e.CivName     = PropString(props, "civ");
			e.Kind        = PropString(props, "kind");
			e.Year        = PropInt   (props, "year", 0);
			if (props && props["current"])
				try { e.Current = props["current"].as<bool>(); } catch (...) {}
			e.Location.Longitude = coords[0].as<float>();
			e.Location.Latitude  = coords[1].as<float>();
			e.HasCoords = !PropBool(props, "nogeo", false);   // M158: no-geo round-trip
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
