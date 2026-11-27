#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelMotion.h"

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelGuideMe.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstring>
#include <cfloat>
#include <chrono>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>
#include "IconsFontAwesome7.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUtf8.h"
#include "RedSquirrelWaiting.h"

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

	bool IconOnlyButton(const char* label, const ImVec2& size)
	{
		// A given height centres the icon in it; height 0 keeps the vertical padding that sets a control's height.
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, size.y > 0.0f ? 0.0f : ImGui::GetStyle().FramePadding.y));
		const bool pressed = ImGui::Button(label, size);
		ImGui::PopStyleVar();
		return pressed;
	}

	bool IconButton(const char* id, const char* icon, const char* tooltip)
	{
		ImGui::PushID(id);
		const bool pressed = IconOnlyButton(icon, ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));   // square, one control high
		// Keyboard navigation shows the tip too (the focused button), not only the mouse.
		if (tooltip != nullptr && (ImGui::IsItemHovered() || (ImGui::GetIO().NavVisible && ImGui::IsItemFocused())))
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
		DrawLoggedText(drawList, ImVec2(origin.x + paddingX, origin.y + (height - textSize.y) * 0.5f), ToU32(colors.text), text);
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
		if (openCards.empty())
			return;   // an EndCard without its BeginCard: nothing to close (back() of an empty list would be undefined)
		ImGui::PopItemWidth();
		ImGui::EndGroup();
		const CardFrame frame = openCards.back();
		openCards.pop_back();
		const ImVec2 max(frame.origin.x + frame.width, ImGui::GetItemRectMax().y + frame.padding);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->ChannelsSetCurrent(0);
		if (theme.Crisp())
		{
			// One flat raised surface with a soft shadow: no gradient, no outline.
			const float rounding = theme.metrics.Scaled(theme.metrics.radiusLarge);
			SoftShadow(drawList, frame.origin, max, rounding, theme.metrics.Scaled(10.0f), 0.28f);
			drawList->AddRectFilled(frame.origin, max, ToU32(theme.Get(Token::Surface1)), rounding);
		}
		else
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
		const float size = ControlHeight(theme) + GridUnit(theme) * 4.0f;   // 44 px: a rail button is a big target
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
		DrawLoggedText(drawList, ImVec2(min.x + (size - iconSize.x) * 0.5f, min.y + (size - iconSize.y) * 0.5f), ToU32(theme.Get(selected || hovered ? Token::Text : Token::TextMuted)), icon);
		if (hovered)
			ImGui::SetTooltip("%s", tooltip);
		return clicked;
	}

	bool NavRow(const RedSquirrelTheme& theme, const char* id, const char* icon, const char* label,
		const char* trailing, bool selected, float indent, bool muted, Token iconTone)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = RowHeight(theme);
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const bool clicked = ImGui::InvisibleButton(id, ImVec2((std::max)(width, 1.0f), height),
			ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
		const bool hovered = ImGui::IsItemHovered();
		const float hoverAmount = HoverAmount(theme, hovered);
		const ImVec2 max(min.x + width, min.y + height);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		if (theme.Crisp())
		{
			// A neutral selection, and a hover that fades in over whatever the row sits on.
			Rgba fill = theme.Get(Token::Surface2);
			fill.alpha = selected ? 1.0f : hoverAmount * 0.7f;
			if (fill.alpha > 0.0f)
				drawList->AddRectFilled(min, max, ToU32(fill), theme.metrics.Scaled(theme.metrics.radiusButton));
		}
		else if (selected || hovered)
			drawList->AddRectFilled(min, max, ToU32(theme.Get(selected ? Token::CardEnd : Token::Surface2)),
				theme.metrics.Scaled(theme.metrics.radiusMedium));
		const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		float x = min.x + theme.metrics.Space(2) + indent;
		if (icon != nullptr && *icon != '\0')
		{
			// Measured, not assumed: a folder row passes an arrow and an icon, and both must clear the label.
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(muted ? Token::TextMuted : iconTone)), icon);
			x += (std::max)(ImGui::CalcTextSize(icon).x, ImGui::GetFontSize()) + theme.metrics.Space(2);
		}
		float right = max.x - theme.metrics.Space(2);
		if (trailing != nullptr && *trailing != '\0')
		{
			const float trailingWidth = ImGui::CalcTextSize(trailing).x;
			right -= trailingWidth;
			DrawLoggedText(drawList, ImVec2(right, textY), ToU32(theme.Get(Token::TextMuted)), trailing);
			right -= theme.metrics.Space(2);
		}
		DrawFittedText(drawList, ImVec2(x, textY), ImVec2((std::max)(x, right), max.y), label, ToU32(theme.Get(muted ? Token::TextMuted : Token::Text)));
		return (clicked && ImGui::IsMouseReleased(ImGuiMouseButton_Left));
	}

	namespace
	{
		// True when the caller set no wrap position: then the text wraps at the region's right edge.
		bool NeedsWrap()
		{
			return (ImGui::GetCurrentWindow()->DC.TextWrapPos < 0.0f);
		}

		// Where wrapped text breaks. In a window that sizes itself to its content (popups, tooltips, menus) the
		// window edge is whatever the widest item so far made it, so text wrapped there comes out a word or a letter
		// per line: it breaks at a readable width instead, and the window grows to that.
		float WrapPosition()
		{
			const ImGuiWindow* window = ImGui::GetCurrentWindow();
			if ((window->Flags & ImGuiWindowFlags_AlwaysAutoResize) == 0)
				return 0.0f;
			// A card is a child that grows downwards only: its width is the column's, so the text wraps at the card's edge.
			if ((window->Flags & ImGuiWindowFlags_ChildWindow) != 0 && (window->ChildFlags & ImGuiChildFlags_AutoResizeX) == 0)
				return 0.0f;
			const float readable = ImGui::GetFontSize() * 24.0f;
			return (ImGui::GetCursorPosX() + (std::max)(readable, window->ContentSize.x - ImGui::GetCursorPosX()));
		}
	}

	void TextDisabledWrapped(const char* format, ...)
	{
		const bool wrap = NeedsWrap();
		if (wrap)
			ImGui::PushTextWrapPos(WrapPosition());
		va_list arguments;
		va_start(arguments, format);
		ImGui::TextDisabledV(format, arguments);
		va_end(arguments);
		if (wrap)
			ImGui::PopTextWrapPos();
	}

	void TextColoredWrapped(const ImVec4& colour, const char* format, ...)
	{
		const bool wrap = NeedsWrap();
		if (wrap)
			ImGui::PushTextWrapPos(WrapPosition());
		va_list arguments;
		va_start(arguments, format);
		ImGui::TextColoredV(colour, format, arguments);
		va_end(arguments);
		if (wrap)
			ImGui::PopTextWrapPos();
	}

	float GridUnit(const RedSquirrelTheme& theme)
	{
		return (theme.metrics.Scaled(4.0f));
	}

	float ControlHeight(const RedSquirrelTheme& theme)
	{
		return (std::round(theme.metrics.Scaled(28.0f)));
	}

	float ChipHeight(const RedSquirrelTheme& theme)
	{
		return (std::round(theme.metrics.Scaled(24.0f)));
	}

	float RowHeight(const RedSquirrelTheme& theme)
	{
		return (std::round(theme.metrics.Scaled(32.0f)));
	}

	float Eased(const RedSquirrelTheme& theme, ImGuiID id, float target, float seconds)
	{
		ImGuiStorage* storage = ImGui::GetStateStorage();
		if (theme.metrics.reduceMotion)
		{
			storage->SetFloat(id, target);
			return target;
		}
		const float shown = storage->GetFloat(id, target);
		const float duration = seconds > 0.0f ? seconds : theme.metrics.motionFast;
		float next = shown + (target - shown) * MotionBlend(ImGui::GetIO().DeltaTime, duration);
		if (std::fabs(target - next) < 0.002f)
			next = target;
		storage->SetFloat(id, next);
		return next;
	}

	float HoverAmount(const RedSquirrelTheme& theme, bool hovered)
	{
		const float target = hovered ? 1.0f : 0.0f;
		const ImGuiID item = ImGui::GetItemID();
		if (!theme.Crisp() || item == 0)
			return target;
		const ImGuiID key = ImHashData(&item, sizeof(item), 0x52534856U);   // the item's id, salted so it never meets the item's own state
		if (motion::On(theme) && motion::Quiet())
		{
			// Typing or scrolling: the hover is there or gone at once, and the eased value is kept in step so nothing
			// fades late when the scrolling stops.
			ImGui::GetStateStorage()->SetFloat(key, target);
			return target;
		}
		return Eased(theme, key, target);
	}

	void SoftShadow(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding, float spread, float strength)
	{
		constexpr int layers = 4;
		for (int layer = layers; layer >= 1; --layer)
		{
			const float part = static_cast<float>(layer) / static_cast<float>(layers);
			const float grow = spread * part;
			const float alpha = strength * (1.0f - part + 1.0f / static_cast<float>(layers)) / static_cast<float>(layers);
			// A little lower than the shape, as if lit from above.
			drawList->AddRectFilled(ImVec2(min.x - grow, min.y - grow * 0.4f), ImVec2(max.x + grow, max.y + grow * 1.4f),
				ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, alpha)), rounding + grow);
		}
	}

	void ShadowAround(ImDrawList* drawList, ImVec2 min, ImVec2 max, float rounding, float spread, float strength)
	{
		// A draw list cannot draw under what it already holds, so the shadow never reaches inside the rectangle.
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 screenMin = viewport->Pos;
		const ImVec2 screenMax(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y);
		const ImVec2 sides[4][2] = { { screenMin, ImVec2(screenMax.x, min.y) }, { ImVec2(screenMin.x, max.y), screenMax },
			{ ImVec2(screenMin.x, min.y), ImVec2(min.x, max.y) }, { ImVec2(max.x, min.y), ImVec2(screenMax.x, max.y) } };
		for (const auto& side : sides)
		{
			if (side[1].x <= side[0].x || side[1].y <= side[0].y)
				continue;
			drawList->PushClipRect(side[0], side[1], false);
			SoftShadow(drawList, min, max, rounding, spread, strength);
			drawList->PopClipRect();
		}
	}

	void Skeleton(const RedSquirrelTheme& theme, float width, float height)
	{
		const float barHeight = height > 0.0f ? height : ImGui::GetTextLineHeight();
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + width, min.y + barHeight);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImU32 rest = ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.04f));
		const ImU32 lit = ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.13f));
		drawList->AddRectFilled(min, max, rest, theme.metrics.Scaled(theme.metrics.radiusSmall));
		if (!theme.metrics.reduceMotion && width > 0.0f)
		{
			// A lighter band that crosses the bar every 1.2 seconds.
			const float phase = static_cast<float>(std::fmod(ImGui::GetTime(), 1.2) / 1.2);
			const float band = width * 0.4f;
			const float left = min.x - band + (width + band) * phase;
			const float inset = theme.metrics.Scaled(1.0f);
			drawList->PushClipRect(ImVec2(min.x + inset, min.y), ImVec2(max.x - inset, max.y), true);
			drawList->AddRectFilledMultiColor(ImVec2(left, min.y), ImVec2(left + band * 0.5f, max.y), rest, lit, lit, rest);
			drawList->AddRectFilledMultiColor(ImVec2(left + band * 0.5f, min.y), ImVec2(left + band, max.y), lit, rest, rest, lit);
			drawList->PopClipRect();
		}
		ImGui::Dummy(ImVec2(width, barHeight));
	}

	bool Toast(const RedSquirrelTheme& theme, const char* text, float age, float life)
	{
		if (age < 0.0f || age >= life)
			return false;
		const Metrics& metrics = theme.metrics;
		const float edge = (std::max)(metrics.motionSlow, 0.001f);
		const float fade = metrics.reduceMotion ? 1.0f : (std::min)(1.0f, (std::min)(age, life - age) / edge);
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 textSize = ImGui::CalcTextSize(text);
		const float padX = metrics.Space(4);
		const float dot = metrics.Scaled(7.0f);
		const float height = ControlHeight(theme) + metrics.Space(2);
		const float width = padX * 2.0f + dot + metrics.Space(2) + textSize.x;
		const float rise = (1.0f - fade) * metrics.Scaled(6.0f);
		const ImVec2 max(viewport->WorkPos.x + viewport->WorkSize.x - metrics.Space(5), viewport->WorkPos.y + viewport->WorkSize.y - metrics.Space(5) + rise);
		const ImVec2 min(max.x - width, max.y - height);
		const auto faded = [fade](Rgba colour)
		{
			colour.alpha *= fade;
			return colour;
		};
		ImDrawList* drawList = ImGui::GetForegroundDrawList();
		const float rounding = metrics.Scaled(metrics.radiusButton);
		SoftShadow(drawList, min, max, rounding, metrics.Scaled(14.0f), 0.45f * fade);
		drawList->AddRectFilled(min, max, ToU32(faded(Mix(theme.Get(Token::Surface2), theme.Get(Token::Success), 0.16f))), rounding);
		drawList->AddCircleFilled(ImVec2(min.x + padX + dot * 0.5f, (min.y + max.y) * 0.5f), dot * 0.5f, ToU32(faded(theme.Get(Token::Success))));
		drawList->AddText(ImVec2(min.x + padX + dot + metrics.Space(2), min.y + (height - textSize.y) * 0.5f), ToU32(faded(theme.Get(Token::Text))), text);
		return true;
	}

	namespace
	{
		std::vector<ImGuiID> steadyHeights;   // the open blocks, innermost last
	}

	void BeginSteadyHeight(const char* id)
	{
		steadyHeights.push_back(ImGui::GetID(id));
		ImGui::BeginGroup();
	}

	void EndSteadyHeight(float atLeast)
	{
		ImGui::EndGroup();
		if (steadyHeights.empty())
			return;
		const ImGuiID key = steadyHeights.back();
		steadyHeights.pop_back();
		ImGuiStorage* storage = ImGui::GetStateStorage();
		const float height = ImGui::GetItemRectSize().y;
		const float tallest = (std::max)((std::max)(atLeast, height), storage->GetFloat(key, 0.0f));
		storage->SetFloat(key, tallest);
		if (tallest - height >= 1.0f)
		{
			// Exactly the missing height: no spacing of its own.
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
			ImGui::Dummy(ImVec2(0.0f, tallest - height));
			ImGui::PopStyleVar();
		}
	}

	bool LoadingPlaceholder(const RedSquirrelTheme& theme, int lines)
	{
		if (!theme.Crisp())
			return false;
		// Bars of uneven length read as lines of text that are on their way.
		static constexpr float shares[] = { 1.0f, 0.86f, 0.72f, 0.92f, 0.64f };
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(520.0f));
		for (int line = 0; line < lines; ++line)
			Skeleton(theme, width * shares[line % 5]);
		return true;
	}

	namespace
	{
		// Seconds since the first frame of this wait (a wait not drawn for a few frames starts again).
		double WaitingElapsed(ImGuiID id)
		{
			ImGuiStorage* storage = ImGui::GetStateStorage();
			const int frame = ImGui::GetFrameCount();
			const ImGuiID frameKey = id + 1;
			if (storage->GetInt(frameKey, -100) < frame - 3)
				storage->SetFloat(id, static_cast<float>(ImGui::GetTime()));
			storage->SetInt(frameKey, frame);
			return (ImGui::GetTime() - static_cast<double>(storage->GetFloat(id, static_cast<float>(ImGui::GetTime()))));
		}

		// The dashed frame of the slow card, drawn round the item rectangle just finished.
		void DashedFrame(const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImU32 colour = ToU32(theme.Get(Token::Border));
			const float dash = theme.metrics.Scaled(6.0f);
			const float gap = theme.metrics.Scaled(4.0f);
			for (float x = min.x; x < max.x; x += dash + gap)
			{
				const float end = (std::min)(x + dash, max.x);
				drawList->AddLine(ImVec2(x, min.y), ImVec2(end, min.y), colour);
				drawList->AddLine(ImVec2(x, max.y), ImVec2(end, max.y), colour);
			}
			for (float y = min.y; y < max.y; y += dash + gap)
			{
				const float end = (std::min)(y + dash, max.y);
				drawList->AddLine(ImVec2(min.x, y), ImVec2(min.x, end), colour);
				drawList->AddLine(ImVec2(max.x, y), ImVec2(max.x, end), colour);
			}
		}
	}

	namespace
	{
		struct WaitingIndexState
		{
			bool running = false;
			int done = 0;
			int total = 0;
		};
		WaitingIndexState waitingIndex;   // written and read by the UI thread only
	}

	void WaitingSetIndexProgress(bool running, int done, int total)
	{
		waitingIndex = { running, done, total };
	}

	bool WaitingBlock(const RedSquirrelTheme& theme, const WaitingSpec& spec)
	{
		ImGui::PushID(spec.key);
		WaitingFacts facts;
		facts.what = spec.what;
		facts.done = spec.done;
		facts.total = spec.total;
		facts.blocker = spec.blocker;
		if (spec.needsIndex && spec.blocker.empty() && waitingIndex.running)
		{
			facts.blocker = "the index";
			facts.done = waitingIndex.done;
			facts.total = waitingIndex.total;
		}
		facts.reason = spec.reason;
		facts.elapsed = WaitingElapsed(ImGui::GetID("##waitSince"));
		if (spec.task != 0)
		{
			TaskInfo info;
			if (TaskHub::Instance().Find(spec.task, info) && !IsFinished(info.state))
			{
				const double nowSeconds = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
				if (info.queuedAt > 0.0)
					facts.elapsed = (std::max)(facts.elapsed, nowSeconds - info.queuedAt);   // the job may have waited before this page drew it
				facts.queued = (info.state == TaskState::Queued);
				facts.stalled = info.stalled;
				if (info.total > 0)
				{
					facts.done = info.done;
					facts.total = info.total;
				}
				if (facts.queued && facts.elapsed >= kWaitingSlowSeconds)
				{
					std::vector<WaitingQueueEntry> entries;
					for (const TaskInfo& entry : TaskHub::Instance().Snapshot().active)
						entries.push_back({ entry.id, static_cast<int>(entry.lane), entry.queuedAt, entry.state == TaskState::Queued });
					facts.ahead = WaitingAhead(entries, spec.task);
				}
			}
		}
		const WaitingText text = DescribeWaiting(facts);
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		bool retryClicked = false;
		if (text.phase != WaitingPhase::Slow)
		{
			if (theme.Crisp())
				LoadingPlaceholder(theme, spec.lines);
			if (text.phase == WaitingPhase::Caption)
				TextColoredWrapped(muted, "%s", text.caption.c_str());
			else if (!theme.Crisp())
				TextColoredWrapped(muted, "%s...", spec.what.c_str());
		}
		else
		{
			const float pad = theme.metrics.Space(2);
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(560.0f));
			ImGui::BeginGroup();
			ImGui::Dummy(ImVec2(width, pad));
			ImGui::Indent(pad);
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - pad * 2.0f);
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%s", text.title.c_str());
			TextColoredWrapped(muted, "%s  \xC2\xB7  %s", text.reason.c_str(), FormatWaitingElapsed(facts.elapsed).c_str());
			if (!spec.ready.empty())
			{
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				ImGui::TextColored(muted, "What is ready");
				for (std::size_t index = 0; index < spec.ready.size(); ++index)
				{
					ImGui::PushID(static_cast<int>(index));
					ImGui::TextColored(ToVec4(theme.Get(Token::Success)), ICON_FA_CHECK);
					ImGui::SameLine();
					ImGui::TextUnformatted(spec.ready[index].c_str());
					ImGui::PopID();
				}
			}
			ImGui::PopTextWrapPos();
			if (spec.retry)
			{
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				if (SecondaryButton(theme, "Retry##waitRetry"))
				{
					retryClicked = true;
					ImGui::GetStateStorage()->SetInt(ImGui::GetID("##waitSince") + 1, -100);   // the clock starts again with the new try
				}
			}
			ImGui::Unindent(pad);
			ImGui::Dummy(ImVec2(width, pad));
			ImGui::EndGroup();
			DashedFrame(theme, min, ImVec2(min.x + width, ImGui::GetItemRectMax().y));
		}
		ImGui::PopID();
		return retryClicked;
	}

	bool ChipButton(const RedSquirrelTheme& theme, const char* label, float width)
	{
		PillStyle style = TintedPill(theme, Token::TextSecondary, 0.0f);
		style.hoverLift = 0.14f;
		style.height = ChipHeight(theme);
		style.plainText = true;
		return (DrawPill(theme, label, style, width));
	}

	namespace
	{
		// Plain ImGui buttons, rows and fields jump to their hover colour in one frame. The crisp look lets that colour
		// arrive instead: only one item is under the mouse at a time, so easing the style's hover colours eases every
		// stock widget at once, with no change at any call site (same labels, ids, sizes and positions).
		// hover: 0 while the mouse is on no item, then up to 1 in motionFast. From one item straight to the next it stays
		// at 1, as before. press: the same for the item held down, in half the time.
		struct StockMotion
		{
			float hover = 1.0f;
			float press = 1.0f;
		};

		StockMotion StockMotionNow(const RedSquirrelTheme& theme)
		{
			static int frame = -1;
			static StockMotion motion{ 0.0f, 0.0f };
			// Also at once while the person types or scrolls: rows that pass under the mouse do not fade in one by one.
			if (!theme.Crisp() || theme.metrics.motionFast <= 0.0f || theme.metrics.reduceMotion || motion::Quiet())
				return StockMotion{};
			const ImGuiContext& context = *GImGui;
			if (frame != context.FrameCount)   // several scopes open in a frame: step once
			{
				frame = context.FrameCount;
				const float delta = context.IO.DeltaTime;
				motion.hover = context.HoveredIdPreviousFrame == 0 ? 0.0f : motion.hover + (1.0f - motion.hover) * MotionBlend(delta, theme.metrics.motionFast);
				motion.press = context.ActiveId == 0 ? 0.0f : motion.press + (1.0f - motion.press) * MotionBlend(delta, theme.metrics.motionFast * 0.5f);
			}
			return motion;
		}

		// `to` itself once the motion is done (and always in the classic look), so a settled colour is exactly the old one.
		Rgba Arriving(const Rgba& from, const Rgba& to, float amount)
		{
			if (amount >= 0.999f)
				return to;
			return Mix(from, to, amount);
		}
	}

	namespace
	{
		std::vector<const RedSquirrelTheme*> scopeThemes;   // the themes of the open StyleScopes, innermost last

		// After a stock button or row: while the mouse is on it the style draws the hover; once it has left, the same
		// tint is laid over the item and thins out. Text colour at the strength the hover fill has over the rest fill.
		void HoverFadesOut(float strength, float rounding)
		{
			if (scopeThemes.empty())
				return;
			const RedSquirrelTheme& theme = *scopeThemes.back();
			if (!motion::On(theme) || ImGui::GetItemID() == 0)
				return;
			const bool hovered = ImGui::IsItemHovered();
			const float amount = HoverAmount(theme, hovered);
			if (hovered || amount <= 0.01f)
				return;
			Rgba tint = theme.Get(Token::Text);
			tint.alpha = strength * amount;
			ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ToU32(tint), rounding);
		}
	}

	bool MotionButton(const char* label, const ImVec2& size)
	{
		const bool pressed = ImGui::Button(label, size);
		HoverFadesOut(0.10f, ImGui::GetStyle().FrameRounding);
		return pressed;
	}

	bool MotionSelectable(const char* label, bool selected, ImGuiSelectableFlags flags, const ImVec2& size)
	{
		const bool pressed = ImGui::Selectable(label, selected, flags, size);
		HoverFadesOut(0.08f, 0.0f);
		return pressed;
	}

	bool MotionSelectable(const char* label, bool* selected, ImGuiSelectableFlags flags, const ImVec2& size)
	{
		const bool pressed = ImGui::Selectable(label, selected, flags, size);
		HoverFadesOut(0.08f, 0.0f);
		return pressed;
	}

	StyleScope::StyleScope(const RedSquirrelTheme& theme)
	{
		scopeThemes.push_back(&theme);
		const Metrics& metrics = theme.metrics;
		const auto var = [&](ImGuiStyleVar which, float value) { ImGui::PushStyleVar(which, value); ++vars; };
		const auto pair = [&](ImGuiStyleVar which, float x, float y) { ImGui::PushStyleVar(which, ImVec2(metrics.Scaled(x), metrics.Scaled(y))); ++vars; };
		// Buttons and fields use the mockups' 8 px corner; only chips (DrawPill) are capsules.
		var(ImGuiStyleVar_FrameRounding, metrics.Scaled(8.0f));
		var(ImGuiStyleVar_ChildRounding, metrics.Scaled(12.0f));
		var(ImGuiStyleVar_PopupRounding, metrics.Scaled(8.0f));
		var(ImGuiStyleVar_WindowRounding, metrics.Scaled(8.0f));
		var(ImGuiStyleVar_GrabRounding, metrics.Scaled(6.0f));
		var(ImGuiStyleVar_ScrollbarRounding, metrics.Scaled(8.0f));
		var(ImGuiStyleVar_ScrollbarSize, 0.0f);   // no bars: the wheel scrolls the page or card under the mouse, Shift+wheel sideways
		var(ImGuiStyleVar_TabRounding, metrics.Scaled(8.0f));
		var(ImGuiStyleVar_FrameBorderSize, 0.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(metrics.Scaled(12.0f), (std::max)(0.0f, (ControlHeight(theme) - ImGui::GetFontSize()) * 0.5f)));
		++vars;
		pair(ImGuiStyleVar_ItemSpacing, 8.0f, 8.0f);
		pair(ImGuiStyleVar_ItemInnerSpacing, 6.0f, 6.0f);
		pair(ImGuiStyleVar_WindowPadding, 12.0f, 12.0f);
		pair(ImGuiStyleVar_CellPadding, 8.0f, 6.0f);

		const Rgba surface = theme.Get(Token::Surface1);
		const Rgba raised = theme.Get(Token::Surface2);
		const Rgba accent = theme.Get(Token::Accent);
		const auto color = [&](ImGuiCol which, const Rgba& value) { ImGui::PushStyleColor(which, ToVec4(value)); ++colors; };
		color(ImGuiCol_Text, theme.Get(Token::Text));
		color(ImGuiCol_TextDisabled, theme.Get(Token::TextMuted));
		color(ImGuiCol_Border, theme.Get(Token::Border));
		color(ImGuiCol_FrameBg, raised);
		const StockMotion motion = StockMotionNow(theme);
		const Rgba fieldHovered = Mix(raised, theme.Get(Token::Text), 0.08f);
		const Rgba buttonHovered = Mix(raised, theme.Get(Token::Text), 0.10f);
		const Rgba rowHovered = Mix(raised, theme.Get(Token::Text), 0.08f);
		Rgba rowArriving = rowHovered;   // a row has no fill at rest: its hover fill fades in from half
		rowArriving.alpha *= 0.5f;
		color(ImGuiCol_FrameBgHovered, Arriving(raised, fieldHovered, motion.hover));
		color(ImGuiCol_FrameBgActive, Arriving(fieldHovered, Mix(raised, theme.Get(Token::Text), 0.14f), motion.press));
		color(ImGuiCol_Button, raised);
		color(ImGuiCol_ButtonHovered, Arriving(raised, buttonHovered, motion.hover));
		color(ImGuiCol_ButtonActive, Arriving(buttonHovered, Mix(raised, accent, 0.35f), motion.press));
		color(ImGuiCol_Header, Mix(raised, accent, 0.18f));
		color(ImGuiCol_HeaderHovered, Arriving(rowArriving, rowHovered, motion.hover));
		color(ImGuiCol_HeaderActive, Arriving(rowHovered, Mix(raised, accent, 0.30f), motion.press));
		color(ImGuiCol_CheckMark, accent);
		color(ImGuiCol_SliderGrab, accent);
		color(ImGuiCol_SliderGrabActive, accent);
		color(ImGuiCol_Separator, theme.Get(Token::Border));
		color(ImGuiCol_PlotHistogram, theme.Get(Token::Info));
		color(ImGuiCol_Tab, surface);
		color(ImGuiCol_TabHovered, Arriving(surface, Mix(raised, theme.Get(Token::Text), 0.08f), motion.hover));
#if IMGUI_VERSION_NUM >= 19090
		color(ImGuiCol_TabSelected, raised);
#else
		color(ImGuiCol_TabActive, raised);
#endif
		color(ImGuiCol_TableHeaderBg, surface);
		color(ImGuiCol_TableBorderLight, theme.Get(Token::Border));
		color(ImGuiCol_TableRowBgAlt, Mix(surface, theme.Get(Token::Text), 0.02f));
	}

	bool BeginFloatingWindow(const RedSquirrelTheme& theme, const char* name, bool* open, ImGuiWindowFlags flags)
	{
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(10.0f));
		ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(Mix(theme.Get(Token::Border), theme.Get(Token::Text), 0.18f)));
		const bool visible = ImGui::Begin(name, open, flags);
		ImGui::PopStyleColor();
		ImGui::PopStyleVar(2);
		bool floating = visible && theme.Crisp();
#ifdef IMGUI_HAS_DOCK
		floating = floating && !ImGui::IsWindowDocked();
#endif
		if (floating)   // a soft shadow around the window while it floats
			ShadowAround(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(),
				ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight()),
				theme.metrics.Scaled(10.0f), theme.metrics.Scaled(22.0f), 0.55f);
		return visible;
	}

	void ApplyAppChrome(const RedSquirrelTheme& theme)
	{
		ImGuiStyle& style = ImGui::GetStyle();
		const Metrics& metrics = theme.metrics;
		style.FrameRounding = metrics.Scaled(8.0f);
		style.TabRounding = metrics.Scaled(8.0f);
		style.ScrollbarRounding = metrics.Scaled(8.0f);
		style.ScrollbarSize = 0.0f;   // no bars: the wheel scrolls what is under the mouse
		style.GrabRounding = metrics.Scaled(6.0f);
		style.PopupRounding = metrics.Scaled(8.0f);
		style.WindowRounding = 0.0f;   // docked panels sit edge to edge
		style.WindowBorderSize = 0.0f;
		style.TabBorderSize = 0.0f;

		const Rgba ground = theme.Get(Token::Surface0);
		const Rgba card = theme.Get(Token::Surface1);
		const Rgba raised = theme.Get(Token::Surface2);
		const Rgba accent = theme.Get(Token::Accent);
		const Rgba text = theme.Get(Token::Text);
		const auto set = [&](ImGuiCol which, const Rgba& value) { style.Colors[which] = ToVec4(value); };
		style.Colors[ImGuiCol_WindowBg].w = 1.0f;   // a floating window hides what is under it
		const auto faint = [&](ImGuiCol which, const Rgba& value, float alpha) { style.Colors[which] = ToVec4({ value.red, value.green, value.blue, alpha }); };
		set(ImGuiCol_MenuBarBg, ground);
		set(ImGuiCol_TitleBg, ground);
		set(ImGuiCol_TitleBgActive, ground);
		set(ImGuiCol_TitleBgCollapsed, ground);
		if (theme.dark)
		{
			// Popups, menus and tooltips are nearest to the person: one step above the raised surface. Tables get the
			// theme's own header and lines, and what is behind a modal window is dimmed.
			set(ImGuiCol_PopupBg, Mix(Elevate(raised, true, 0.035f), accent, 0.04f));
			set(ImGuiCol_TableHeaderBg, raised);
			set(ImGuiCol_TableBorderStrong, theme.Get(Token::Border));
			set(ImGuiCol_TableBorderLight, Mix(ground, theme.Get(Token::Border), 0.6f));
			faint(ImGuiCol_ModalWindowDimBg, { 0.0f, 0.0f, 0.0f, 1.0f }, 0.55f);
		}
		else
		{
			set(ImGuiCol_PopupBg, card);
		}
		set(ImGuiCol_Tab, ground);
		set(ImGuiCol_TabHovered, raised);
#if IMGUI_VERSION_NUM >= 19090
		set(ImGuiCol_TabSelected, card);
		set(ImGuiCol_TabSelectedOverline, accent);
		set(ImGuiCol_TabDimmed, ground);
		set(ImGuiCol_TabDimmedSelected, card);
		faint(ImGuiCol_TabDimmedSelectedOverline, accent, 0.0f);
#else
		set(ImGuiCol_TabActive, card);
		set(ImGuiCol_TabUnfocused, ground);
		set(ImGuiCol_TabUnfocusedActive, card);
#endif
#ifdef IMGUI_HAS_DOCK
		faint(ImGuiCol_DockingPreview, accent, 0.35f);
		set(ImGuiCol_DockingEmptyBg, ground);
		style.DockingSeparatorSize = 1.0f;
#endif
		set(ImGuiCol_ScrollbarBg, ground);
		set(ImGuiCol_ScrollbarGrab, raised);
		set(ImGuiCol_ScrollbarGrabHovered, Mix(raised, text, 0.12f));
		set(ImGuiCol_ScrollbarGrabActive, Mix(raised, text, 0.20f));
		set(ImGuiCol_Separator, theme.Get(Token::Border));
		set(ImGuiCol_SeparatorHovered, Mix(theme.Get(Token::Border), accent, 0.6f));
		set(ImGuiCol_SeparatorActive, accent);
		faint(ImGuiCol_ResizeGrip, raised, 0.0f);
		set(ImGuiCol_ResizeGripHovered, Mix(raised, accent, 0.5f));
		set(ImGuiCol_ResizeGripActive, accent);
		set(ImGuiCol_Header, Mix(raised, accent, 0.18f));
		set(ImGuiCol_HeaderHovered, Mix(raised, text, 0.08f));
		set(ImGuiCol_HeaderActive, Mix(raised, accent, 0.30f));
		set(ImGuiCol_Button, raised);
		set(ImGuiCol_ButtonHovered, Mix(raised, text, 0.10f));
		set(ImGuiCol_ButtonActive, Mix(raised, accent, 0.35f));
		set(ImGuiCol_FrameBg, raised);
		set(ImGuiCol_FrameBgHovered, Mix(raised, text, 0.08f));
		set(ImGuiCol_FrameBgActive, Mix(raised, text, 0.14f));
		set(ImGuiCol_CheckMark, accent);
		set(ImGuiCol_SliderGrab, accent);
		set(ImGuiCol_SliderGrabActive, accent);
#if IMGUI_VERSION_NUM >= 19140
		set(ImGuiCol_NavCursor, accent);
#else
		set(ImGuiCol_NavHighlight, accent);
#endif
		set(ImGuiCol_TextSelectedBg, Mix(card, accent, 0.35f));
		set(ImGuiCol_DragDropTarget, accent);
	}

	StyleScope::~StyleScope()
	{
		if (!scopeThemes.empty())
			scopeThemes.pop_back();
		ImGui::PopStyleColor(colors);
		ImGui::PopStyleVar(vars);
	}

	std::vector<float> RowWidths(const RedSquirrelTheme& theme, const std::vector<const char*>& labels, float total)
	{
		const float gap = ImGui::GetStyle().ItemSpacing.x;
		std::vector<float> widths;
		float used = gap * static_cast<float>(labels.empty() ? 0 : labels.size() - 1);
		for (const char* label : labels)
		{
			widths.push_back(ImGui::CalcTextSize(label, nullptr, true).x + theme.metrics.Space(3) * 2.0f);
			used += widths.back();
		}
		const float share = labels.empty() ? 0.0f : (std::max)(0.0f, total - used) / static_cast<float>(labels.size());
		// Too narrow for the words: every button gives up the same part of its width, so the row still ends at
		// `total` (the caller fits the labels with FitToWidth).
		const float labelsWidth = used - gap * static_cast<float>(labels.empty() ? 0 : labels.size() - 1);
		const float shrink = total < used && labelsWidth > 0.0f ? (std::max)(0.0f, total - (used - labelsWidth)) / labelsWidth : 1.0f;
		for (float& width : widths)
			width = (std::max)(1.0f, std::floor(width * shrink + share));
		return widths;
	}

	bool SegmentedControl(const RedSquirrelTheme& theme, const char* id, const char* const* labels, int count, int* selected, float width)
	{
		// A capsule track; the chosen segment is a see-through accent capsule that glides to the next one when it
		// changes, so the eye follows the choice.
		const Metrics& metrics = theme.metrics;
		const float pad = metrics.Scaled(3.0f);
		const float outer = ImGui::GetFrameHeight();   // the track is one control high, the segments sit inside it
		const float height = outer - pad * 2.0f;
		std::vector<float> widths;
		float total = pad;
		for (int index = 0; index < count; ++index)
		{
			widths.push_back(ImGui::CalcTextSize(labels[index]).x + metrics.Scaled(24.0f));
			total += widths.back() + pad;
		}
		if (width > total && count > 0)
		{
			// Stretched: the spare room shared equally, so the track runs edge to edge.
			const float share = (width - total) / static_cast<float>(count);
			for (float& segment : widths)
				segment += share;
			total = width;
		}
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float trackRounding = metrics.Scaled(8.0f);
		const float segmentRounding = metrics.Scaled(6.0f);
		drawList->AddRectFilled(origin, ImVec2(origin.x + total, origin.y + outer), ToU32(theme.Get(Token::Surface1)), trackRounding);
		const bool crisp = theme.Crisp();
		if (!crisp)
			drawList->AddRect(origin, ImVec2(origin.x + total, origin.y + outer), ToU32(theme.Get(Token::Border)), trackRounding);
		bool changed = false;
		ImGui::PushID(id);
		// Where the capsule is drawn: eased towards the chosen segment, kept between frames.
		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID slideX = ImGui::GetID("##slideX");
		const ImGuiID slideW = ImGui::GetID("##slideW");
		float targetX = pad;
		for (int index = 0; index < count && index < *selected; ++index)
			targetX += widths[static_cast<std::size_t>(index)] + pad;
		const float targetW = *selected >= 0 && *selected < count ? widths[static_cast<std::size_t>(*selected)] : 0.0f;
		float shownX = storage->GetFloat(slideX, -1.0f);
		float shownW = storage->GetFloat(slideW, targetW);
		if (shownX < 0.0f || metrics.reduceMotion)
		{
			shownX = targetX;
			shownW = targetW;
		}
		const float blend = 1.0f - std::exp(-ImGui::GetIO().DeltaTime * 16.0f);
		shownX += (targetX - shownX) * blend;
		shownW += (targetW - shownW) * blend;
		storage->SetFloat(slideX, shownX);
		storage->SetFloat(slideW, shownW);
		if (targetW > 0.0f)
		{
			const ImVec2 min(origin.x + shownX, origin.y + pad);
			const ImVec2 max(min.x + shownW, min.y + height);
			if (crisp)   // the chosen segment is lighter, not coloured
				drawList->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.10f)), segmentRounding);
			else
			{
				drawList->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.22f)), segmentRounding);
				drawList->AddRect(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.55f)), segmentRounding, 0, 1.0f);
			}
		}
		float x = origin.x + pad;
		for (int index = 0; index < count; ++index)
		{
			ImGui::SetCursorScreenPos(ImVec2(x, origin.y + pad));
			ImGui::PushID(index);
			if (ImGui::InvisibleButton((std::string(labels[index]) + "##segment").c_str(), ImVec2(widths[static_cast<std::size_t>(index)], height)) && *selected != index)
			{
				*selected = index;
				changed = true;
			}
			GuideMarkItem(labels[index]);   // an open Guide me step may point at this tab
			const bool hovered = ImGui::IsItemHovered();
			ImGui::PopID();
			const bool on = *selected == index;
			const ImVec2 min(x, origin.y + pad);
			const ImVec2 max(x + widths[static_cast<std::size_t>(index)], origin.y + pad + height);
			if (hovered && !on)
				drawList->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), 0.06f)), segmentRounding);
			const ImVec2 textSize = ImGui::CalcTextSize(labels[index]);
			DrawLoggedText(drawList, ImVec2(x + (widths[static_cast<std::size_t>(index)] - textSize.x) * 0.5f, min.y + (height - textSize.y) * 0.5f), ToU32(on ? (crisp ? theme.Get(Token::Text) : Mix(theme.Get(Token::Text), theme.Get(Token::Accent), 0.25f)) : theme.Get(Token::TextSecondary)), labels[index]);
			x += widths[static_cast<std::size_t>(index)] + pad;
		}
		// What is under the row arrives when another segment is chosen (by a click or by the app).
		motion::TabArrives(theme, ImGui::GetID("##tabArrives"), *selected, origin.y + outer + ImGui::GetStyle().ItemSpacing.y * 0.5f);
		ImGui::PopID();
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy(ImVec2(total, outer));
		return changed;
	}

	bool Stepper(const RedSquirrelTheme& theme, const char* id, int* value, int minimum, int maximum, const char* unit)
	{
		bool changed = false;
		ImGui::PushID(id);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(theme.metrics.Scaled(2.0f), 0.0f));
		ImGui::BeginDisabled(*value <= minimum);
		if (ImGui::Button("-"))
		{
			--*value;
			changed = true;
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::Text(" %d %s ", *value, unit);
		ImGui::SameLine();
		ImGui::BeginDisabled(*value >= maximum);
		if (ImGui::Button("+"))
		{
			++*value;
			changed = true;
		}
		ImGui::EndDisabled();
		ImGui::PopStyleVar();
		ImGui::PopID();
		return changed;
	}

	void Banner(const RedSquirrelTheme& theme, Token tone, const char* label, const char* text)
	{
		const Metrics& metrics = theme.metrics;
		const float width = ImGui::GetContentRegionAvail().x;
		const float pad = metrics.Scaled(10.0f);
		const float labelWidth = ImGui::CalcTextSize(label).x + metrics.Scaled(12.0f);
		const float wrap = (std::max)(width - labelWidth - pad * 2.0f, 40.0f);
		const ImVec2 textSize = ImGui::CalcTextSize(text, nullptr, false, wrap);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 max(origin.x + width, origin.y + textSize.y + pad * 2.0f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(origin, max, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.10f)), metrics.Scaled(8.0f));
		drawList->AddRect(origin, max, ToU32(Mix(theme.Get(Token::Border), theme.Get(tone), 0.45f)), metrics.Scaled(8.0f));
		DrawLoggedText(drawList, ImVec2(origin.x + pad, origin.y + pad), ToU32(theme.Get(tone)), label);
		DrawLoggedText(drawList, nullptr, 0.0f, ImVec2(origin.x + pad + labelWidth, origin.y + pad), ToU32(theme.Get(Token::Text)), text, nullptr, wrap);
		ImGui::Dummy(ImVec2(width, max.y - origin.y));
	}

	void Tag(const RedSquirrelTheme& theme, const char* text)
	{
		ImGui::SameLine();
		const ImVec2 size = ImGui::CalcTextSize(text);
		const float pad = theme.metrics.Scaled(5.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 max(origin.x + size.x + pad * 2.0f, origin.y + size.y + theme.metrics.Scaled(2.0f));
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRect(origin, max, ToU32(theme.Get(Token::Border)), theme.metrics.Scaled(4.0f));
		DrawLoggedText(drawList, ImVec2(origin.x + pad, origin.y + theme.metrics.Scaled(1.0f)), ToU32(theme.Get(Token::TextMuted)), text);
		ImGui::Dummy(ImVec2(max.x - origin.x, max.y - origin.y));
	}

	bool BeginFlatCard(const RedSquirrelTheme& theme, const char* id, float width)
	{
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(16.0f), theme.metrics.Scaled(14.0f)));
		const bool open = ImGui::BeginChild(id, ImVec2(width, 0.0f),
			ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
		ImGui::PopStyleVar();
		ImGui::PopStyleColor();
		return open;
	}

	void EndFlatCard()
	{
		ImGui::EndChild();
	}

	bool Link(const RedSquirrelTheme& theme, const char* id, const char* text, ImFont* font)
	{
		if (font != nullptr)
		{
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}
		const ImVec2 size = ImGui::CalcTextSize(text);
		// On the text baseline of its line, so a link sits level with text after AlignTextToFramePadding.
		const float baseline = ImGui::GetCurrentWindow()->DC.CurrLineTextBaseOffset;
		const ImVec2 top = ImGui::GetCursorScreenPos();
		const ImVec2 origin(top.x, top.y + baseline);
		const bool clicked = ImGui::InvisibleButton(id, ImVec2((std::max)(size.x, 1.0f), size.y + baseline));
		const bool hovered = ImGui::IsItemHovered();
		// Crisp: a list of links in the full accent read as one orange block, so a link rests as warm text and takes the
		// accent under the mouse.
		const ImU32 color = theme.Crisp()
			? ToU32(hovered ? theme.Get(Token::Accent) : Mix(theme.Get(Token::Text), theme.Get(Token::Accent), 0.35f))
			: ToU32(hovered ? Mix(theme.Get(Token::Accent), theme.Get(Token::Text), 0.3f) : theme.Get(Token::Accent));
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		DrawLoggedText(drawList, origin, color, text);
		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			drawList->AddLine(ImVec2(origin.x, origin.y + size.y), ImVec2(origin.x + size.x, origin.y + size.y), color);
		}
		if (font != nullptr)
			ImGui::PopFont();
		return clicked;
	}

	float RoleSize(const RedSquirrelTheme& theme, TextRole role)
	{
		const Metrics& metrics = theme.metrics;
		const float body = metrics.fontBody > 0.0f ? metrics.fontBody : 14.0f;
		const float pixels = role == TextRole::Display ? metrics.fontDisplay : role == TextRole::Title ? metrics.fontTitle
			: role == TextRole::Section ? metrics.fontSection : role == TextRole::Caption ? metrics.fontSmall : role == TextRole::Code ? metrics.fontMono : body;
		return (std::round(ImGui::GetFontSize() * pixels / body));
	}

	void PushTextRole(const RedSquirrelTheme& theme, TextRole role)
	{
#if IMGUI_VERSION_NUM >= 19200
		// PushFont takes the size before the global scale and applies the scale itself; RoleSize is in pixels as
		// drawn (it starts from GetFontSize), so the scale is taken out here, or a title at 150 % comes out at 225 %.
		const ImGuiStyle& style = ImGui::GetStyle();
		const float globalScale = style.FontScaleMain * style.FontScaleDpi;
		ImGui::PushFont(nullptr, globalScale > 0.0f ? RoleSize(theme, role) / globalScale : RoleSize(theme, role));
#else
		ImGui::SetWindowFontScale(RoleSize(theme, role) / ImGui::GetFontSize());
#endif
	}

	void PopTextRole()
	{
#if IMGUI_VERSION_NUM >= 19200
		ImGui::PopFont();
#else
		ImGui::SetWindowFontScale(1.0f);
#endif
	}

	void TitleText(const RedSquirrelTheme& theme, const char* text)
	{
		PushTextRole(theme, TextRole::Title);
		ImGui::TextUnformatted(text);
		PopTextRole();
	}

	void SectionTitle(const RedSquirrelTheme& theme, const char* text)
	{
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		PushTextRole(theme, TextRole::Section);
		ImGui::TextUnformatted(text);
		PopTextRole();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
	}

	void ThinProgress(const RedSquirrelTheme& theme, float fraction, const char* label)
	{
		ImGui::TextDisabled("%s", label);
		const float width = ImGui::GetContentRegionAvail().x;
		const float height = theme.metrics.Scaled(3.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ToU32(theme.Get(Token::Surface2)), height);
		if (fraction < 0.0f)
		{   // no count to show: a short bar sweeps across, so a long step still looks alive
			const float part = width * 0.25f;
			const float at = static_cast<float>(std::fmod(ImGui::GetTime() * 0.6, 1.0)) * (width + part) - part;
			drawList->AddRectFilled(ImVec2(origin.x + (std::max)(at, 0.0f), origin.y), ImVec2(origin.x + (std::min)(at + part, width), origin.y + height),
				ToU32(theme.Get(Token::Info)), height);
		}
		else
			drawList->AddRectFilled(origin, ImVec2(origin.x + width * (std::clamp)(fraction, 0.0f, 1.0f), origin.y + height),
				ToU32(theme.Get(Token::Info)), height);
		ImGui::Dummy(ImVec2(width, height));
	}
	bool StatusChip(const RedSquirrelTheme& theme, const char* label, Token tone)
	{
		if (theme.Crisp())
		{
			// A state reads as a dot in its tone and plain words, not as one more filled pill; it is still a button,
			// and a quiet fill fades in under the mouse to say so.
			const Metrics& metrics = theme.metrics;
			const char* end = ImGui::FindRenderedTextEnd(label);
			const ImVec2 textSize = ImGui::CalcTextSize(label, end);
			const float height = ImGui::GetFrameHeight();
			const float dot = metrics.Scaled(7.0f);
			const float pad = metrics.Space(2);
			// The dot is for a state (ready, working, failed, the accent of the mode). A neutral chip has no state to show,
			// and a grey dot in front of its icon said nothing.
			const bool hasDot = tone != Token::TextMuted && tone != Token::TextSecondary && tone != Token::Text;
			const float lead = hasDot ? dot + metrics.Space(2) : 0.0f;
			const float width = pad + lead + textSize.x + pad;
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const ImVec2 max(min.x + width, min.y + height);
			const bool clicked = ImGui::InvisibleButton(label, ImVec2(width, height));
			const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
			const float hoverAmount = HoverAmount(theme, hovered);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			if (hoverAmount > 0.0f)
			{
				Rgba fill = theme.Get(Token::Surface2);
				fill.alpha *= hoverAmount;
				drawList->AddRectFilled(min, max, ToU32(fill), metrics.Scaled(metrics.radiusSmall));
			}
			if (hasDot)
				drawList->AddCircleFilled(ImVec2(min.x + pad + dot * 0.5f, (min.y + max.y) * 0.5f), dot * 0.5f, ToU32(theme.Get(tone)));
			DrawLoggedText(drawList, ImVec2(min.x + pad + lead, min.y + (height - textSize.y) * 0.5f), ToU32(theme.Get(Token::Text)), label, end);
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			return clicked;
		}
		PillStyle style = TintedPill(theme, tone, 0.18f);
		style.surface = Token::Surface1;
		style.hoverLift = 0.1f;
		return (DrawPill(theme, label, style));
	}

	bool Switch(const RedSquirrelTheme& theme, const char* id, bool* value, bool enabled, float size, Token onTone, const char* knobIcon, bool offTinted)
	{
		const float height = ImGui::GetFrameHeight() * size;
		const float width = height * 1.65f;
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImGui::PushID(id);
		ImGui::BeginDisabled(!enabled);
		const bool clicked = ImGui::InvisibleButton("##switch", ImVec2(width, height));
		ImGui::EndDisabled();
		const bool hovered = ImGui::IsItemHovered();
		if (clicked && enabled)
			*value = !*value;
		// The knob eases to its side over about 150 ms; ImGui's storage keeps where it is between frames.
		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID key = ImGui::GetID("##knob");
		float at = storage->GetFloat(key, *value ? 1.0f : 0.0f);
		const float target = *value ? 1.0f : 0.0f;
		const float step = ImGui::GetIO().DeltaTime / 0.15f;
		at = at < target ? (std::min)(target, at + step) : (std::max)(target, at - step);
		storage->SetFloat(key, at);
		ImGui::PopID();

		const float eased = at * at * (3.0f - 2.0f * at);
		const Rgba off = offTinted ? Mix(theme.Get(Token::Surface2), theme.Get(Token::Success), 0.75f)
			: Mix(theme.Get(Token::Surface2), theme.Get(Token::Text), 0.18f);
		Rgba track = Mix(off, theme.Get(onTone), eased);
		if (hovered && enabled)
			track = Mix(track, theme.Get(Token::Text), 0.06f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float alpha = enabled ? 1.0f : 0.45f;
		drawList->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), ToU32(Rgba{ track.red, track.green, track.blue, alpha }), height * 0.5f);
		const float pad = height * 0.09f;
		const float radius = height * 0.5f - pad;
		const ImVec2 centre(origin.x + pad + radius + eased * (width - 2.0f * (pad + radius)), origin.y + height * 0.5f);
		drawList->AddCircleFilled(ImVec2(centre.x, centre.y + height * 0.04f), radius, IM_COL32(0, 0, 0, static_cast<int>(60 * alpha)));
		drawList->AddCircleFilled(centre, radius, ToU32(Rgba{ 1.0f, 1.0f, 1.0f, alpha }));
		if (knobIcon != nullptr)
		{
			const ImVec2 iconSize = ImGui::CalcTextSize(knobIcon);
			DrawLoggedText(drawList, ImVec2(centre.x - iconSize.x * 0.5f, centre.y - iconSize.y * 0.5f), ToU32(Mix(off, theme.Get(onTone), eased)), knobIcon);
		}
		return (clicked && enabled);
	}

	bool SwitchRow(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, bool* value, bool enabled)
	{
		ImGui::PushID(id);
		const float switchWidth = ImGui::GetFrameHeight() * 1.65f;
		const float left = ImGui::GetCursorPosX();
		// A row reads as one line of a form: past ~620 px the switch would drift away from its words.
		const float right = left + (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(620.0f));
		const float top = ImGui::GetCursorPosY();
		ImGui::BeginDisabled(!enabled);
		ImGui::PushTextWrapPos(right - switchWidth - theme.metrics.Space(4));
		ImGui::TextUnformatted(title);
		if (detail != nullptr && detail[0] != '\0')
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
			ImGui::TextWrapped("%s", detail);
			ImGui::PopStyleColor();
		}
		ImGui::PopTextWrapPos();
		ImGui::EndDisabled();
		const float bottom = ImGui::GetCursorPosY();
		ImGui::SetCursorPos(ImVec2(right - switchWidth, top + (std::max)(0.0f, (bottom - top - ImGui::GetFrameHeight()) * 0.5f)));
		const bool flipped = Switch(theme, "##value", value, enabled);
		const float below = (std::max)(bottom, ImGui::GetCursorPosY());
		ImGui::SetCursorPos(ImVec2(left, below));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));   // the row's height counts for the window around it
		ImGui::PopID();
		return flipped;
	}

	bool ChoiceCard(const RedSquirrelTheme& theme, const char* id, const char* title, const char* text, bool selected, float width)
	{
		ImGui::PushID(id);
		const float pad = theme.metrics.Scaled(14.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->ChannelsSplit(2);
		drawList->ChannelsSetCurrent(1);
		ImGui::SetCursorScreenPos(ImVec2(origin.x + pad, origin.y + pad));
		ImGui::BeginGroup();   // later lines start at the card's left edge, not the window's
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - pad * 2.0f);
		ImGui::TextUnformatted(title);
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
		ImGui::TextWrapped("%s", text);
		ImGui::PopStyleColor();
		ImGui::PopTextWrapPos();
		ImGui::EndGroup();
		const float bottom = ImGui::GetItemRectMax().y + pad;
		drawList->ChannelsSetCurrent(0);
		ImGui::SetCursorScreenPos(origin);
		const bool clicked = ImGui::InvisibleButton("##card", ImVec2(width, bottom - origin.y));
		const bool hovered = ImGui::IsItemHovered();
		const Rgba fill = selected ? Mix(theme.Get(Token::Surface1), theme.Get(Token::Accent), 0.12f)
			: hovered ? Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), 0.05f) : theme.Get(Token::Surface1);
		drawList->AddRectFilled(origin, ImVec2(origin.x + width, bottom), ToU32(fill), theme.metrics.Scaled(10.0f));
		drawList->AddRect(origin, ImVec2(origin.x + width, bottom), ToU32(selected ? theme.Get(Token::Accent) : theme.Get(Token::Border)),
			theme.metrics.Scaled(10.0f), 0, selected ? 1.5f : 1.0f);
		drawList->ChannelsMerge();
		ImGui::PopID();
		return clicked;
	}

	namespace
	{
		// A card shows prose, not Markdown: `code` loses its ticks and [text](link) keeps its text. The data keeps both.
		std::string PlainCardText(const std::string& markdown)
		{
			if (markdown.find_first_of("`[") == std::string::npos)
				return markdown;   // plain prose, the usual card: nothing to take out
			std::string plain;
			plain.reserve(markdown.size());
			for (std::size_t at = 0; at < markdown.size(); ++at)
			{
				const char ch = markdown[at];
				if (ch == '`')
					continue;
				if (ch == '[')
				{
					const std::size_t close = markdown.find("](", at);
					const std::size_t end = close == std::string::npos ? close : markdown.find(')', close);
					if (end != std::string::npos && markdown.find('\n', at) > end)
					{
						plain += markdown.substr(at + 1, close - at - 1);
						at = end;
						continue;
					}
				}
				plain += ch;
			}
			return plain;
		}
	}

	Token HeaderTone() { return Token::Info; }
	Token FooterTone() { return Token::SynKeyword; }
	Token ContextTone() { return Token::Success; }

	Rgba PlaceColour(Place place, bool dark)
	{
		// Hues far enough apart to tell at a glance, of like strength; a little deeper on the light theme.
		// The design system's place accents: Code blue, PR violet, Git purple, Tests green, Flows teal, Memory gold.
		const char* hex = place == Place::Atlas ? "#4C9AFF" : place == Place::Review ? "#C678DD" : place == Place::Memory ? "#E0B341"
			: place == Place::Flows ? "#2BB5C8" : place == Place::Git ? "#8B7CF6" : place == Place::Tests ? "#3FB37F" : place == Place::Jobs ? "#E0786A"
			: place == Place::Chat ? "#8AB4F8" : place == Place::Settings ? "#7C8BA6" : "#D2552B";
		Rgba colour{};
		ParseHex(hex, colour);
		if (!dark)
			colour = Mix(colour, Rgba{ 0.0f, 0.0f, 0.0f, 1.0f }, 0.18f);
		return colour;
	}

	RedSquirrelTheme PlaceTheme(const RedSquirrelTheme& base, Place place, bool on)
	{
		if (!on || base.Crisp() || place == Place::Home || place == Place::Chat)   // the crisp look has one accent in every place
			return base;
		RedSquirrelTheme themed = base;
		themed.colors[static_cast<std::size_t>(Token::Accent)] = PlaceColour(place, base.dark);
		return themed;
	}

	PlaceColours::PlaceColours(const RedSquirrelTheme& placeTheme)
	{
		const ImVec4 accent = ToVec4(placeTheme.Get(Token::Accent));
		ImGui::PushStyleColor(ImGuiCol_CheckMark, accent);
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, accent);
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, accent);
		ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImVec4(accent.x, accent.y, accent.z, 0.35f));
		// Selected rows in lists and trees, in the place's colour rather than the copper.
		ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(accent.x, accent.y, accent.z, 0.22f));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(accent.x, accent.y, accent.z, 0.30f));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(accent.x, accent.y, accent.z, 0.38f));
	}

	PlaceColours::~PlaceColours()
	{
		ImGui::PopStyleColor(7);
	}

	bool PillButton(const RedSquirrelTheme& theme, const char* label, const Rgba& fill, float width)
	{
		const PillStyle style = SolidPill(fill);
		return (DrawPill(theme, label, style, width < 0.0f ? ImGui::GetContentRegionAvail().x : width));
	}

	PillStyle TintedPill(const RedSquirrelTheme& theme, Token tone, float fill)
	{
		PillStyle style;
		style.tone = theme.Get(tone);
		style.fill = fill;
		return style;
	}

	PillStyle SolidPill(const Rgba& colour)
	{
		PillStyle style;
		style.tone = colour;
		style.solid = true;
		return style;
	}

	void DrawPillShape(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const PillStyle& style, bool hovered,
		float rounding)
	{
		DrawPillShape(drawList, theme, min, max, style, hovered ? 1.0f : 0.0f, rounding);
	}

	void DrawPillShape(ImDrawList* drawList, const RedSquirrelTheme& theme, ImVec2 min, ImVec2 max, const PillStyle& style, float hoverAmount,
		float rounding)
	{
		if (rounding < 0.0f)   // one chip shape: a capsule, or the mockups' 6 px tag for code names; the crisp look has corners, not capsules
			rounding = theme.Crisp() ? theme.metrics.Scaled(style.solid ? theme.metrics.radiusButton : theme.metrics.radiusSmall)
				: style.tag ? theme.metrics.Scaled(6.0f) : (max.y - min.y) * 0.5f;
		const Rgba fill = style.solid ? Mix(style.tone, Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, 0.12f * hoverAmount)
			: Mix(theme.Get(style.surface), style.tone, style.fill + style.hoverLift * hoverAmount);
		drawList->AddRectFilled(min, max, ToU32(fill), rounding);
		if (style.outline)
			drawList->AddRect(min, max, ToU32(Mix(theme.Get(Token::Border), style.tone, 0.7f)), rounding, 1.5f);
	}

	ImU32 PillTextColour(const RedSquirrelTheme& theme, const PillStyle& style)
	{
		return (style.solid ? IM_COL32_WHITE : ToU32(style.plainText ? theme.Get(Token::Text) : style.tone));
	}

	bool DrawPill(const RedSquirrelTheme& theme, const char* label, const PillStyle& style, float width)
	{
		const char* end = ImGui::FindRenderedTextEnd(label);
		const ImVec2 textSize = ImGui::CalcTextSize(label, end);
		const float height = style.height > 0.0f ? style.height : ImGui::GetFrameHeight();
		const float shown = width > 0.0f ? width : textSize.x + theme.metrics.Space(3) * 2.0f;
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + shown, min.y + height);
		const bool clicked = ImGui::InvisibleButton(label, ImVec2(shown, height));
		const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		DrawPillShape(drawList, theme, min, max, style, HoverAmount(theme, hovered));
		DrawLoggedText(drawList, ImVec2(min.x + (shown - textSize.x) * 0.5f, min.y + (height - textSize.y) * 0.5f), PillTextColour(theme, style), label, end);
		if (hovered)
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
		return clicked;
	}

	bool BeginHoverPanel(const char* id, float width, bool above, bool alignRight, float gap)
	{
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && !ImGui::IsPopupOpen(id))
			ImGui::OpenPopup(id);
		ImGui::SetNextWindowPos(ImVec2(alignRight ? max.x : min.x, above ? min.y - gap : max.y + gap), ImGuiCond_Appearing,
			ImVec2(alignRight ? 1.0f : 0.0f, above ? 1.0f : 0.0f));
		if (width > 0.0f)
			ImGui::SetNextWindowSize(ImVec2(width, 0.0f));   // wrapped lines inside need a width
		return (ImGui::BeginPopup(id));
	}

	void EndHoverPanel()
	{
		ImGui::EndPopup();
	}

	void PromptStack(const RedSquirrelTheme& theme, const std::vector<PromptStackPart>& headers, const std::vector<PromptStackPart>& contexts, const PromptStackPart& body,
		const std::vector<PromptStackPart>& footers)
	{
		const float width = ImGui::GetContentRegionAvail().x;
		const float pad = theme.metrics.Scaled(12.0f);
		const float rounding = theme.metrics.Scaled(12.0f);
		const std::size_t count = headers.size() + contexts.size() + 1 + footers.size();
		std::size_t index = 0;
		const auto box = [&](const PromptStackPart& part, int kind)   // 0 header, 1 body, 2 footer, 3 context
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 min = ImGui::GetCursorScreenPos();
			const float textWidth = width - pad * 2.0f;
			const float labelHeight = ImGui::GetTextLineHeightWithSpacing();
			// A page as context can be long: the stack shows its start, the brief carries all of it.
			const std::string shown = Utf8Shorten(part.text, 280);
			const float textHeight = shown.empty() ? 0.0f : ImGui::CalcTextSize(shown.c_str(), nullptr, false, textWidth).y;
			const ImVec2 max(min.x + width, min.y + pad * 2.0f + labelHeight + textHeight);
			ImDrawFlags corners = ImDrawFlags_RoundCornersNone;
			if (index == 0)
				corners |= ImDrawFlags_RoundCornersTop;
			if (index + 1 == count)
				corners |= ImDrawFlags_RoundCornersBottom;
			const Token tone = kind == 0 ? HeaderTone() : kind == 2 ? FooterTone() : kind == 3 ? ContextTone() : Token::Border;
			const Rgba ground = kind == 1 ? theme.Get(Token::Surface0) : Mix(theme.Get(Token::Surface1), theme.Get(tone), 0.16f);
			drawList->AddRectFilled(min, max, ToU32(ground), rounding, corners);
			drawList->AddRect(min, max, ToU32(theme.Get(tone)), rounding, kind == 1 ? 1.0f : 1.5f, corners);
			DrawFittedText(drawList, ImVec2(min.x + pad, min.y + pad), ImVec2(max.x - pad, min.y + pad + labelHeight), part.label,
				ToU32(theme.Get(kind == 1 ? Token::TextMuted : tone)));
			ImGui::SetCursorScreenPos(ImVec2(min.x + pad, min.y + pad + labelHeight));
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textWidth);
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(kind == 1 ? Token::TextMuted : Token::TextSecondary)));
			if (!shown.empty())
				ImGui::TextUnformatted(shown.c_str());
			ImGui::PopStyleColor();
			ImGui::PopTextWrapPos();
			ImGui::SetCursorScreenPos(ImVec2(min.x, max.y - 1.0f));   // the boxes touch: one prompt
			ImGui::Dummy(ImVec2(width, 1.0f));
			++index;
		};
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
		for (const PromptStackPart& part : headers)
			box(part, 0);
		for (const PromptStackPart& part : contexts)
			box(part, 3);
		box(body, 1);
		for (const PromptStackPart& part : footers)
			box(part, 2);
		ImGui::PopStyleVar();
		ImGui::Spacing();
	}

	float AgeFade(std::size_t index, std::size_t count)
	{
		if (count < 2)
			return 1.0f;
		return (1.0f - 0.55f * static_cast<float>(index) / static_cast<float>(count - 1));
	}

	bool Tablet(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, const char* badge, bool selected,
		float fade)
	{
		const float height = RowHeight(theme) + GridUnit(theme);   // a tablet is a row and a step: 36 px
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + width, min.y + height);
		const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		const float strength = hovered || selected ? 1.0f : fade;   // what is pointed at or open always reads in full
		const auto faded = [strength](const Rgba& colour) { return ToU32(Rgba{ colour.red, colour.green, colour.blue, colour.alpha * strength }); };
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const Rgba ground = theme.Get(Token::Surface1);
		drawList->AddRectFilled(min, max, faded(selected ? Mix(ground, theme.Get(Token::Accent), 0.16f) : hovered ? Mix(ground, theme.Get(Token::Text), 0.06f)
			: ground), height * 0.5f);
		drawList->AddRect(min, max, faded(theme.Get(selected ? Token::Accent : Token::Border)), height * 0.5f, selected ? 1.5f : 1.0f);
		const float pad = height * 0.45f;
		const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		float right = max.x - pad;
		if (detail != nullptr && detail[0] != '\0')
		{
			const float detailWidth = ImGui::CalcTextSize(detail).x;
			right -= detailWidth;
			DrawLoggedText(drawList, ImVec2(right, textY), faded(theme.Get(Token::TextMuted)), detail);
			right -= theme.metrics.Scaled(8.0f);
		}
		if (badge != nullptr && badge[0] != '\0')
		{
			const float badgeWidth = ImGui::CalcTextSize(badge).x;
			right -= badgeWidth;
			DrawLoggedText(drawList, ImVec2(right, textY), faded(theme.Get(Token::Warning)), badge);
			right -= theme.metrics.Scaled(8.0f);
		}
		DrawFittedText(drawList, ImVec2(min.x + pad, textY), ImVec2((std::max)(min.x + pad, right), max.y), title, faded(theme.Get(Token::Text)));
		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			if (ImGui::CalcTextSize(title).x > right - min.x - pad)
				ImGui::SetTooltip("%s", title);
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
		return clicked;
	}

	int CardGrid(const RedSquirrelTheme& theme, const char* id, const std::vector<GridCard>& cards, float minWidth, ImFont* titleFont)
	{
		int clicked = -1;
		const float available = ImGui::GetContentRegionAvail().x;
		const float gap = theme.metrics.Space(3);
		const int columns = (std::max)(1, static_cast<int>((available + gap) / (theme.metrics.Scaled(minWidth) + gap)));
		const float width = (available - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
		const float pad = theme.metrics.Scaled(14.0f);
		ImGui::PushID(id);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float left = ImGui::GetCursorScreenPos().x;
		float rowTop = ImGui::GetCursorScreenPos().y;
		float rowBottom = rowTop;
		// Cards side by side share one height: each row takes the tallest card's height measured last frame.
		ImGuiStorage* storage = ImGui::GetStateStorage();
		float rowContent = 0.0f;
		const float perLetter = (std::max)(ImGui::CalcTextSize("abcdefghijklmnopqrstuvwxyz").x / 26.0f, 1.0f);   // the same for every card: measured once
		const ImGuiID gridId = ImGui::GetID("##rowHeights");   // taken once, outside the cards' own IDs
		const auto rowKey = [gridId](std::size_t row) { return (gridId + static_cast<ImGuiID>(row) + 1u); };
		for (std::size_t index = 0; index < cards.size(); ++index)
		{
			const GridCard& card = cards[index];
			const int column = static_cast<int>(index) % columns;
			if (column == 0 && index > 0)
			{
				storage->SetFloat(rowKey(index / columns - 1), rowContent);
				rowContent = 0.0f;
				rowTop = rowBottom + gap;
			}
			const ImVec2 origin(left + static_cast<float>(column) * (width + gap), rowTop);
			ImGui::PushID(static_cast<int>(index));
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * card.fade);
			const auto faded = [&card](const Rgba& colour) { return ToU32(Rgba{ colour.red, colour.green, colour.blue, colour.alpha * card.fade }); };
			drawList->ChannelsSplit(2);
			drawList->ChannelsSetCurrent(1);
			ImGui::SetCursorScreenPos(ImVec2(origin.x + pad, origin.y + pad));
			ImGui::BeginGroup();
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width - pad * 2.0f);
			if (titleFont != nullptr)
			{
#if IMGUI_VERSION_NUM >= 19200
				ImGui::PushFont(titleFont, 0.0f);
#else
				ImGui::PushFont(titleFont);
#endif
			}
			// A qualified name too long for the card shows its own part ("load_backend"), never broken in the middle of a word.
			std::string shownTitle = card.title;
			if (const std::size_t split = shownTitle.rfind("::"); split != std::string::npos && shownTitle.find(' ') == std::string::npos && ImGui::CalcTextSize(shownTitle.c_str()).x > width - pad * 2.0f)
				shownTitle = shownTitle.substr(split + 2);
			ImGui::TextUnformatted(shownTitle.c_str());
			if (titleFont != nullptr)
				ImGui::PopFont();
			if (shownTitle != card.title && ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", card.title.c_str());
			if (!card.meta.empty())
			{
				const float metaWidth = ImGui::CalcTextSize(card.meta.c_str()).x;
				const float titleEnd = ImGui::GetItemRectMax().x;
				const float metaX = origin.x + width - pad - metaWidth;
				if (metaX > titleEnd + pad)
					DrawLoggedText(drawList, ImVec2(metaX, ImGui::GetItemRectMin().y), faded(theme.Get(Token::TextMuted)), card.meta.c_str());
				else
					ImGui::TextDisabled("%s", card.meta.c_str());
			}
			if (!card.badge.empty())
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), "%s", card.badge.c_str());
			if (!card.text.empty())
			{
				// At most six lines, cut at a word with "...": one long card no longer stretches its whole row.
				const std::string plain = PlainCardText(card.text);
				const std::size_t limit = static_cast<std::size_t>((width - pad * 2.0f) / perLetter * 6.0f * 0.92f);
				std::string shown = plain;
				if (shown.size() > limit)
				{
					const std::size_t space = shown.rfind(' ', limit);
					shown = shown.substr(0, space == std::string::npos || space < limit / 2 ? limit : space) + " ...";
				}
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
				ImGui::TextWrapped("%s", shown.c_str());
				ImGui::PopStyleColor();
				if (shown.size() != plain.size() && ImGui::IsItemHovered())
				{
					ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(420.0f), 0.0f));
					if (ImGui::BeginTooltip())
					{
						ImGui::TextWrapped("%s", plain.c_str());
						ImGui::EndTooltip();
					}
				}
			}
			if (!card.extra.empty())
				ImGui::TextDisabled("%s", card.extra.c_str());
			ImGui::PopTextWrapPos();
			ImGui::EndGroup();
			const float contentBottom = ImGui::GetItemRectMax().y + pad;
			rowContent = (std::max)(rowContent, contentBottom - rowTop);
			const float bottom = (std::max)(contentBottom, rowTop + storage->GetFloat(rowKey(index / columns), 0.0f));
			drawList->ChannelsSetCurrent(0);
			ImGui::SetCursorScreenPos(origin);
			if (ImGui::InvisibleButton("##card", ImVec2(width, bottom - origin.y)))
				clicked = static_cast<int>(index);
			const bool hovered = ImGui::IsItemHovered();
			// A header card rounds on top, a footer at the bottom, each tinted in its kind's colour.
			const ImDrawFlags corners = card.shape == CardShape::Header ? ImDrawFlags_RoundCornersTop
				: card.shape == CardShape::Footer ? ImDrawFlags_RoundCornersBottom
				: card.shape == CardShape::Context ? ImDrawFlags_RoundCornersNone : ImDrawFlags_RoundCornersAll;   // context sits in the middle: square
			Rgba ground = theme.Get(Token::Surface1);
			const Token shapeTone = card.shape == CardShape::Header ? HeaderTone() : card.shape == CardShape::Footer ? FooterTone() : ContextTone();
			if (card.shape != CardShape::Rounded)
				ground = Mix(ground, theme.Get(shapeTone), 0.14f);
			const Token edge = card.shape == CardShape::Rounded || card.accent != Token::Border ? card.accent : shapeTone;
			drawList->AddRectFilled(origin, ImVec2(origin.x + width, bottom),
				faded(hovered ? Mix(ground, theme.Get(Token::Text), 0.05f) : ground), theme.metrics.Scaled(12.0f), corners);
			drawList->AddRect(origin, ImVec2(origin.x + width, bottom), faded(theme.Get(edge)), theme.metrics.Scaled(12.0f),
				edge == Token::Border ? 1.0f : 1.5f, corners);   // ImGui 1.92.8+: thickness before flags
			drawList->ChannelsMerge();
			rowBottom = (std::max)(rowBottom, bottom);
			ImGui::PopStyleVar();
			ImGui::PopID();
		}
		if (!cards.empty())
			storage->SetFloat(rowKey((cards.size() - 1) / columns), rowContent);
		ImGui::SetCursorScreenPos(ImVec2(left, rowBottom + gap));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
		ImGui::PopID();
		return clicked;
	}

	std::optional<CardShape> KeepAsButton(const RedSquirrelTheme& theme, const char* id, bool enabled, float size)
	{
		std::optional<CardShape> picked;
		ImGui::PushID(id);
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, size * 0.5f);
		ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Surface2)));
		// Always live, so it never looks dead: with an empty box the panel says what it is for and its choices wait.
		const bool clicked = IconOnlyButton(ICON_FA_LAYER_GROUP, ImVec2(size, size));
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		if (clicked)
			ImGui::OpenPopup("##keepAs");
		// Above the button, on its right edge: the composer sits at the bottom of its panel.
		if (BeginHoverPanel("##keepAs", 0.0f, true, true, theme.metrics.Scaled(6.0f)))
		{
			ImGui::TextDisabled("%s", enabled ? "Keep this text as" : "Type an instruction in the box, then keep it as");
			ImGui::BeginDisabled(!enabled);
			struct Choice
			{
				CardShape shape;
				const char* title;
				const char* detail;
				Token tone;
				ImDrawFlags corners;
			};
			const Choice choices[] = {
				{ CardShape::Header, "Header", "before every request and brief", HeaderTone(), ImDrawFlags_RoundCornersTop },
				{ CardShape::Context, "Context card", "between the headers and the brief", ContextTone(), ImDrawFlags_RoundCornersAll },
				{ CardShape::Footer, "Footer", "after every request and brief", FooterTone(), ImDrawFlags_RoundCornersBottom },
			};
			const float radius = theme.metrics.Scaled(theme.metrics.radiusMedium) * 1.4f;
			for (const Choice& choice : choices)
			{
				const ImVec2 min = ImGui::GetCursorScreenPos();
				const ImVec2 box(theme.metrics.Scaled(250.0f), ImGui::GetTextLineHeight() * 2.0f + theme.metrics.Scaled(14.0f));
				if (ImGui::InvisibleButton(choice.title, box))
				{
					picked = choice.shape;
					ImGui::CloseCurrentPopup();
				}
				const bool lit = ImGui::IsItemHovered();
				const ImVec2 max(min.x + box.x, min.y + box.y);
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				drawList->AddRectFilled(min, max, ToU32(Mix(theme.Get(Token::Surface2), theme.Get(choice.tone), lit ? 0.32f : 0.16f)), radius, choice.corners);
				drawList->AddRect(min, max, ToU32(theme.Get(choice.tone)), radius, 1.5f, choice.corners);
				const float padding = theme.metrics.Scaled(10.0f);
				const float top = min.y + theme.metrics.Scaled(6.0f);
				DrawFittedText(drawList, ImVec2(min.x + padding, top), ImVec2(max.x - padding, top + ImGui::GetTextLineHeight()), choice.title, ToU32(theme.Get(choice.tone)));
				DrawFittedText(drawList, ImVec2(min.x + padding, top + ImGui::GetTextLineHeight()), ImVec2(max.x - padding, max.y), choice.detail,
					ToU32(theme.Get(Token::TextMuted)));
			}
			ImGui::EndDisabled();
			EndHoverPanel();
		}
		ImGui::PopID();
		return picked;
	}

	const char* FileKindIcon(const std::string& kindId)
	{
		if (kindId == "cpp" || kindId == "c" || kindId == "objcpp" || kindId == "objc" || kindId == "cuda")
			return ICON_FA_FILE_CODE;
		if (kindId == "markdown")
			return ICON_FA_FILE_LINES;
		if (kindId == "html" || kindId == "xml" || kindId == "svg")
			return ICON_FA_CODE;
		if (kindId == "cmake" || kindId == "make" || kindId == "solution")
			return ICON_FA_GEARS;
		if (kindId == "json" || kindId == "yaml" || kindId == "toml" || kindId == "ini" || kindId == "csv")
			return ICON_FA_TABLE_LIST;
		if (kindId == "picture")
			return ICON_FA_FILE_IMAGE;
		if (kindId == "python" || kindId == "shell" || kindId == "powershell" || kindId == "batch")
			return ICON_FA_TERMINAL;
		if (kindId == "git")
			return ICON_FA_CODE_BRANCH;
		if (kindId == "license")
			return ICON_FA_SCALE_BALANCED;
		if (kindId == "binary" || kindId == "font" || kindId == "archive" || kindId == "pdf")
			return ICON_FA_FILE;
		return ICON_FA_FILE_LINES;
	}

	Token FileKindTone(const std::string& kindId)
	{
		if (kindId == "cpp" || kindId == "c" || kindId == "objcpp" || kindId == "cuda")
			return Token::SynFunction;
		if (kindId == "markdown")
			return Token::Info;
		if (kindId == "html" || kindId == "xml" || kindId == "svg")
			return Token::Warning;
		if (kindId == "cmake" || kindId == "make")
			return Token::Success;
		if (kindId == "json" || kindId == "yaml" || kindId == "toml" || kindId == "ini")
			return Token::SynNumber;
		if (kindId == "picture")
			return Token::SynKeyword;
		if (kindId == "python" || kindId == "shell" || kindId == "powershell" || kindId == "batch")
			return Token::SynType;
		return Token::TextSecondary;
	}

	namespace
	{
		constexpr const char* kEllipsis = "\xE2\x80\xA6";
		int overflows = 0;

		// Text widths by font, size and text; forgotten now and then so the map stays small.
		float MeasuredWidth(ImFont* font, float size, const std::string& text)
		{
			struct Key
			{
				const ImFont* font;
				float size;
				std::string text;
				bool operator==(const Key& other) const { return font == other.font && size == other.size && text == other.text; }
			};
			struct KeyHash
			{
				std::size_t operator()(const Key& key) const
				{
					return (std::hash<std::string>()(key.text) ^ (std::hash<const void*>()(key.font) << 1) ^ (std::hash<float>()(key.size) << 2));
				}
			};
			static std::unordered_map<Key, float, KeyHash> widths;
			static Key probe{ nullptr, 0.0f, std::string() };   // reused: a lookup, hit or miss, copies the text into kept room instead of allocating
			if (widths.size() > 8192)
				widths.clear();
			probe.font = font;
			probe.size = size;
			probe.text.assign(text);
			if (const auto found = widths.find(probe); found != widths.end())
				return found->second;
			const float width = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x;
			widths.emplace(probe, width);
			return width;
		}

		std::string Fit(ImFont* font, float size, const std::string& text, float room)
		{
			if (MeasuredWidth(font, size, text) <= room)
				return text;
			if (MeasuredWidth(font, size, kEllipsis) > room)
				return std::string();
			// The cut of a long text is the same every frame until the room, the font or the text changes: found once (the search below
			// measures a dozen prefixes of the text), then read back. Forgotten now and then so the map stays small.
			struct CutKey
			{
				const ImFont* font = nullptr;
				float size = 0.0f;
				float room = 0.0f;
				std::string text;
				bool operator==(const CutKey& other) const { return (font == other.font && size == other.size && room == other.room && text == other.text); }
			};
			struct CutKeyHash
			{
				std::size_t operator()(const CutKey& key) const
				{
					return (std::hash<std::string>()(key.text) ^ (std::hash<const void*>()(key.font) << 1) ^ (std::hash<float>()(key.size) << 2) ^ (std::hash<float>()(key.room) << 3));
				}
			};
			static std::unordered_map<CutKey, std::string, CutKeyHash> cuts;
			static CutKey probe;   // reused, so a lookup copies the text into kept room instead of allocating
			if (cuts.size() > 2048)
				cuts.clear();
			probe.font = font;
			probe.size = size;
			probe.room = room;
			probe.text.assign(text);
			if (const auto found = cuts.find(probe); found != cuts.end())
				return found->second;
			std::size_t low = 0;
			std::size_t high = text.size();
			while (low < high)
			{
				const std::size_t middle = (low + high + 1) / 2;
				if (MeasuredWidth(font, size, Utf8Prefix(text, middle) + kEllipsis) <= room)
					low = middle;
				else
					high = middle - 1;
			}
			std::string cut = Utf8Prefix(text, low);
			while (!cut.empty() && cut.back() == ' ')
				cut.pop_back();
			std::string result = (cut + kEllipsis);
			probe.font = font;   // the search above measured through MeasuredWidth only, but the key is set again so it is surely this text's
			probe.size = size;
			probe.room = room;
			probe.text.assign(text);
			cuts.emplace(probe, result);
			return result;
		}

		// Where a name may wrap: after the last natural break that leaves the first line within room.
		std::size_t WrapPoint(ImFont* font, float size, const std::string& text, float room)
		{
			std::size_t best = std::string::npos;
			for (std::size_t at = 1; at < text.size(); ++at)
			{
				const char letter = text[at - 1];
				const bool breakAfter = letter == ' ' || letter == '/' || letter == '_' || letter == '-' || (letter == ':' && at >= 2 && text[at - 2] == ':');
				if (!breakAfter)
					continue;
				if (MeasuredWidth(font, size, text.substr(0, at)) > room)
					break;
				best = at;
			}
			return best;
		}
	}

	std::string FitToWidth(const std::string& text, float width, ImFont* font, float size)
	{
		ImFont* used = font != nullptr ? font : ImGui::GetFont();
		return (Fit(used, size > 0.0f ? size : ImGui::GetFontSize(), text, width));
	}

	void DrawLoggedText(ImDrawList* drawList, ImVec2 position, ImU32 colour, const char* text)
	{
		if (text == nullptr || *text == '\0')
			return;
		if (ImGui::GetCurrentContext()->LogEnabled)
			ImGui::LogRenderedText(&position, text, text + std::strlen(text));
		drawList->AddText(position, colour, text);
	}

	void DrawLoggedText(ImDrawList* drawList, ImVec2 position, ImU32 colour, const char* textBegin, const char* textEnd)
	{
		if (textBegin == nullptr)
			return;
		if (textEnd == nullptr)
			textEnd = textBegin + std::strlen(textBegin);
		if (textEnd == textBegin)
			return;
		if (ImGui::GetCurrentContext()->LogEnabled)
			ImGui::LogRenderedText(&position, textBegin, textEnd);
		drawList->AddText(position, colour, textBegin, textEnd);
	}

	void DrawLoggedText(ImDrawList* drawList, ImFont* font, float size, ImVec2 position, ImU32 colour, const char* textBegin, const char* textEnd,
		float wrapWidth, const ImVec4* clip)
	{
		if (textBegin == nullptr)
			return;
		if (textEnd == nullptr)
			textEnd = textBegin + std::strlen(textBegin);
		if (textEnd == textBegin)
			return;
		if (ImGui::GetCurrentContext()->LogEnabled)
			ImGui::LogRenderedText(&position, textBegin, textEnd);
		drawList->AddText(font, size, position, colour, textBegin, textEnd, wrapWidth, clip);
	}

	bool DrawFittedText(ImDrawList* drawList, ImVec2 min, ImVec2 max, const std::string& text, ImU32 colour, const FittedStyle& style)
	{
		ImFont* font = style.font != nullptr ? style.font : ImGui::GetFont();
		const float size = style.size > 0.0f ? style.size : ImGui::GetFontSize();
		const float room = max.x - min.x - (style.bold ? 1.0f : 0.0f);
		const float lineHeight = size * 1.0f + 2.0f;
		if (room <= 0.0f || max.y - min.y < size * 0.6f)
			return !text.empty();
		std::vector<std::string> shown;
		bool cut = false;
		if (style.lines >= 2 && max.y - min.y >= lineHeight * 2.0f && MeasuredWidth(font, size, text) > room)
		{
			const std::size_t wrap = WrapPoint(font, size, text, room);
			if (wrap != std::string::npos)
			{
				shown.push_back(text.substr(0, wrap));
				std::string rest = text.substr(wrap);
				while (!rest.empty() && rest.front() == ' ')
					rest.erase(rest.begin());
				shown.push_back(Fit(font, size, rest, room));
				cut = shown.back() != rest;
			}
		}
		if (shown.empty())
		{
			shown.push_back(Fit(font, size, text, room));
			cut = shown.back() != text;
		}
		const float blockHeight = lineHeight * static_cast<float>(shown.size()) - 2.0f;
		float y = style.middle ? min.y + (max.y - min.y - blockHeight) * 0.5f : min.y;
		if (ImGui::GetCurrentContext()->LogEnabled && !text.empty())
			ImGui::LogRenderedText(&min, text.c_str(), text.c_str() + text.size());   // drawn through the draw list, so ImGui's text capture (the rsui "expect text") would miss it; the whole text, also when it is cut to fit
		drawList->PushClipRect(min, max, true);
		for (const std::string& line : shown)
		{
			if (line.empty())
				continue;
			const float width = MeasuredWidth(font, size, line);
			if (width > room + 0.5f)
				++overflows;   // the guard: should never happen
			const float x = style.align == TextAlign::Left ? min.x : style.align == TextAlign::Centre ? min.x + (room - width) * 0.5f : max.x - width;
			drawList->AddText(font, size, ImVec2(std::floor(x), std::floor(y)), colour, line.c_str());
			if (style.bold)
				drawList->AddText(font, size, ImVec2(std::floor(x) + 0.6f, std::floor(y)), colour, line.c_str());
			y += lineHeight;
		}
		drawList->PopClipRect();
		if (cut && style.tooltip && ImGui::IsMouseHoveringRect(min, max) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
			ImGui::SetTooltip("%s", text.c_str());
		return cut;
	}

	bool FittedText(const std::string& text, float width, const ImVec4* colour)
	{
		const std::string shown = FitToWidth(text, (std::max)(0.0f, width));
		const bool cut = shown != text;
		if (colour != nullptr)
			ImGui::PushStyleColor(ImGuiCol_Text, *colour);
		ImGui::TextUnformatted(shown.c_str());
		if (colour != nullptr)
			ImGui::PopStyleColor();
		if (cut && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", text.c_str());
		return cut;
	}

	int FittedTextOverflows()
	{
		return overflows;
	}
}
