#include "WikipediaClient.h"

namespace HistoricalMap {

	std::string ExtractWikipediaTitle(const std::string& url)
	{
		static constexpr const char* kMarker = "/wiki/";
		const auto pos = url.find(kMarker);
		if (pos == std::string::npos) return {};
		return url.substr(pos + 6);   // length of "/wiki/"
	}

} // namespace HistoricalMap
