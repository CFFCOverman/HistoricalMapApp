#pragma once

// Country — present-day country facts (M85). A static baseline of geography,
// people, politics, and economy for each modern sovereign state, shown when a
// present-day country is selected. The LLM layer can enrich this on demand.

#include <string>
#include <vector>
#include <cctype>

#include "MapProjection.h"

namespace HistoricalMap {

	struct Country
	{
		std::string Name;
		std::string Capital;
		long long   Population = 0;
		long long   AreaKm2    = 0;
		std::string Region;
		std::string Government;
		std::string Currency;
		std::vector<std::string> Languages;
		LatLon      Location;      // representative point (near capital/centroid)
		int         StartYear = 0; // M170: polity span; 0/0 = timeless present-day country
		int         EndYear   = 0;
		bool        FromAi    = false; // lens-ingested polity (vs curated present-day)

		// Timeless present-day countries (0,0) always exist; lens polities with a
		// span exist only within [StartYear, EndYear] (EndYear 0 = still ongoing).
		bool ExistsAt(int year) const
		{
			if (StartYear == 0 && EndYear == 0) return true;
			return year >= StartYear && (EndYear == 0 || year <= EndYear);
		}
	};

	class CountryDatabase
	{
	public:
		void Set(std::vector<Country> v) { m_Countries = std::move(v); }
		const std::vector<Country>& All() const { return m_Countries; }
		bool Empty() const { return m_Countries.empty(); }

		// M167: append (idempotent by name) - for lens-ingested countries/polities.
		int Append(const std::vector<Country>& more)
		{
			int added = 0;
			for (const auto& c : more)
			{
				bool dup = false;
				for (const auto& have : m_Countries)
					if (have.Name == c.Name) { dup = true; break; }
				if (!dup) { m_Countries.push_back(c); ++added; }
			}
			return added;
		}

		// Nearest country centroid to a lat/lon within a radius (equirectangular
		// degrees). Used to resolve a globe click to a present-day country even
		// when no historical polity covers that year.
		const Country* Nearest(const LatLon& p, float maxRadiusDeg = 15.0f) const
		{
			const Country* best = nullptr;
			float bestD2 = maxRadiusDeg * maxRadiusDeg;
			for (const auto& c : m_Countries)
			{
				const float dLat = c.Location.Latitude  - p.Latitude;
				const float dLon = c.Location.Longitude - p.Longitude;
				const float d2 = dLat * dLat + dLon * dLon;
				if (d2 < bestD2) { bestD2 = d2; best = &c; }
			}
			return best;
		}

		// Case-insensitive lookup by name (exact, then loose contains). Returns
		// nullptr if nothing matches. Used to attach facts to a selected polity.
		const Country* Find(const std::string& name) const
		{
			if (name.empty() || m_Countries.empty()) return nullptr;
			const std::string q = Lower(name);
			for (const auto& c : m_Countries)
				if (Lower(c.Name) == q) return &c;
			for (const auto& c : m_Countries)
			{
				const std::string cn = Lower(c.Name);
				if (cn.find(q) != std::string::npos || q.find(cn) != std::string::npos)
					return &c;
			}
			return nullptr;
		}

	private:
		static std::string Lower(const std::string& s)
		{
			std::string o = s;
			for (char& ch : o) ch = (char)std::tolower((unsigned char)ch);
			return o;
		}
		std::vector<Country> m_Countries;
	};

} // namespace HistoricalMap
