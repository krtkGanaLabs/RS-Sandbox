#include "GUI_RedSquirrelMotion.h"

#include <algorithm>
#include <unordered_map>

namespace redsquirrel::motion
{
	namespace
	{
		struct Seen
		{
			double start = 0.0;      // when it begins to appear (later than first seen when staggered)
			double lastSeen = 0.0;
		};

		std::unordered_map<ImGuiID, Seen> seenKeys;
		int staggerFrame = -1;
		int staggerCount = 0;

		constexpr double kForgetSeconds = 0.25;
		constexpr double kStaggerSeconds = 0.03;
		constexpr int kStaggerMost = 6;
		constexpr std::size_t kMostKeys = 4096;
	}

	bool On(const RedSquirrelTheme& theme)
	{
		return (theme.Crisp() && !theme.metrics.reduceMotion && theme.metrics.motionFast > 0.0f);
	}

	float Appear(const RedSquirrelTheme& theme, ImGuiID key, float seconds, bool staggered)
	{
		if (!On(theme) || seconds <= 0.0f || key == 0)
			return 1.0f;
		const double now = ImGui::GetTime();
		const int frame = ImGui::GetFrameCount();
		if (seenKeys.size() > kMostKeys)   // keys of pages long closed: start over instead of growing
			seenKeys.clear();
		auto found = seenKeys.find(key);
		if (found == seenKeys.end() || now - found->second.lastSeen > kForgetSeconds)
		{
			if (staggerFrame != frame)
			{
				staggerFrame = frame;
				staggerCount = 0;
			}
			Seen fresh;
			fresh.start = now + (staggered ? kStaggerSeconds * static_cast<double>((std::min)(staggerCount++, kStaggerMost)) : 0.0);
			found = seenKeys.insert_or_assign(key, fresh).first;
		}
		found->second.lastSeen = now;
		const float amount = std::clamp(static_cast<float>((now - found->second.start) / static_cast<double>(seconds)), 0.0f, 1.0f);
		return (amount * amount * (3.0f - 2.0f * amount));
	}
}
