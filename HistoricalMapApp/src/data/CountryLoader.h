#pragma once

// CountryLoader — reads assets/data/countries.geojson (Point features with
// present-day country facts) into a CountryDatabase.

#include <string>
#include "CountryDatabase.h"

namespace HistoricalMap {

	class CountryLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path, CountryDatabase& outDb);
	};

} // namespace HistoricalMap
