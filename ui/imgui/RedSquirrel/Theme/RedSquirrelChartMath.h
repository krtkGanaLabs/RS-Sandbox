#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "RedSquirrelColor.h"

// The numbers behind the small charts (split bars, week bars, the hotspot plot): shares, axis tops and the one colour
// scale they all use. No ImGui in here, so it is tested on its own.
namespace redsquirrel::chart
{
	// The part `value` is of `total`, 0 to 1.
	inline float Share(int value, int total)
	{
		if (value <= 0 || total <= 0)
			return 0.0f;
		return ((std::min)(1.0f, static_cast<float>(value) / static_cast<float>(total)));
	}

	// The top of an axis that holds `highest`: the next of 1, 2, 5, 10, 20, 50, ...
	inline int NiceCeiling(int highest)
	{
		if (highest <= 1)
			return 1;
		for (int step = 1; step < 1000000000 / 5; step *= 10)
			for (const int multiple : { 1, 2, 5 })
				if (step * multiple >= highest)
					return (step * multiple);
		return highest;
	}

	// How hot `value` is against the hottest, 0 to 1. The root lifts small values, so one change still shows.
	inline float HeatAmount(int value, int highest)
	{
		if (value <= 0 || highest <= 0)
			return 0.0f;
		return ((std::min)(1.0f, std::sqrt(static_cast<float>(value) / static_cast<float>(highest))));
	}

	// The scale for "how much it changes": slate when quiet, through teal, to amber. Not the accent: copper stays for
	// actions and selection.
	inline Rgba Heat(float amount)
	{
		static const Rgba stops[] = { { 0.137f, 0.165f, 0.212f, 1.0f }, { 0.180f, 0.369f, 0.451f, 1.0f }, { 0.231f, 0.655f, 0.627f, 1.0f },
			{ 0.941f, 0.698f, 0.290f, 1.0f } };
		const float scaled = std::clamp(amount, 0.0f, 1.0f) * 3.0f;
		const int lower = (std::min)(2, static_cast<int>(scaled));
		return Mix(stops[lower], stops[lower + 1], scaled - static_cast<float>(lower));
	}

	// The widths of a bar's parts: `width` shared by the values, `gap` between the parts that show. A value of nothing
	// gets no width and no gap.
	inline std::vector<float> SplitWidths(const std::vector<int>& values, float width, float gap)
	{
		std::vector<float> widths(values.size(), 0.0f);
		int total = 0;
		int shown = 0;
		for (const int value : values)
			if (value > 0)
			{
				total += value;
				++shown;
			}
		if (total <= 0 || width <= 0.0f)
			return widths;
		const float room = (std::max)(0.0f, width - gap * static_cast<float>(shown - 1));
		for (std::size_t index = 0; index < values.size(); ++index)
			if (values[index] > 0)
				widths[index] = room * static_cast<float>(values[index]) / static_cast<float>(total);
		return widths;
	}
}
