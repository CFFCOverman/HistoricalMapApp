#include "UiHelpers.h"

#include <imgui.h>
#include <imgui_internal.h>   // PushItemFlag / ImGuiItemFlags_Disabled

namespace HistoricalMap {

	void UiBeginDisabled()
	{
		ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
		ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
	}

	void UiEndDisabled()
	{
		ImGui::PopStyleVar();
		ImGui::PopItemFlag();
	}

} // namespace HistoricalMap
