#pragma once

// PlateDatabase — tectonic plates as a globe layer.
//
// Two display layers:
//   1. "Now"   — today's plate boundaries, bright outlines.
//   2. "Drift" — where each plate sat N million years ago, approximated by
//                linearly rewinding a per-plate drift vector (deg/Myr,
//                derived from present-day GPS plate velocities). Rendered
//                as a tinted translucent ghost so past vs present is
//                unmistakable.
//
// Honesty note: real paleogeography is rotation about Euler poles with
// changing velocities; linear extrapolation is a classroom simplification
// and clearly labeled as such in the UI. Over the app's historical
// timeline (±5000 years) real drift is only metres — invisible — which is
// why the deep-time slider uses millions of years.

#include <string>
#include <vector>

#include "MapProjection.h"
#include "Triangulate.h"

namespace HistoricalMap {

	struct TectonicPlate
	{
		std::string Name;
		std::string Description;
		float DriftLonDegPerMyr = 0.0f;   // eastward positive
		float DriftLatDegPerMyr = 0.0f;   // northward positive
		std::vector<LatLon> Ring;         // simplified boundary outline
		std::vector<LatLon> Triangles;    // cached fill triangulation

		void RecomputeTriangles()
		{
			Triangles.clear();
			Triangulate::EarClip(Ring, Triangles);
		}

		// Boundary point rewound `maAgo` million years (linear approximation).
		LatLon RewindPoint(const LatLon& p, float maAgo) const
		{
			LatLon out;
			out.Latitude  = p.Latitude  - DriftLatDegPerMyr * maAgo;
			out.Longitude = p.Longitude - DriftLonDegPerMyr * maAgo;
			if (out.Latitude >  89.0f) out.Latitude =  89.0f;
			if (out.Latitude < -89.0f) out.Latitude = -89.0f;
			// Longitude is fed to sin/cos on the globe, so no wrap needed.
			return out;
		}
	};

	class PlateLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path,
		                            std::vector<TectonicPlate>& outPlates);
	};

} // namespace HistoricalMap
