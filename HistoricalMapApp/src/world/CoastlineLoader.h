#pragma once

// Coastlines — simplified continent outlines used to give the globe
// geographic context. Polylines, no winding meaning, no fill.

#include <string>
#include <vector>
#include "MapProjection.h"

namespace HistoricalMap {

	struct Coastline
	{
		std::string Name;
		std::vector<LatLon> Points;
	};

	class CoastlineLoader
	{
	public:
		// Reads LineString and MultiLineString features. Returns true if at
		// least one polyline was parsed.
		static bool LoadGeoJsonFile(const std::string& path,
		                            std::vector<Coastline>& outLines);
	};

} // namespace HistoricalMap
