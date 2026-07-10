#pragma once

// AdminDatabase (M90) — first-level administrative divisions (provinces /
// states / regions). A mid-zoom LOD tier between countries and cities. Point
// features only (label centroids); no polygons yet.

#include <string>
#include <vector>

#include "MapProjection.h"

namespace HistoricalMap {

	struct AdminDiv
	{
		std::string Name;
		std::string Country;
		LatLon      Location;
	};

	class AdminDatabase
	{
	public:
		void Set(std::vector<AdminDiv> v) { m_Divs = std::move(v); }
		const std::vector<AdminDiv>& All() const { return m_Divs; }
		bool Empty() const { return m_Divs.empty(); }

	private:
		std::vector<AdminDiv> m_Divs;
	};

} // namespace HistoricalMap
