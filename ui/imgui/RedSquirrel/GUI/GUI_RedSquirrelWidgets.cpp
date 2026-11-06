#include "GUI_RedSquirrelWidgets.h"

namespace redsquirrel
{
	void StatusDot(const RedSquirrelTheme& theme, StatusState state, const char* tooltip)
	{
		const float radius = theme.metrics.Scaled(4.5f);
		const ImVec2 size(radius * 2.0f + theme.metrics.Space(1), ImGui::GetFrameHeight());
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::Dummy(size);
		if (tooltip != nullptr && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);

		const Rgba& surface = theme.Get(Token::Surface0);
		Rgba color = theme.Get(Token::TextMuted);
		if (state == StatusState::Ready)
			color = theme.Get(Token::Success);
		else if (state == StatusState::Failed)
			color = theme.Get(Token::Error);
		else if (state == StatusState::Checking)
			color = theme.Get(Token::Info);

		const float pulse = PulseFactor(theme.metrics, state == StatusState::Checking, ImGui::GetTime());
		const ImVec2 center(origin.x + radius, origin.y + size.y * 0.5f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		if (state == StatusState::Ready)   // soft glow: two wider rings mixed into the surface
		{
			drawList->AddCircleFilled(center, radius * 2.2f, ToU32(Mix(surface, color, 0.10f)));
			drawList->AddCircleFilled(center, radius * 1.6f, ToU32(Mix(surface, color, 0.22f)));
		}
		drawList->AddCircleFilled(center, radius, Pulsed(color, surface, pulse));
	}

	bool IconButton(const char* id, const char* icon, const char* tooltip)
	{
		ImGui::PushID(id);
		const bool pressed = ImGui::SmallButton(icon);
		if (tooltip != nullptr && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", tooltip);
		ImGui::PopID();
		return pressed;
	}

	void Pill(const RedSquirrelTheme& theme, const PillColors& colors, const char* text, bool busy)
	{
		const ImVec2 textSize = ImGui::CalcTextSize(text);
		const float paddingX = theme.metrics.Space(3);
		const float height = ImGui::GetFrameHeight();
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 size(textSize.x + paddingX * 2.0f, height);
		ImGui::Dummy(size);

		const float pulse = PulseFactor(theme.metrics, busy, ImGui::GetTime());
		const Rgba& surface = theme.Get(Token::Surface0);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 max(origin.x + size.x, origin.y + size.y);
		GradientRoundRect(drawList, origin, max, height * 0.5f, Pulsed(colors.fillStart, surface, pulse),
			Pulsed(colors.fillEnd, surface, pulse), ToU32(colors.border));
		drawList->AddText(ImVec2(origin.x + paddingX, origin.y + (height - textSize.y) * 0.5f),
			ToU32(colors.text), text);
	}
}
