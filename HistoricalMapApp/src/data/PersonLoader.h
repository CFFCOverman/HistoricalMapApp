#pragma once
#include <string>
#include "PersonDatabase.h"

namespace HistoricalMap {
	class PersonLoader
	{
	public:
		static bool LoadGeoJsonFile(const std::string& path, PersonDatabase& outDb);
	};
}
