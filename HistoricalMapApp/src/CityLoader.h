#pragma once
#include <string>
#include "CityDatabase.h"

namespace HistoricalMap {
	class CityLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path, CityDatabase& outDb);
	};
}
