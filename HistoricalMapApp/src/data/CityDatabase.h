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
	};

	class CityDatabase
	{
	public:
		void Set(std::vector<City> cities) { m_Cities = std::move(cities); }
		const std::vector<City>& All() const { return m_Cities; }
		bool Empty() const { return m_Cities.empty(); }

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
