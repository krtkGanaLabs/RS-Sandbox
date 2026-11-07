#include "GUI_RedSquirrelWidgets.h"

#include <vector>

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

	namespace
	{
		struct CardFrame
		{
			ImVec2 origin;
			float width = 0.0f;
			float padding = 0.0f;
		};
		std::vector<CardFrame> openCards;   // UI thread only
	}

	void BeginCard(const RedSquirrelTheme& theme)
	{
		const CardFrame frame{ ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail().x, theme.metrics.Space(3) };
		openCards.push_back(frame);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->ChannelsSplit(2);
		drawList->ChannelsSetCurrent(1);
		ImGui::SetCursorScreenPos(ImVec2(frame.origin.x + frame.padding, frame.origin.y + frame.padding));
		ImGui::BeginGroup();
		ImGui::PushItemWidth(frame.width - frame.padding * 2.0f);
	}

	void EndCard(const RedSquirrelTheme& theme)
	{
		ImGui::PopItemWidth();
		ImGui::EndGroup();
		const CardFrame frame = openCards.back();
		openCards.pop_back();
		const ImVec2 max(frame.origin.x + frame.width, ImGui::GetItemRectMax().y + frame.padding);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->ChannelsSetCurrent(0);
		GradientRoundRect(drawList, frame.origin, max, theme.metrics.Scaled(theme.metrics.radiusLarge),
			ToU32(theme.Get(Token::CardStart)), ToU32(theme.Get(Token::CardEnd)), ToU32(theme.Get(Token::Border)));
		drawList->ChannelsMerge();
		ImGui::SetCursorScreenPos(ImVec2(frame.origin.x, max.y));
		ImGui::Dummy(ImVec2(frame.width, theme.metrics.Space(2)));
	}

	float CardInnerWidth()
	{
		return (openCards.empty() ? ImGui::GetContentRegionAvail().x : openCards.back().width - openCards.back().padding * 2.0f);
	}
}
