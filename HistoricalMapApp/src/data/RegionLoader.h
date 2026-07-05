#pragma once

// Load a GeoJSON FeatureCollection into a RegionDatabase.
//
// We parse with yaml-cpp because JSON is valid YAML and yaml-cpp is already
// vendored by Hazel — no extra dependency.
//
// Expected schema (per feature):
//   {
//     "type": "Feature",
//     "properties": {
//       "name": "...",
//       "startYear": -27,   // astronomical convention
//       "endYear":   476,
//       "summary": "...",
//       "wikipedia": "https://..."
//     },
//     "geometry": {
//       "type": "Polygon",
//       "coordinates": [ [ [lon, lat], [lon, lat], ... ] ]
//     }
//   }
//
// Only "Polygon" geometries are read in M2; "MultiPolygon" is a roadmap item.

#include <string>
#include "RegionDatabase.h"

namespace HistoricalMap {

	class RegionLoader
	{
	public:
		// Parse the file at `path`. Returns true on success, false on any
		// failure (file missing, malformed JSON, no Polygon features).
		// Errors are logged via HZ_WARN; the database is left untouched on failure.
		// merge = true appends to the database instead of replacing it,
		// skipping names that already exist (M63: world country layer).
		static bool LoadGeoJsonFile(const std::string& path, RegionDatabase& outDb,
		                            bool merge = false);
	};

} // namespace HistoricalMap
