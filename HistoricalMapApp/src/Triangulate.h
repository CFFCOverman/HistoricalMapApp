#pragma once

// Triangulate — ear-clipping triangulation of a simple polygon ring in
// lat/lon space (lon = x, lat = y). O(n^2), which is fine for our
// hand-curated empire outlines (tens of vertices per ring).
//
// Output: a flat list of vertices, 3 per triangle.
//
// Robustness notes:
//   - A closing duplicate vertex (first == last) is dropped.
//   - Winding is normalized to CCW before clipping.
//   - Collinear/degenerate vertices are clipped unconditionally.
//   - If no ear is found (self-intersecting input), we clip the current
//     candidate anyway so we always terminate; the result degrades
//     gracefully instead of hanging.

#include <vector>
#include <cmath>
#include <utility>

#include "MapProjection.h"

namespace HistoricalMap {
namespace Triangulate {

	inline float Cross(const LatLon& a, const LatLon& b, const LatLon& c)
	{
		return (b.Longitude - a.Longitude) * (c.Latitude  - a.Latitude)
		     - (b.Latitude  - a.Latitude)  * (c.Longitude - a.Longitude);
	}

	inline bool PointInTriangle(const LatLon& p,
	                            const LatLon& a, const LatLon& b, const LatLon& c)
	{
		const float d0 = Cross(a, b, p);
		const float d1 = Cross(b, c, p);
		const float d2 = Cross(c, a, p);
		const bool hasNeg = (d0 < 0.0f) || (d1 < 0.0f) || (d2 < 0.0f);
		const bool hasPos = (d0 > 0.0f) || (d1 > 0.0f) || (d2 > 0.0f);
		return !(hasNeg && hasPos);
	}

	// Ear-clip `ring` into triangles; appends 3 vertices per triangle to `out`.
	inline void EarClip(const std::vector<LatLon>& ring, std::vector<LatLon>& out)
	{
		std::vector<LatLon> pts = ring;

		// Drop the closing duplicate if present.
		if (pts.size() >= 2)
		{
			const LatLon& f = pts.front();
			const LatLon& l = pts.back();
			if (std::fabs(f.Latitude - l.Latitude) < 1e-7f &&
			    std::fabs(f.Longitude - l.Longitude) < 1e-7f)
				pts.pop_back();
		}
		if (pts.size() < 3) return;

		// Normalize winding to CCW (positive signed area).
		float area2 = 0.0f;
		for (size_t i = 0, n = pts.size(); i < n; ++i)
		{
			const LatLon& a = pts[i];
			const LatLon& b = pts[(i + 1) % n];
			area2 += a.Longitude * b.Latitude - b.Longitude * a.Latitude;
		}
		if (area2 < 0.0f)
			for (size_t i = 0, j = pts.size() - 1; i < j; ++i, --j)
				std::swap(pts[i], pts[j]);

		std::vector<size_t> idx(pts.size());
		for (size_t i = 0; i < idx.size(); ++i) idx[i] = i;

		size_t guard = 0;  // forces progress on pathological input
		while (idx.size() > 3)
		{
			bool clipped = false;
			const size_t n = idx.size();
			for (size_t i = 0; i < n; ++i)
			{
				const size_t iPrev = idx[(i + n - 1) % n];
				const size_t iCur  = idx[i];
				const size_t iNext = idx[(i + 1) % n];
				const LatLon& a = pts[iPrev];
				const LatLon& b = pts[iCur];
				const LatLon& c = pts[iNext];

				const float cr = Cross(a, b, c);
				if (cr < 0.0f) continue;             // reflex vertex — not an ear
				if (cr < 1e-9f)                       // collinear — clip it away
				{
					idx.erase(idx.begin() + (long)i);
					clipped = true;
					break;
				}

				// No other ring vertex may sit inside the candidate ear.
				bool contains = false;
				for (size_t k = 0; k < n; ++k)
				{
					const size_t iK = idx[k];
					if (iK == iPrev || iK == iCur || iK == iNext) continue;
					if (PointInTriangle(pts[iK], a, b, c)) { contains = true; break; }
				}
				if (contains) continue;

				out.push_back(a);
				out.push_back(b);
				out.push_back(c);
				idx.erase(idx.begin() + (long)i);
				clipped = true;
				break;
			}
			if (!clipped)
			{
				// Self-intersecting input: clip vertex 1 unconditionally so we
				// terminate. Visual result degrades gracefully.
				if (++guard > pts.size() * 2) break;
				out.push_back(pts[idx[0]]);
				out.push_back(pts[idx[1]]);
				out.push_back(pts[idx[2]]);
				idx.erase(idx.begin() + 1);
			}
		}
		if (idx.size() == 3)
		{
			out.push_back(pts[idx[0]]);
			out.push_back(pts[idx[1]]);
			out.push_back(pts[idx[2]]);
		}
	}

} // namespace Triangulate
} // namespace HistoricalMap
