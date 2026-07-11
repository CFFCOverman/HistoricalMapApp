#pragma once

// UiHelpers — shared ImGui helpers extracted from HistoricalMapLayer.cpp
// (decoupling 阶段一:把 file-local static 辅助函数抽成共享 TU,解锁把 panel 搬出 god-file)。
//
// UiBeginDisabled / UiEndDisabled: a pre-1.80 ImGui shim for disabled widgets.
// If Hazel's ImGui is ever bumped past 1.80 these can be deleted and the call
// sites renamed back to ImGui::BeginDisabled / ImGui::EndDisabled.

namespace HistoricalMap {

	void UiBeginDisabled();
	void UiEndDisabled();

} // namespace HistoricalMap
