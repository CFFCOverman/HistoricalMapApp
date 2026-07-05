#pragma once

// Equirectangular (Plate Carrée) projection.
//
// World convention:
//   The map quad is centered at the origin, sized MapWidth x MapHeight in
//   world units (we use 360 x 180 so 1 world unit == 1 degree).
//   x = longitude  ([-180,  180])
//   y = latitude   ([ -90,   90])
//
// Screen→world is handled by the orthographic camera (see HistoricalMapLayer);
// once we have a world-space point this header turns it into lat/lon.

#include <glm/glm.hpp>

namespace HistoricalMap {

	struct LatLon
	{
		float Latitude;   // degrees, [-90, 90], north positive
		float Longitude;  // degrees, [-180, 180], east positive
	};

	class MapProjection
	{
	public:
		static constexpr float MapWidth  = 360.0f;
		static constexpr float MapHeight = 180.0f;

		// World-space point on the map quad → lat/lon.
		static LatLon WorldToLatLon(const glm::vec2& world)
		{
			return { world.y, world.x };
		}

		// Lat/lon → world-space point (useful for placing markers).
		static glm::vec2 LatLonToWorld(const LatLon& ll)
		{
			return { ll.Longitude, ll.Latitude };
		}

		// True if a world-space point is on the map (vs. clicked empty space).
		static bool IsOnMap(const glm::vec2& world)
		{
			return world.x >= -180.0f && world.x <= 180.0f
				&& world.y >=  -90.0f && world.y <=  90.0f;
		}
	};

} // namespace HistoricalMap
