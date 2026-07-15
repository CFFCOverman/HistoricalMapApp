#pragma once

// City — a persistent geographic location on the globe. Cities live longer
// than any single civilization; each event usually happens *near* one, and
// each civilization has a capital or two. Cities are searchable and are
// the primary "handles" for cross-linking.

#include <string>
#include <vector>
#include <cmath>
#include <unordered_map>

#include "MapProjection.h"
#include "Provenance.h"

namespace HistoricalMap {

	struct City
	{
		Provenance  Prov;   // M102: curated / ingested / verified
		std::string Name;
		std::string Description;
		LatLon      Location;
		int         FoundedYear = 0;   // 0 or unknown → treat as always-present
		int         EndYear     = 0;   // M164: abandonment year (0 = still exists)
		std::vector<std::string> Keywords;

		// Present-day attributes (M84) — used for label tiering + capital marks.
		std::string Country;
		int         Population = 0;    // people (0 = unknown)
		bool        Capital    = false;
		int         GeonameId  = 0;    // M164: GeoNames id, for the Wikidata join

		// M164: cities whose founding year is unknown (FoundedYear == 0) show
		// for year >= this - recorded-history default until Wikidata enrichment
		// fills a real year. Deep antiquity then shows only researched cities.
		static constexpr int kUnknownFoundedFrom = 1;

		// Was this city standing in `year`? (M99) This drives the timeline: dragging
		// back past a city's founding must drop it from the Cities list, the labels
		// and the globe markers. FoundedYear == 0 means "unknown" — such cities stay
		// visible rather than us inventing a date for them.
		bool ExistsAt(int year) const
		{
			if (FoundedYear != 0)
				return year >= FoundedYear && (EndYear == 0 || year <= EndYear);
			return year >= kUnknownFoundedFrom;                 // unknown -> modern
		}
	};

	class CityDatabase
	{
	public:
		void Set(std::vector<City> cities) { m_Cities = std::move(cities); }
		const std::vector<City>& All() const { return m_Cities; }
		bool Empty() const { return m_Cities.empty(); }

		// Merge in more cities (M84). If a name already exists, enrich it with
		// present-day attributes (population / capital / country) instead of
		// duplicating; otherwise append. Keeps the historical entries' rich
		// keywords while giving them modern tiering data.
		void Add(const std::vector<City>& more)
		{
			for (const auto& c : more)
			{
				City* hit = nullptr;
				for (auto& e : m_Cities)
					if (e.Name == c.Name) { hit = &e; break; }
				if (hit)
				{
					if (hit->Population == 0) hit->Population = c.Population;
					if (!hit->Capital)        hit->Capital    = c.Capital;
					if (hit->Country.empty()) hit->Country    = c.Country;
					// The historical entry's date wins — it's the researched one.
					if (hit->FoundedYear == 0) hit->FoundedYear = c.FoundedYear;
				}
				else
				{
					m_Cities.push_back(c);
				}
			}
		}

		// Bulk-append cities already known to be name-unique vs the current set
		// (M162: the ~30k GeoNames world layer). Skips Add()'s O(n*m) per-item
		// name scan - CitiesWorldLoader dedups against All() before calling this.
		void AppendUnique(std::vector<City>&& more)
		{
			m_Cities.reserve(m_Cities.size() + more.size());
			for (auto& c : more) m_Cities.push_back(std::move(c));
		}

		// M164: apply Wikidata-resolved founding years by GeoNames id. Only
		// fills cities whose year is still unknown - curated years always win.
		void ApplyFoundingYears(const std::unordered_map<int, int>& gidToYear)
		{
			if (gidToYear.empty()) return;
			for (auto& c : m_Cities)
			{
				if (c.FoundedYear != 0 || c.GeonameId == 0) continue;
				auto it = gidToYear.find(c.GeonameId);
				if (it != gidToYear.end() && it->second != 0)
					c.FoundedYear = it->second;
			}
		}

		// Mutable access for in-app edits (M102). Only ever called on ingested
		// records — the UI hides the controls for curated ones — but nothing
		// here enforces that; the caller checks Prov.Editable().
		City* FindMutable(const std::string& name)
		{
			for (auto& c : m_Cities)
				if (c.Name == name) return &c;
			return nullptr;
		}

		bool RemoveByName(const std::string& name)
		{
			for (size_t i = 0; i < m_Cities.size(); ++i)
				if (m_Cities[i].Name == name) { m_Cities.erase(m_Cities.begin() + (long)i); return true; }
			return false;
		}

		// Exact lookup by name (M99).
		const City* Find(const std::string& name) const
		{
			if (name.empty()) return nullptr;
			for (const auto& c : m_Cities)
				if (c.Name == name) return &c;
			return nullptr;
		}

		// Nearest city to a lat/lon within radius (equirectangular degrees).
		const City* Nearest(const LatLon& p, float maxRadiusDeg = 30.0f) const
		{
			const City* best = nullptr;
			float bestD2 = maxRadiusDeg * maxRadiusDeg;
			for (const auto& c : m_Cities)
			{
				const float dLat = c.Location.Latitude  - p.Latitude;
				const float dLon = c.Location.Longitude - p.Longitude;
				const float d2 = dLat * dLat + dLon * dLon;
				if (d2 < bestD2) { bestD2 = d2; best = &c; }
			}
			return best;
		}

		// Same, but only considers cities that existed in `year` (M99). Clicking a
		// spot in 500 BC must not select a city founded in 1886.
		const City* NearestAt(const LatLon& p, int year, float maxRadiusDeg = 30.0f) const
		{
			const City* best = nullptr;
			float bestD2 = maxRadiusDeg * maxRadiusDeg;
			for (const auto& c : m_Cities)
			{
				if (!c.ExistsAt(year)) continue;
				const float dLat = c.Location.Latitude  - p.Latitude;
				const float dLon = c.Location.Longitude - p.Longitude;
				const float d2 = dLat * dLat + dLon * dLon;
				if (d2 < bestD2) { bestD2 = d2; best = &c; }
			}
			return best;
		}

	private:
		std::vector<City> m_Cities;
	};

} // namespace HistoricalMap
