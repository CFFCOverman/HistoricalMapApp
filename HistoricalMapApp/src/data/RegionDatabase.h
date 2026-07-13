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
#include <unordered_set>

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
		// Enrichment (M67): true once the world-enrichment job has tried this
		// polity — even if Wikipedia had no article (so Summary stays empty).
		// Prevents the Information window from re-fetching a known-empty polity
		// on every click, and keeps completeness stats honest.
		bool EnrichmentAttempted = false;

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
			// M155: O(n) dedup via a name set (was O(n^2) - 6M string compares
			// for the 2473-polity world layer).
			std::unordered_set<std::string> have;
			have.reserve(m_Civs.size() + civs.size());
			for (const auto& c : m_Civs) have.insert(c.Name);
			for (auto& c : civs)
				if (have.insert(c.Name).second)   // newly inserted => not a dup
					m_Civs.push_back(std::move(c));
		}

		// M155: move the whole civ list out (used to hand a worker-parsed layer
		// to the main thread without a deep copy).
		std::vector<Civilization> Extract() { return std::move(m_Civs); }

		// Enrichment (M67): fill a civ's empty metadata from the world-
		// enrichment cache / live Wikipedia fetch. Curated fields always win —
		// only empty Summary / WikipediaUrl / Mentions are populated, so the
		// 25 hand-authored civilizations are never overwritten. Returns true
		// if a matching civ was found (whether or not anything changed).
		bool ApplyEnrichment(const std::string& name,
		                     const std::string& summary,
		                     const std::string& wikipedia,
		                     const std::vector<std::string>& mentions)
		{
			for (auto& c : m_Civs)
			{
				if (c.Name != name) continue;
				if (c.Summary.empty()      && !summary.empty())   c.Summary      = summary;
				if (c.WikipediaUrl.empty() && !wikipedia.empty()) c.WikipediaUrl = wikipedia;
				if (c.Mentions.empty()     && !mentions.empty())  c.Mentions     = mentions;
				c.EnrichmentAttempted = true;   // recorded even if no article was found
				return true;
			}
			return false;
		}

		// Names of civilizations still worth fetching — no summary yet AND not
		// already attempted (so known-empty polities aren't retried forever).
		std::vector<std::string> NamesNeedingEnrichment() const
		{
			std::vector<std::string> out;
			for (const auto& c : m_Civs)
				if (c.Summary.empty() && !c.EnrichmentAttempted)
					out.push_back(c.Name);
			return out;
		}

		// Completeness snapshot for the Settings panel.
		struct Stats
		{
			int Total          = 0;   // all civilizations (curated + world)
			int WithSummary    = 0;   // have a non-empty description
			int AttemptedEmpty = 0;   // tried, but Wikipedia had no article
			int Remaining      = 0;   // not yet attempted
		};
		Stats ComputeStats() const
		{
			Stats s;
			s.Total = (int)m_Civs.size();
			for (const auto& c : m_Civs)
			{
				if (!c.Summary.empty())         ++s.WithSummary;
				else if (c.EnrichmentAttempted) ++s.AttemptedEmpty;
				else                            ++s.Remaining;
			}
			return s;
		}

		// Every civilization name — the vocabulary the enrichment job scans
		// summaries against to discover "Related" mentions.
		std::vector<std::string> AllNames() const
		{
			std::vector<std::string> out;
			out.reserve(m_Civs.size());
			for (const auto& c : m_Civs) out.push_back(c.Name);
			return out;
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

