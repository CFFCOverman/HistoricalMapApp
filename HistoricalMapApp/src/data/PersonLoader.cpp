#include "PersonLoader.h"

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

	bool PersonLoader::LoadGeoJsonFile(const std::string& path, PersonDatabase& outDb)
	{
		std::ifstream in(path);
		if (!in) { HZ_WARN("PersonLoader: could not open '{}'", path); return false; }
		std::stringstream ss; ss << in.rdbuf();

		YAML::Node root;
		try { root = YAML::Load(ss.str()); }
		catch (const std::exception& e) { HZ_WARN("PersonLoader: parse error in '{}': {}", path, e.what()); return false; }

		if (!root || !root["features"] || !root["features"].IsSequence())
		{
			HZ_WARN("PersonLoader: '{}' has no features array", path);
			return false;
		}

		std::vector<HistoricalPerson> people;
		for (const auto& feat : root["features"])
		{
			const YAML::Node geom = feat["geometry"];
			if (!geom || geom["type"].as<std::string>("") != "Point") continue;
			const YAML::Node coords = geom["coordinates"];
			if (!coords || !coords.IsSequence() || coords.size() < 2) continue;

			HistoricalPerson pr;
			const YAML::Node p = feat["properties"];
			pr.Name          = PropString(p, "name");
			pr.AlternateName = PropString(p, "altName");
			pr.BirthYear     = PropInt   (p, "birthYear", 0);
			pr.DeathYear     = PropInt   (p, "deathYear", 0);
			pr.CivName       = PropString(p, "civ");
			pr.Description   = PropString(p, "description");
			pr.WikipediaUrl  = PropString(p, "wikipedia");
			pr.Keywords      = PropStringArray(p, "keywords");

			pr.BirthPlace.Longitude = coords[0].as<float>();
			pr.BirthPlace.Latitude  = coords[1].as<float>();

			if (p["deathPlace"] && p["deathPlace"].IsSequence() && p["deathPlace"].size() >= 2)
			{
				pr.DeathPlace.Longitude = p["deathPlace"][0].as<float>();
				pr.DeathPlace.Latitude  = p["deathPlace"][1].as<float>();
			}
			else pr.DeathPlace = pr.BirthPlace;

			if (p["timeline"] && p["timeline"].IsSequence())
			{
				for (const auto& t : p["timeline"])
				{
					LifeEvent le;
					le.Year = PropInt(t, "year", 0);
					le.Text = PropString(t, "text");
					if (!le.Text.empty()) pr.Timeline.push_back(std::move(le));
				}
			}

			if (!pr.Name.empty()) people.push_back(std::move(pr));
		}

		if (people.empty()) { HZ_WARN("PersonLoader: '{}' produced 0 people", path); return false; }
		HZ_INFO("PersonLoader: loaded {} person(s) from '{}'", people.size(), path);
		outDb.Set(std::move(people));
		return true;
	}

} // namespace HistoricalMap
