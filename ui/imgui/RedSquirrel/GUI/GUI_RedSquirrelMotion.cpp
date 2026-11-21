#include "GUI_RedSquirrelMotion.h"

#include <algorithm>
#include <unordered_map>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "imgui_internal.h"   // the open popups and their windows

namespace redsquirrel::motion
{
	namespace
	{
		struct Seen
		{
			double start = 0.0;      // when it begins to appear (later than first seen when staggered)
			double lastSeen = 0.0;
			float seconds = 0.0f;    // how long it takes from `start`, so that it is there within kLongestSeconds of being asked for
		};

		std::unordered_map<ImGuiID, Seen> seenKeys;
		int staggerFrame = -1;
		int staggerCount = 0;

		constexpr double kForgetSeconds = 0.25;
		// Nothing takes longer than a quarter of a second from the moment it is asked for, its stagger included.
		constexpr double kLongestSeconds = 0.25;
		constexpr double kStaggerSeconds = 0.02;
		constexpr int kStaggerMost = 3;

		// A row of tabs: the tab in front, when it last changed, and when the row was last drawn.
		struct TabRow
		{
			int chosen = 0;
			double changedAt = -1.0;   // before any change: nothing to show
			double lastSeen = 0.0;
		};
		std::unordered_map<ImGuiID, TabRow> tabRows;
		constexpr std::size_t kMostKeys = 4096;
		int openCards = 0;
	}

	void EnterCard() { ++openCards; }
	void LeaveCard() { openCards = (std::max)(0, openCards - 1); }
	bool InCard() { return (openCards > 0); }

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
			const double delay = staggered ? kStaggerSeconds * static_cast<double>((std::min)(staggerCount++, kStaggerMost)) : 0.0;
			fresh.start = now + delay;
			fresh.seconds = static_cast<float>((std::min)(static_cast<double>(seconds), kLongestSeconds - delay));
			found = seenKeys.insert_or_assign(key, fresh).first;
		}
		found->second.lastSeen = now;
		if (found->second.seconds <= 0.0f)
			return 1.0f;
		const float amount = std::clamp(static_cast<float>((now - found->second.start) / static_cast<double>(found->second.seconds)), 0.0f, 1.0f);
		return (amount * amount * (3.0f - 2.0f * amount));
	}

	void TabArrives(const RedSquirrelTheme& theme, ImGuiID key, int chosen, float top)
	{
		if (!On(theme) || key == 0)
			return;
		// Only a change of tab starts it. A row that is drawn for the first time (its page was just opened) arrives
		// with the page; a second veil over the same content only made it show later.
		const double now = ImGui::GetTime();
		if (tabRows.size() > kMostKeys)
			tabRows.clear();
		const auto found = tabRows.find(key);
		if (found == tabRows.end() || now - found->second.lastSeen > kForgetSeconds)
		{
			tabRows.insert_or_assign(key, TabRow{ chosen, -1.0, now });
			return;
		}
		TabRow& row = found->second;
		row.lastSeen = now;
		if (row.chosen != chosen)
		{
			row.chosen = chosen;
			row.changedAt = now;
		}
		const float seconds = (std::min)(theme.metrics.motionSlow, static_cast<float>(kLongestSeconds));
		if (row.changedAt < 0.0 || seconds <= 0.0f)
			return;
		const float amount = std::clamp(static_cast<float>((now - row.changedAt) / static_cast<double>(seconds)), 0.0f, 1.0f);
		const float shown = amount * amount * (3.0f - 2.0f * amount);
		if (shown >= 1.0f)
			return;
		const ImGuiWindow* window = GImGui->CurrentWindow;
		const ImRect visible = window->InnerClipRect;
		const float from = (std::max)(top, visible.Min.y);
		if (from >= visible.Max.y || visible.Max.x <= visible.Min.x)
			return;
		// The colour the content lies on: a popup's, a card's, or the ground.
		ImVec4 veil = (window->Flags & ImGuiWindowFlags_Popup) != 0 ? GImGui->Style.Colors[ImGuiCol_PopupBg]
			: ToVec4(theme.Get(InCard() ? Token::Surface1 : Token::Surface0));
		veil.w *= 0.85f * (1.0f - shown);
		ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(visible.Min.x, from), visible.Max, ImGui::ColorConvertFloat4ToU32(veil));
	}

	void PageArrives(const RedSquirrelTheme& theme, const char* place, ImVec2 pageMin, ImVec2 pageMax)
	{
		const float shown = Appear(theme, ImHashStr(place == nullptr ? "" : place) ^ 0x50414745U, theme.metrics.motionSlow);
		if (shown >= 1.0f || pageMax.x <= pageMin.x || pageMax.y <= pageMin.y)
			return;
		Rgba veil = theme.Get(Token::Surface0);
		veil.alpha = 1.0f - shown;
		ImGui::GetForegroundDrawList()->AddRectFilled(pageMin, pageMax, ToU32(veil));
	}

	void PopupsArrive(const RedSquirrelTheme& theme)
	{
		if (!theme.Crisp())
			return;
		const ImGuiContext& context = *GImGui;
		const float rounding = context.Style.PopupRounding;
		for (int index = 0; index < context.OpenPopupStack.Size; ++index)
		{
			ImGuiWindow* popup = context.OpenPopupStack[index].Window;
			// Drawn this frame and visible: a popup is hidden for its first frame while ImGui sizes it.
			if (popup == nullptr || !popup->Active || popup->Hidden || popup->DrawList == nullptr)
				continue;
			const ImVec2 min = popup->Pos;
			const ImVec2 max(popup->Pos.x + popup->Size.x, popup->Pos.y + popup->Size.y);
			ShadowAround(popup->DrawList, min, max, rounding, theme.metrics.Scaled(16.0f), 0.5f);
			const float shown = Appear(theme, popup->ID ^ 0x504F5055U, theme.metrics.motionFast);
			if (shown >= 1.0f)
				continue;
			ImVec4 veil = context.Style.Colors[ImGuiCol_PopupBg];
			veil.w *= 1.0f - shown;
			popup->DrawList->PushClipRect(min, max, false);
			popup->DrawList->AddRectFilled(min, max, ImGui::ColorConvertFloat4ToU32(veil), rounding);
			popup->DrawList->PopClipRect();
		}
	}
}
