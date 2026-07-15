#pragma once

// CitiesWorldLoader (M162) — fast loader for the bulk world-cities layer.
//
// The GeoNames world layer is ~30k cities (population > 15000). Routing that
// through the yaml-cpp GeoJSON path would freeze the loading screen (yaml-cpp
// is the same slow parser the async region-world work was built to avoid), so
// this layer ships as a compact TSV and is parsed here with plain string ops:
// tens of thousands of rows in a few milliseconds, fast enough to load inline.
//
// TSV format (one city per line; lines starting with '#' are comments):
//     name <TAB> lat <TAB> lon <TAB> population <TAB> capital(0|1) <TAB> country
//
// Names already present in `db` (the curated cities.geojson / cities_modern
// layers, which load first) are skipped, so the researched entries always win.

#include <string>
#include <vector>
#include <fstream>
#include <unordered_set>
#include <cstdlib>

#include "CityDatabase.h"

namespace HistoricalMap {

	class CitiesWorldLoader
	{
	public:
		// Append the world layer to `db`. Returns the number of NEW cities added
		// (curated names, and any duplicate names within the file, are skipped).
		static int LoadTsvFile(const std::string& path, CityDatabase& db)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in) return 0;

			// Everything already loaded wins a name collision.
			std::unordered_set<std::string> seen;
			seen.reserve(db.All().size() * 2 + 64);
			for (const auto& c : db.All()) seen.insert(c.Name);

			std::vector<City> add;
			add.reserve(32768);

			std::string line;
			while (std::getline(in, line))
			{
				if (line.empty() || line[0] == '#') continue;
				if (line.back() == '\r') line.pop_back();   // tolerate CRLF
				if (line.empty()) continue;

				// Split into up to 7 tab-separated fields.
				std::string f[7];
				int nf = 0;
				size_t start = 0;
				for (int i = 0; i < 7; ++i)
				{
					const size_t tab = (i < 6) ? line.find('\t', start)
					                            : std::string::npos;
					if (tab == std::string::npos)
					{
						f[i] = line.substr(start);
						nf = i + 1;
						break;
					}
					f[i] = line.substr(start, tab - start);
					start = tab + 1;
					nf = i + 1;
				}
				if (nf < 5) continue;                 // need name..capital at least
				if (f[0].empty()) continue;
				if (!seen.insert(f[0]).second) continue;   // duplicate name: skip

				City c;
				c.Prov.Source        = "GeoNames";   // attribution only (read-only)
				c.Name               = f[0];
				c.Location.Latitude  = (float)std::atof(f[1].c_str());
				c.Location.Longitude = (float)std::atof(f[2].c_str());
				c.FoundedYear        = 0;             // unknown -> always-present
				c.Population         = std::atoi(f[3].c_str());
				c.Capital            = (f[4] == "1");
				if (nf >= 6) c.Country = f[5];
				if (nf >= 7) c.GeonameId = std::atoi(f[6].c_str());
				add.push_back(std::move(c));
			}

			const int n = (int)add.size();
			db.AppendUnique(std::move(add));
			return n;
		}
	};

} // namespace HistoricalMap
