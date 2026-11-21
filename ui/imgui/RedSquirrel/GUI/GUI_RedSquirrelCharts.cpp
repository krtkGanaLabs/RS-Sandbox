#include "GUI_RedSquirrelCharts.h"

#include <algorithm>
#include <cmath>

#include "GUI_RedSquirrelMotion.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "RedSquirrelChartMath.h"

namespace redsquirrel
{
	namespace
	{
		float SmallSize(const RedSquirrelTheme& theme)
		{
			return theme.metrics.Scaled(theme.metrics.fontSmall);
		}

		void SmallText(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 at, Token tone, const std::string& text)
		{
			drawList->AddText(ImGui::GetFont(), SmallSize(theme), at, ToU32(theme.Get(tone)), text.c_str());
		}

		float SmallWidth(const RedSquirrelTheme& theme, const std::string& text)
		{
			return ImGui::GetFont()->CalcTextSizeA(SmallSize(theme), FLT_MAX, 0.0f, text.c_str()).x;
		}
	}

	void SplitBar(ImDrawList* drawList, ImVec2 min, ImVec2 max, const std::vector<int>& values, const std::vector<Rgba>& colours)
	{
		if (colours.empty())
			return;
		const float gap = 2.0f;
		const std::vector<float> widths = chart::SplitWidths(values, max.x - min.x, gap);
		int last = -1;
		int first = -1;
		for (std::size_t index = 0; index < widths.size(); ++index)
			if (widths[index] > 0.0f)
			{
				first = first < 0 ? static_cast<int>(index) : first;
				last = static_cast<int>(index);
			}
		const float rounding = (max.y - min.y) * 0.5f;
		float left = min.x;
		for (std::size_t index = 0; index < widths.size(); ++index)
		{
			if (widths[index] <= 0.0f)
				continue;
			const int at = static_cast<int>(index);
			const ImDrawFlags corners = (at == first ? ImDrawFlags_RoundCornersLeft : 0) | (at == last ? ImDrawFlags_RoundCornersRight : 0);
			const Rgba& colour = colours[(std::min)(index, colours.size() - 1)];
			drawList->AddRectFilled(ImVec2(left, min.y), ImVec2(left + widths[index], max.y), ToU32(colour), corners == 0 ? 0.0f : rounding,
				corners == 0 ? ImDrawFlags_RoundCornersNone : corners);
			left += widths[index] + gap;
		}
	}

	void AreaSparkline(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const std::vector<int>& values)
	{
		if (values.size() < 2 || max.x <= min.x)
			return;
		const int highest = (std::max)(1, *std::max_element(values.begin(), values.end()));
		const float top = min.y + theme.metrics.Scaled(3.0f);   // room for the dot on the peak
		std::vector<ImVec2> points;
		std::size_t peak = 0;
		for (std::size_t index = 0; index < values.size(); ++index)
		{
			const float x = min.x + (max.x - min.x) * static_cast<float>(index) / static_cast<float>(values.size() - 1);
			const float y = max.y - (max.y - top) * chart::Share(values[index], highest);
			points.push_back(ImVec2(x, y));
			if (values[index] > values[peak])
				peak = index;
		}
		const Rgba line = chart::Heat(0.66f);
		Rgba fill = line;
		fill.alpha = 0.18f;
		for (std::size_t index = 0; index + 1 < points.size(); ++index)
		{
			const ImVec2 quad[4] = { points[index], points[index + 1], ImVec2(points[index + 1].x, max.y), ImVec2(points[index].x, max.y) };
			drawList->AddConvexPolyFilled(quad, 4, ToU32(fill));
		}
		drawList->AddPolyline(points.data(), static_cast<int>(points.size()), ToU32(line), ImDrawFlags_None, theme.metrics.Scaled(1.6f));
		if (values[peak] > 0)
			drawList->AddCircleFilled(points[peak], theme.metrics.Scaled(3.0f), ToU32(chart::Heat(1.0f)));
	}

	void MiniBars(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const std::vector<int>& values)
	{
		if (values.empty() || max.x <= min.x)
			return;
		const int highest = (std::max)(1, *std::max_element(values.begin(), values.end()));
		const float gap = theme.metrics.Scaled(3.0f);
		const float barWidth = (std::min)(theme.metrics.Scaled(14.0f), (max.x - min.x - gap * static_cast<float>(values.size() - 1)) / static_cast<float>(values.size()));
		if (barWidth < 1.0f)
			return;
		const Rgba rest = Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.14f);
		for (std::size_t index = 0; index < values.size(); ++index)
		{
			const float left = min.x + (barWidth + gap) * static_cast<float>(index);
			const float barHeight = (std::max)(2.0f, (max.y - min.y) * chart::Share(values[index], highest));
			drawList->AddRectFilled(ImVec2(left, max.y - barHeight), ImVec2(left + barWidth, max.y), ToU32(index == 0 ? theme.Get(Token::Info) : rest), 2.0f);
		}
	}

	int WeekBars(const RedSquirrelTheme& theme, const std::vector<int>& values, float height)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		int hoveredWeek = -1;
		if (!values.empty() && width > 1.0f)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float small = SmallSize(theme);
			const float plotTop = origin.y + small + theme.metrics.Scaled(6.0f);              // the count sits over the bar
			const float plotBottom = origin.y + height - small - theme.metrics.Scaled(6.0f);  // the week under the line
			const int most = *std::max_element(values.begin(), values.end());
			const int axisTop = chart::NiceCeiling(most);
			const float slot = width / static_cast<float>(values.size());
			const float barWidth = (std::min)(slot * 0.66f, theme.metrics.Scaled(76.0f));
			const bool windowHovered = ImGui::IsWindowHovered();
			const float grown = motion::Appear(theme, ImGui::GetID("##weekBarsGrow"), theme.metrics.motionSlow * 1.5f);   // the bars rise once
			drawList->AddLine(ImVec2(origin.x, plotBottom), ImVec2(origin.x + width, plotBottom), ToU32(theme.Get(Token::Border)));
			for (std::size_t index = 0; index < values.size(); ++index)
			{
				const int count = (std::max)(0, values[index]);
				const float centre = origin.x + slot * (static_cast<float>(index) + 0.5f);
				const bool hovered = windowHovered && ImGui::IsMouseHoveringRect(ImVec2(centre - slot * 0.5f, origin.y), ImVec2(centre + slot * 0.5f, origin.y + height));
				const int weeksAgo = static_cast<int>(values.size() - 1 - index);
				const std::string week = weeksAgo == 0 ? std::string("this week") : std::to_string(weeksAgo) + " w ago";
				if (count == 0)
					drawList->AddRectFilled(ImVec2(centre - barWidth * 0.5f, plotBottom - theme.metrics.Scaled(3.0f)), ImVec2(centre + barWidth * 0.5f, plotBottom),
						ToU32(theme.Get(Token::Surface2)), 2.0f);
				else
				{
					const float barHeight = (std::max)(theme.metrics.Scaled(4.0f), (plotBottom - plotTop) * chart::Share(count, axisTop) * grown);
					const Rgba colour = chart::Heat(0.34f + 0.66f * chart::HeatAmount(count, most));
					drawList->AddRectFilled(ImVec2(centre - barWidth * 0.5f, plotBottom - barHeight), ImVec2(centre + barWidth * 0.5f, plotBottom),
						ToU32(hovered ? Mix(colour, theme.Get(Token::Text), 0.18f) : colour), theme.metrics.Scaled(4.0f), ImDrawFlags_RoundCornersTop);
					const std::string number = std::to_string(count);
					SmallText(drawList, theme, ImVec2(centre - SmallWidth(theme, number) * 0.5f, plotBottom - barHeight - small - theme.metrics.Scaled(3.0f)),
						Token::TextSecondary, number);
				}
				SmallText(drawList, theme, ImVec2(centre - SmallWidth(theme, week) * 0.5f, plotBottom + theme.metrics.Scaled(4.0f)),
					hovered ? Token::Text : Token::TextMuted, week);
				if (hovered)
				{
					hoveredWeek = static_cast<int>(index);
					ImGui::SetTooltip("%d %s, %s", count, count == 1 ? "commit" : "commits", week.c_str());
				}
			}
		}
		ImGui::Dummy(ImVec2((std::max)(1.0f, width), height));
		return hoveredWeek;
	}

	int BubblePlot(const RedSquirrelTheme& theme, const std::vector<Bubble>& bubbles, const char* xCaption, const char* yCaption, float height)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		int clicked = -1;
		if (!bubbles.empty() && width > theme.metrics.Scaled(120.0f))
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float small = SmallSize(theme);
			float mostX = 1.0f;
			float mostY = 1.0f;
			for (const Bubble& bubble : bubbles)
			{
				mostX = (std::max)(mostX, bubble.x);
				mostY = (std::max)(mostY, bubble.y);
			}
			const int axisX = chart::NiceCeiling(static_cast<int>(std::ceil(mostX)));
			const int axisY = chart::NiceCeiling(static_cast<int>(std::ceil(mostY)));
			const std::string topLabel = std::to_string(axisY);
			const ImVec2 plotMin(origin.x + SmallWidth(theme, topLabel) + theme.metrics.Scaled(8.0f), origin.y + small + theme.metrics.Scaled(6.0f));
			const ImVec2 plotMax(origin.x + width - theme.metrics.Scaled(10.0f), origin.y + height - small - theme.metrics.Scaled(6.0f));
			const ImU32 grid = ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Border), 0.6f));
			for (int line = 1; line <= 2; ++line)
			{
				const float y = plotMax.y - (plotMax.y - plotMin.y) * static_cast<float>(line) * 0.5f;
				const float x = plotMin.x + (plotMax.x - plotMin.x) * static_cast<float>(line) * 0.5f;
				drawList->AddLine(ImVec2(plotMin.x, y), ImVec2(plotMax.x, y), grid);
				drawList->AddLine(ImVec2(x, plotMin.y), ImVec2(x, plotMax.y), grid);
			}
			drawList->AddLine(ImVec2(plotMin.x, plotMin.y), ImVec2(plotMin.x, plotMax.y), ToU32(theme.Get(Token::Border)));
			drawList->AddLine(ImVec2(plotMin.x, plotMax.y), ImVec2(plotMax.x, plotMax.y), ToU32(theme.Get(Token::Border)));
			SmallText(drawList, theme, ImVec2(origin.x, plotMin.y - small * 0.5f), Token::TextMuted, topLabel);
			SmallText(drawList, theme, ImVec2(plotMin.x - SmallWidth(theme, "0") - theme.metrics.Scaled(8.0f), plotMax.y - small * 0.5f), Token::TextMuted, "0");
			SmallText(drawList, theme, ImVec2(plotMin.x + theme.metrics.Scaled(6.0f), origin.y), Token::TextMuted, yCaption == nullptr ? "" : yCaption);
			const std::string rightLabel = std::to_string(axisX) + (xCaption == nullptr ? std::string() : std::string(" ") + xCaption);
			SmallText(drawList, theme, ImVec2(plotMax.x - SmallWidth(theme, rightLabel), plotMax.y + theme.metrics.Scaled(4.0f)), Token::TextMuted, rightLabel);

			const auto place = [&](const Bubble& bubble) {
				return ImVec2(plotMin.x + (plotMax.x - plotMin.x) * std::clamp(bubble.x / static_cast<float>(axisX), 0.0f, 1.0f),
					plotMax.y - (plotMax.y - plotMin.y) * std::clamp(bubble.y / static_cast<float>(axisY), 0.0f, 1.0f));
			};
			const float grown = 0.4f + 0.6f * motion::Appear(theme, ImGui::GetID("##bubblesGrow"), theme.metrics.motionSlow * 1.5f);   // the dots swell once
			const float firstRadius = theme.metrics.Scaled(7.0f) * grown;
			const float restRadius = theme.metrics.Scaled(4.5f) * grown;
			const ImVec2 mouse = ImGui::GetMousePos();
			const bool windowHovered = ImGui::IsWindowHovered();
			int hovered = -1;
			float nearest = theme.metrics.Scaled(12.0f);   // how close the mouse must be
			for (std::size_t index = 0; index < bubbles.size(); ++index)
			{
				const ImVec2 at = place(bubbles[index]);
				const float distance = std::sqrt((at.x - mouse.x) * (at.x - mouse.x) + (at.y - mouse.y) * (at.y - mouse.y));
				if (windowHovered && distance < nearest)
				{
					nearest = distance;
					hovered = static_cast<int>(index);
				}
			}
			// The quiet ones first, so the marked bubble is on top.
			for (std::size_t back = bubbles.size(); back > 0; --back)
			{
				const std::size_t index = back - 1;
				const ImVec2 at = place(bubbles[index]);
				const Rgba colour = index == 0 ? chart::Heat(1.0f) : chart::Heat(0.25f + 0.5f * (bubbles[index].y / static_cast<float>(axisY)));
				drawList->AddCircleFilled(at, index == 0 ? firstRadius : restRadius, ToU32(colour));
				if (static_cast<int>(index) == hovered)
					drawList->AddCircle(at, (index == 0 ? firstRadius : restRadius) + theme.metrics.Scaled(3.0f), ToU32(theme.Get(Token::Text)), 0, theme.metrics.Scaled(1.5f));
			}
			// The marked bubble is named, on the side that has the room.
			const ImVec2 first = place(bubbles.front());
			const float labelRoom = plotMax.x - first.x - firstRadius - theme.metrics.Scaled(8.0f);
			const float labelWidth = SmallWidth(theme, bubbles.front().label);
			if (!bubbles.front().label.empty())
			{
				const float left = labelWidth <= labelRoom ? first.x + firstRadius + theme.metrics.Scaled(6.0f) : first.x - firstRadius - theme.metrics.Scaled(6.0f) - labelWidth;
				if (left >= plotMin.x)
					SmallText(drawList, theme, ImVec2(left, first.y - small * 0.5f), Token::TextSecondary, bubbles.front().label);
			}
			if (hovered >= 0)
			{
				const Bubble& bubble = bubbles[static_cast<std::size_t>(hovered)];
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				ImGui::SetTooltip("%s\n%s", bubble.label.c_str(), bubble.detail.c_str());
				if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
					clicked = hovered;
			}
		}
		ImGui::Dummy(ImVec2((std::max)(1.0f, width), height));
		return clicked;
	}
}
