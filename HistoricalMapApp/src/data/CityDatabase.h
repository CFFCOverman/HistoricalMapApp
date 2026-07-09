#pragma once

// City — a persistent geographic location on the globe. Cities live longer
// than any single civilization; each event usually happens *near* one, and
// each civilization has a capital or two. Cities are searchable and are
// the primary "handles" for cross-linking.

#include <string>
#include <vector>
#include <cmath>

#include "MapProjection.h"

namespace HistoricalMap {

	struct City
	{
		std::string Name;
		std::string Description;
		LatLon      Location;
		int         FoundedYear = 0;   // 0 or unknown → treat as always-present
		std::vector<std::string> Keywords;

		// Present-day attributes (M84) — used for label tiering + capital marks.
		std::string Country;
		int         Population = 0;    // people (0 = unknown)
		bool        Capital    = false;
	};

	class CityDatabase
	{
	public:
		void Set(std::vector<City> cities) { m_Cities = std::move(cities); }
		const std::vector<City>& All() const { return m_Cities; }
		bool Empty() const { return m_Cities.empty(); }

		// Merge in more cities (M84). If a name already exists, enrich it with
		// present-day attributes (population / capital / country) instead of
		// duplicating; otherwise append. Keeps the historical entries' rich
		// keywords while giving them modern tiering data.
		void Add(const std::vector<City>& more)
		{
			for (const auto& c : more)
			{
				City* hit = nullptr;
				for (auto& e : m_Cities)
					if (e.Name == c.Name) { hit = &e; break; }
				if (hit)
				{
					if (hit->Population == 0) hit->Population = c.Population;
					if (!hit->Capital)        hit->Capital    = c.Capital;
					if (hit->Country.empty()) hit->Country    = c.Country;
				}
				else
				{
					m_Cities.push_back(c);
				}
			}
		}

		// Nearest city to a lat/lon within radius (equirectangular degrees).
		const City* Nearest(const LatLon& p, float maxRadiusDeg = 30.0f) const
		{
			const City* best = nullptr;
			float bestD2 = maxRadiusDeg * maxRadiusDeg;
			for (const auto& c : m_Cities)
			{
				const float dLat = c.Location.Latitude  - p.Latitude;
				const float dLon = c.Location.Longitude - p.Longitude;
				const float d2 = dLat * dLat + dLon * dLon;
				if (d2 < bestD2) { bestD2 = d2; best = &c; }
			}
			return best;
		}

	private:
		std::vector<City> m_Cities;
	};

} // namespace HistoricalMap
