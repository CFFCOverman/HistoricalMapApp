#pragma once

// AdminLoader — reads assets/data/admin1.geojson (Point features: name,
// country) into an AdminDatabase.

#include <string>
#include "AdminDatabase.h"

namespace HistoricalMap {

	class AdminLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path, AdminDatabase& outDb);
	};

} // namespace HistoricalMap
