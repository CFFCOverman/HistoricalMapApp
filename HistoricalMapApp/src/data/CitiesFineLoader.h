#pragma once

// CitiesFineLoader (M162) — the high-zoom "fine" place layer.
//
// GeoNames cities1000 is ~144k villages/towns (population > 1000) with NO
// population field. It exists only to add detail at the CLOSEST zoom, filling
// the gaps between the ranked 30k-city layer. Kept deliberately lean (no
// Provenance / keywords / description) because there are 144k of them.
//
// TSV format (one place per line; '#' lines are comments):
//     name <TAB> lat <TAB> lon <TAB> cc

#include <string>
#include <vector>
#include <fstream>
#include <cstdlib>
#include <glm/glm.hpp>

#include "MapProjection.h"   // LatLon

namespace HistoricalMap {

	struct FinePlace
	{
		LatLon      Loc;
		glm::vec3   P{ 0.0f };   // cached sphere position (filled after load)
		std::string Name;
	};

	class CitiesFineLoader
	{
	public:
		// Parse the fine TSV into `out`. P is left zero here; the caller fills
		// it via GlobeView::ToSphere so this header needs no globe-view include.
		static bool LoadTsvFile(const std::string& path, std::vector<FinePlace>& out)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in) return false;
			out.clear();
			out.reserve(150000);

			std::string line;
			while (std::getline(in, line))
			{
				if (line.empty() || line[0] == '#') continue;
				if (line.back() == '\r') line.pop_back();   // tolerate CRLF
				if (line.empty()) continue;

				const size_t t1 = line.find('\t');
				if (t1 == std::string::npos) continue;
				const size_t t2 = line.find('\t', t1 + 1);
				if (t2 == std::string::npos) continue;
				const size_t t3 = line.find('\t', t2 + 1);   // cc (optional)
				const size_t lonEnd = (t3 == std::string::npos) ? line.size() : t3;

				FinePlace fp;
				fp.Name = line.substr(0, t1);
				if (fp.Name.empty()) continue;
				fp.Loc.Latitude  = (float)std::atof(line.substr(t1 + 1, t2 - t1 - 1).c_str());
				fp.Loc.Longitude = (float)std::atof(line.substr(t2 + 1, lonEnd - t2 - 1).c_str());
				out.push_back(std::move(fp));
			}
			return true;
		}
	};

} // namespace HistoricalMap
