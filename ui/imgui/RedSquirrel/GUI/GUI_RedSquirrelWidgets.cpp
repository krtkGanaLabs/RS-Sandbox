#include "GUI_RedSquirrelWidgets.h"

#include <algorithm>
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

	bool RailButton(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* tooltip, bool selected)
	{
		const float size = ImGui::GetFrameHeight() * 1.6f;
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const bool clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
		const bool hovered = ImGui::IsItemHovered();
		const ImVec2 max(min.x + size, min.y + size);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		if (selected || hovered)
			drawList->AddRectFilled(min, max, ToU32(theme.Get(selected ? Token::CardEnd : Token::Surface2)), rounding);
		if (selected)
			drawList->AddRectFilled(ImVec2(min.x - 4.0f, min.y + size * 0.25f), ImVec2(min.x - 1.0f, max.y - size * 0.25f),
				ToU32(theme.Get(Token::Accent)), 2.0f);
		const ImVec2 iconSize = ImGui::CalcTextSize(icon);
		drawList->AddText(ImVec2(min.x + (size - iconSize.x) * 0.5f, min.y + (size - iconSize.y) * 0.5f),
			ToU32(theme.Get(selected || hovered ? Token::Text : Token::TextMuted)), icon);
		if (hovered)
			ImGui::SetTooltip("%s", tooltip);
		return clicked;
	}

	bool NavRow(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* label,
		const char* trailing, bool selected, float indent, bool muted)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = ImGui::GetFrameHeight() * 1.15f;
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const bool clicked = ImGui::InvisibleButton(id, ImVec2((std::max)(width, 1.0f), height),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
		const bool hovered = ImGui::IsItemHovered();
		const ImVec2 max(min.x + width, min.y + height);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		if (selected || hovered)
			drawList->AddRectFilled(min, max, ToU32(theme.Get(selected ? Token::CardEnd : Token::Surface2)),
				theme.metrics.Scaled(theme.metrics.radiusMedium));
		const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		float x = min.x + theme.metrics.Space(2) + indent;
		if (icon != nullptr && *icon != '\0')
		{
			drawList->AddText(ImVec2(x, textY), ToU32(theme.Get(muted ? Token::TextMuted : Token::TextSecondary)), icon);
			x += ImGui::GetFontSize() * 1.5f;
		}
		float right = max.x - theme.metrics.Space(2);
		if (trailing != nullptr && *trailing != '\0')
		{
			const float trailingWidth = ImGui::CalcTextSize(trailing).x;
			right -= trailingWidth;
			drawList->AddText(ImVec2(right, textY), ToU32(theme.Get(Token::TextMuted)), trailing);
			right -= theme.metrics.Space(2);
		}
		drawList->PushClipRect(ImVec2(x, min.y), ImVec2((std::max)(x, right), max.y), true);
		drawList->AddText(ImVec2(x, textY), ToU32(theme.Get(muted ? Token::TextMuted : Token::Text)), label);
		drawList->PopClipRect();
		return (clicked && ImGui::IsMouseReleased(ImGuiMouseButton_Left));
	}
}
