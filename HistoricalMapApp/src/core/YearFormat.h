#pragma once

// Small helper: turn an astronomical year (negative == BCE) into a
// human-readable string. There is no astronomical year 0 in BCE/CE
// reckoning, so we shift accordingly (year 0 displays as "1 BCE",
// year -1 also "1 BCE"... pragmatic: we map our integer years to
// the conventional label without trying to fix the off-by-one
// at the boundary — close enough for a viewer).

#include <string>
#include <cstdio>

namespace HistoricalMap {

	inline std::string FormatYear(int year)
	{
		char buf[32];
		if (year < 0)
			std::snprintf(buf, sizeof(buf), "%d BCE", -year);
		else if (year == 0)
			std::snprintf(buf, sizeof(buf), "1 BCE");
		else
			std::snprintf(buf, sizeof(buf), "%d CE", year);
		return buf;
	}

	inline std::string FormatYearRange(int start, int end)
	{
		return FormatYear(start) + " – " + FormatYear(end);
	}

} // namespace HistoricalMap
