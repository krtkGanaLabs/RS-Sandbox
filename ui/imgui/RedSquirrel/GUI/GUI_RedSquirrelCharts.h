#pragma once

#include <string>
#include <vector>

#include "RedSquirrelTheme.h"
#include "imgui.h"

// Small charts for cards, drawn with the draw list only: nothing to load, nothing to keep between frames. They use one
// colour scale (chart::Heat) for "how much it changes", so a map, a bar and a dot of the same colour mean the same.
namespace redsquirrel
{
	// One bar in parts, as wide as min..max: the share of each value in its colour.
	void SplitBar(ImDrawList* drawList, ImVec2 min, ImVec2 max, const std::vector<int>& values, const std::vector<Rgba>& colours);

	// A line of the values, oldest first, with a soft fill under it and a dot on its peak.
	void AreaSparkline(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const std::vector<int>& values);

	// Thin bars, the first one marked: "most of it is in the first few".
	void MiniBars(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const std::vector<int>& values);

	// One bar per week, oldest first, as wide as the content region and `height` high, with the count over each bar and
	// "3 w ago" under it. Returns the week under the mouse, or -1.
	int WeekBars(const RedSquirrelTheme& theme, const std::vector<int>& values, float height);

	struct Bubble
	{
		float x = 0.0f;
		float y = 0.0f;
		std::string label;    // named beside the first bubble and in the tooltip
		std::string detail;   // the tooltip's second line
	};

	// Dots on two axes from zero, the first bubble the marked one. As wide as the content region and `height` high.
	// Returns the bubble clicked, or -1.
	int BubblePlot(const RedSquirrelTheme& theme, const std::vector<Bubble>& bubbles, const char* xCaption, const char* yCaption, float height);
}
