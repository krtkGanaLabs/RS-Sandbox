#pragma once

#include "imgui.h"
#include "RedSquirrelCapabilities.h"

namespace redsquirrel
{
	// A control that needs a model or a remote provider: shown always, greyed with the table's reason when it is off.
	//   BeginGreyed(state); ... controls ...; EndGreyed(state);   // the tooltip belongs to the last item drawn
	// The caller still checks state.allowed before it runs the action, so a click that slips through does nothing.
	inline void BeginGreyed(const FeatureState& state)
	{
		ImGui::BeginDisabled(!state.allowed);
	}

	inline void EndGreyed(const FeatureState& state)
	{
		ImGui::EndDisabled();
		if (!state.allowed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("%s", state.reason);
	}
}
