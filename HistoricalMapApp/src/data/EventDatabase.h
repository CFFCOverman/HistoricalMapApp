#pragma once

// HistoricalEvent — a single point-in-time, point-in-space happening
// (Caesar crosses the Rubicon, Constantinople falls, Cai Lun invents
// paper). The event database is independent of the region database:
// events live at lat/lon coordinates and have a year; regions are
// polygons valid over a year range. Click a region → we look up
// events whose location is inside (or near) that region and whose
// year is inside (or near) the current snapshot.
//
// V1 storage model: flat vector + linear scan. Spatial index is a
// roadmap item; we won't need it until events count grows past a few
// thousand.

#include <string>
#include <vector>
#include <cmath>

#include "MapProjection.h"

namespace HistoricalMap {

	struct HistoricalEvent
	{
		std::string Name;
		std::string Description;
		std::string CivName;     // empty == not tied to a specific civ
		LatLon      Location;
		int         Year;        // astronomical (negative == BCE)
	};

	class EventDatabase
	{
	public:
		void Set(std::vector<HistoricalEvent> events) { m_Events = std::move(events); }
		const std::vector<HistoricalEvent>& All() const { return m_Events; }
		bool Empty() const { return m_Events.empty(); }

		// Events near a click point + year. Returns events within
		// `lonLatRadiusDeg` (equirectangular degrees) AND within
		// `yearTolerance` of `year`. Filtered by civ if civName is non-empty.
		std::vector<HistoricalEvent> Nearby(
			const LatLon& center,
			int year,
			float lonLatRadiusDeg = 25.0f,
			int   yearTolerance   = 200,
			const std::string& civName = {}) const
		{
			std::vector<HistoricalEvent> out;
			for (const auto& e : m_Events)
			{
				if (std::abs(e.Year - year) > yearTolerance) continue;
				const float dLat = e.Location.Latitude  - center.Latitude;
				const float dLon = e.Location.Longitude - center.Longitude;
				if (dLat * dLat + dLon * dLon >
				    lonLatRadiusDeg * lonLatRadiusDeg) continue;
				if (!civName.empty() && !e.CivName.empty() && e.CivName != civName)
					continue;
				out.push_back(e);
			}
			return out;
		}

		// Events whose year is within `tolerance` of `year`. Used for the
		// "flash markers on the map at the current year" overlay.
		std::vector<HistoricalEvent> ActiveNear(int year, int tolerance = 15) const
		{
			std::vector<HistoricalEvent> out;
			for (const auto& e : m_Events)
				if (std::abs(e.Year - year) <= tolerance)
					out.push_back(e);
			return out;
		}

	private:
		std::vector<HistoricalEvent> m_Events;
	};

} // namespace HistoricalMap
