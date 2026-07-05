#pragma once

#include <string>
#include "EventDatabase.h"

namespace HistoricalMap {

	// Load events.geojson (FeatureCollection of Point features). Schema:
	//   { "type": "Feature",
	//     "properties": {
	//       "name": "Caesar crosses the Rubicon",
	//       "year": -49,
	//       "civ":  "Roman Empire",
	//       "description": "..."
	//     },
	//     "geometry": { "type": "Point", "coordinates": [lon, lat] }
	//   }
	class EventLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path, EventDatabase& outDb);
	};

} // namespace HistoricalMap
