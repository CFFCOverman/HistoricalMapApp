#pragma once

// Palette — per-civilization colour helpers extracted from HistoricalMapLayer
// (decoupling 阶段一:共享给渲染方法,解锁把 RenderGlobe/labels 搬出 god-file)。

#include <glm/glm.hpp>
#include <string>

namespace HistoricalMap {

	glm::vec3 HSVtoRGB(float h, float s, float v);
	glm::vec3 ColorForCiv(const std::string& name);

} // namespace HistoricalMap
