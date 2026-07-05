#pragma once

// RegionDatabase — time-varying polygon regions.
//
// M3 model:
//   Civilization              ← stable metadata (name, summary, wiki)
//     └── RegionSnapshot[]    ← one polygon per [startYear, endYear] window
//
// Each GeoJSON Feature in regions.geojson corresponds to one Snapshot.
// Features sharing a `name` property are merged into one Civilization at
// load time. The year slider picks each civ's "active" snapshot — its
// shape can change across centuries.
//
// Lookup(point, year):
//   For each civ, find the snapshot whose [start,end] covers `year`. If
//   that snapshot contains the point, return {civ, snapshot}. First match
//   wins; the loader does not currently sort.
//
// Upgrade path:
//   - MultiPolygon + holes (multiple rings per snapshot).
//   - Spatial index when civ count grows.
//   - Interpolated polygons between snapshots for smooth border morphs.

#include <string>
#include <vector>
#include <optional>

#include "MapProjection.h"
#include "Polygon.h"
#include "Triangulate.h"

namespace HistoricalMap {

	struct RegionSnapshot
	{
		int StartYear = 0;   // astronomical: negative == BCE
		int EndYear   = 0;
		// Multi-ring outline. Each entry is one outer ring (a Polygon part of
		// a MultiPolygon, or just the single ring of a Polygon). Holes are a
		// future addition.
		std::vector<std::vector<LatLon>> Rings;
		BoundingBox BBox{};   // union bbox across all rings

		// Cached triangulation across all rings — 3 vertices per triangle.
		// Filled by RecomputeTriangles() at load time; used for solid fills.
		std::vector<LatLon> Triangles;

		void RecomputeTriangles()
		{
			Triangles.clear();
			for (const auto& r : Rings)
				Triangulate::EarClip(r, Triangles);
		}

		void RecomputeBBox()
		{
			BBox = BoundingBox{};
			if (Rings.empty()) return;
			BBox = Polygon::ComputeBBox(Rings.front());
			for (size_t i = 1; i < Rings.size(); ++i)
			{
				const auto rb = Polygon::ComputeBBox(Rings[i]);
				BBox.MinLat = std::min(BBox.MinLat, rb.MinLat);
				BBox.MinLon = std::min(BBox.MinLon, rb.MinLon);
				BBox.MaxLat = std::max(BBox.MaxLat, rb.MaxLat);
				BBox.MaxLon = std::max(BBox.MaxLon, rb.MaxLon);
			}
		}

		bool ActiveAt(int year) const
		{
			return year >= StartYear && year <= EndYear;
		}

		bool ContainsPoint(const LatLon& p) const
		{
			if (!BBox.Contains(p)) return false;
			// Any ring containing the point wins (holes-not-supported approximation).
			for (const auto& r : Rings)
				if (Polygon::Contains(r, p)) return true;
			return false;
		}
	};

	struct Civilization
	{
		std::string Name;
		std::string Summary;
		std::string WikipediaUrl;
		std::vector<RegionSnapshot> Snapshots;
		// Other civilizations that come up in this one's history. Rendered as
		// clickable navigation chips in the info window.
		std::vector<std::string> Mentions;

		// Find the snapshot whose window covers `year`. Returns nullptr if
		// the civ has no presence at that year (e.g. between dynasties).
		const RegionSnapshot* SnapshotAt(int year) const
		{
			for (const auto& s : Snapshots)
				if (s.ActiveAt(year)) return &s;
			return nullptr;
		}

		// Min start / max end across snapshots (lifetime envelope).
		int FirstYear() const
		{
			int y = 0; bool init = false;
			for (const auto& s : Snapshots)
				if (!init || s.StartYear < y) { y = s.StartYear; init = true; }
			return y;
		}
		int LastYear() const
		{
			int y = 0; bool init = false;
			for (const auto& s : Snapshots)
				if (!init || s.EndYear > y) { y = s.EndYear; init = true; }
			return y;
		}
	};

	// Result of a click hit-test.
	struct LookupResult
	{
		Civilization     Civ;          // copy — UI keeps it until next click
		RegionSnapshot   Snapshot;     // the snapshot that contained the click
	};

	class RegionDatabase
	{
	public:
		RegionDatabase() = default;

		void Set(std::vector<Civilization> civs) { m_Civs = std::move(civs); }
		const std::vector<Civilization>& All() const { return m_Civs; }
		bool Empty() const { return m_Civs.empty(); }

		// Merge (M63): append civilizations from a second source (e.g. the
		// generated country-level world file). Names already present keep
		// their curated entry; the incoming duplicate is dropped.
		void Merge(std::vector<Civilization> civs)
		{
			for (auto& c : civs)
			{
				bool exists = false;
				for (const auto& have : m_Civs)
					if (have.Name == c.Name) { exists = true; break; }
				if (!exists)
					m_Civs.push_back(std::move(c));
			}
		}

		// Click hit-test: first civ whose active snapshot contains `point`.
		std::optional<LookupResult> Lookup(const LatLon& point, int year) const
		{
			for (const auto& c : m_Civs)
				if (const RegionSnapshot* s = c.SnapshotAt(year))
					if (s->ContainsPoint(point))
						return LookupResult{ c, *s };
			return std::nullopt;
		}

		// For rendering — pointers borrow into m_Civs; valid while DB lives.
		struct Active { const Civilization* Civ; const RegionSnapshot* Snap; };
		std::vector<Active> ActiveAt(int year) const
		{
			std::vector<Active> out;
			for (const auto& c : m_Civs)
				if (const RegionSnapshot* s = c.SnapshotAt(year))
					out.push_back({ &c, s });
			return out;
		}

	private:
		std::vector<Civilization> m_Civs;
	};

} // namespace HistoricalMap

