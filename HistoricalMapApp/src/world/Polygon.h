#pragma once

// 2D polygon utilities operating in lat/lon space.
//
// We treat (longitude, latitude) as (x, y). For point-in-polygon we use the
// classic even-odd ray-cast: shoot a ray east from the test point and count
// how many edges it crosses. Vertices must form a closed ring (first == last
// is OK; we handle both).
//
// Antimeridian (180/-180 wrap) is NOT handled — polygons that cross it should
// be split into two rings at load time. None of our V1 seed empires cross it.

#include <vector>
#include <limits>
#include <algorithm>

#include "MapProjection.h"

namespace HistoricalMap {

	struct BoundingBox
	{
		float MinLat = 0.0f, MaxLat = 0.0f;
		float MinLon = 0.0f, MaxLon = 0.0f;

		bool Contains(const LatLon& p) const
		{
			return p.Latitude  >= MinLat && p.Latitude  <= MaxLat
				&& p.Longitude >= MinLon && p.Longitude <= MaxLon;
		}
	};

	class Polygon
	{
	public:
		// Ray-cast point-in-polygon. O(n).
		static bool Contains(const std::vector<LatLon>& poly, const LatLon& p)
		{
			const size_t n = poly.size();
			if (n < 3) return false;

			bool inside = false;
			for (size_t i = 0, j = n - 1; i < n; j = i++)
			{
				const LatLon& a = poly[i];
				const LatLon& b = poly[j];

				const bool straddlesY =
					(a.Latitude > p.Latitude) != (b.Latitude > p.Latitude);
				if (!straddlesY) continue;

				const float xIntersect = a.Longitude +
					(p.Latitude - a.Latitude) *
					(b.Longitude - a.Longitude) /
					(b.Latitude  - a.Latitude);

				if (p.Longitude < xIntersect)
					inside = !inside;
			}
			return inside;
		}

		// Axis-aligned bounding box in lat/lon.
		static BoundingBox ComputeBBox(const std::vector<LatLon>& poly)
		{
			BoundingBox bb;
			bb.MinLat = bb.MinLon =  std::numeric_limits<float>::infinity();
			bb.MaxLat = bb.MaxLon = -std::numeric_limits<float>::infinity();
			for (const auto& v : poly)
			{
				bb.MinLat = std::min(bb.MinLat, v.Latitude);
				bb.MaxLat = std::max(bb.MaxLat, v.Latitude);
				bb.MinLon = std::min(bb.MinLon, v.Longitude);
				bb.MaxLon = std::max(bb.MaxLon, v.Longitude);
			}
			return bb;
		}
	};

} // namespace HistoricalMap
