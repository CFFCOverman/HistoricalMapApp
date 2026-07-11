#include "Palette.h"

#include <cmath>
#include <cstdint>

namespace HistoricalMap {

	glm::vec3 HSVtoRGB(float h, float s, float v)
	{
		const float c = v * s;
		const float hh = h * 6.0f;
		const float x = c * (1.0f - std::fabs(std::fmod(hh, 2.0f) - 1.0f));
		float r = 0, g = 0, b = 0;
		if      (hh < 1.0f) { r = c; g = x; }
		else if (hh < 2.0f) { r = x; g = c; }
		else if (hh < 3.0f) { g = c; b = x; }
		else if (hh < 4.0f) { g = x; b = c; }
		else if (hh < 5.0f) { r = x; b = c; }
		else                { r = c; b = x; }
		const float m = v - c;
		return { r + m, g + m, b + m };
	}

	glm::vec3 ColorForCiv(const std::string& name)
	{
		// FNV-1a-ish hash → hue in [0,1).
		uint32_t h = 2166136261u;
		for (char c : name) { h ^= (uint8_t)c; h *= 16777619u; }
		const float hue = (h % 1000) / 1000.0f;
		return HSVtoRGB(hue, 0.65f, 1.0f);
	}

} // namespace HistoricalMap
