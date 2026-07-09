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
	};

	class CountryDatabase
	{
	public:
		void Set(std::vector<Country> v) { m_Countries = std::move(v); }
		const std::vector<Country>& All() const { return m_Countries; }
		bool Empty() const { return m_Countries.empty(); }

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
