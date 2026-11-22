#include "RedSquirrelUiScript.h"

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

#include <nlohmann/json.hpp>

#include "imgui.h"
#include "imgui_internal.h"
#include "RedSquirrelGearRecorder.h"
#include "RedSquirrelGolden.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		// For a failed `expect clipboard`: what the clipboard held instead, so an intermittent miss shows whether it was empty,
		// unreadable (another program holding it) or overwritten by other text.
		std::string ClipboardNote(const RedSquirrelUiScript::Step& step)
		{
			if (step.verb != "expect clipboard")
				return std::string();
			const char* clipboard = ImGui::GetClipboardText();
			if (clipboard == nullptr)
				return " (the clipboard could not be read)";
			std::string head(clipboard);
			const std::size_t bytes = head.size();
			head = head.substr(0, 60);
			for (char& c : head)
				if (c == '\n' || c == '\r' || c == '|')
					c = ' ';
			return " (the clipboard holds " + std::to_string(bytes) + " bytes: \"" + head + "\")";
		}
	}

	namespace
	{
		// One item drawn in the last frame: its label as written, as shown, its window and where it was visible.
		struct SeenItem
		{
			ImGuiID id = 0;
			std::string raw;
			std::string label;    // lower case, without ##id and icons
			std::string shown;    // the same words as a person reads them, in their case ("Update branch")
			std::string window;   // lower case, the root window's shown name
			ImRect rect;
			bool disabled = false;
			int order = 0;        // later drawn: in front
			ImGuiID windowId = 0; // the root window's id
			std::string coveredBy;   // empty: visible; else the name of the window that covers its middle
			bool clipped = false;    // only seen in a probe frame: it lies outside its window's visible part (scrolled away); rect is its full rect
			ImGuiID innerWindowId = 0;   // the window it was drawn in (a child window, not the root)
			int windowRank = 0;      // 0 ordinary window, 1 popup/modal/menu, 2 tooltip (set at the end of the frame)
			int windowFirst = 0;     // the draw order of the first item of its root window (set at the end of the frame): higher is drawn later
		};

		// Text logged between two items, with the window (root and innermost) it belongs to and the screen rows it spans.
		struct TextSegment
		{
			ImGuiID root = 0;
			ImGuiID inner = 0;
			float low = 0.0f;
			float high = 0.0f;
			std::string text;   // lower case
		};

		struct Capture
		{
			std::vector<SeenItem> building;
			std::vector<SeenItem> items;      // the last finished frame
			std::string text;                 // the text drawn in the last finished frame, lower case
			std::vector<std::string> windows; // windows shown in the last finished frame, lower case
			std::vector<std::pair<ImGuiID, std::string>> windowText;   // text being logged, per root window (0: before any item)
			std::size_t textMark = 0;         // how much of the log buffer is attributed already
			ImGuiID textWindow = 0;           // the window the text after the mark belongs to
			ImGuiID textInner = 0;            // and the innermost window of it
			float textRow = 0.0f;             // the screen row where the text after the mark starts
			float textStart = FLT_MAX;        // the screen row the text after the mark can start at (the cursor when the last item was added); FLT_MAX: not known
			bool probeNow = false;            // this frame logs and records what is clipped away (scrolled out of view) as well
			bool probeNext = false;           // the next frame is such a probe frame
			std::vector<TextSegment> segments;        // text being logged, in pieces
			std::vector<TextSegment> probeSegments;   // the last probe frame
			std::vector<SeenItem> probeItems;         // its items, the clipped ones among them
			bool probeReady = false;
			RedSquirrelUiScript* script = nullptr;
			double now = 0.0;
		};

		Capture& Seen()
		{
			static Capture capture;
			return capture;
		}

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		// "<icon>  Copy to agent##copy" -> "copy to agent": the words a person reads on it.
		std::string ShownWithCase(const std::string& raw)
		{
			std::string text = raw;
			if (const std::size_t hidden = text.find("##"); hidden != std::string::npos)
				text.resize(hidden);
			std::size_t start = 0;
			while (start < text.size() && (static_cast<unsigned char>(text[start]) >= 0x80 || std::isspace(static_cast<unsigned char>(text[start]))))
				++start;
			std::size_t end = text.size();
			while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1])))
				--end;
			return (text.substr(start, end - start));
		}

		std::string Shown(const std::string& raw)
		{
			return (Lower(ShownWithCase(raw)));
		}

		std::string IdPart(const std::string& raw)
		{
			const std::size_t hidden = raw.find("##");
			return (hidden == std::string::npos ? std::string() : Lower(raw.substr(hidden)));
		}

		bool Contains(const std::string& haystack, const std::string& needle)
		{
			return (haystack.find(needle) != std::string::npos);
		}

		// The app says "playbook" where it once said "chain" and, before that, "flow". A script written before the renames (the frozen
		// ones) still names the old words ("Flows", "New flow", "Chains", "New chain"); they are read as the new ones as well, so such a
		// script keeps finding what it meant. Lower case in, lower case out; "" when the words hold no "flow" or "chain".
		std::string RenamedWords(const std::string& lowerWords)
		{
			std::string renamed = lowerWords;
			bool changed = false;
			for (const char* oldWord : { "flow", "chain" })
			{
				const std::size_t oldLength = std::char_traits<char>::length(oldWord);
				for (std::size_t at = renamed.find(oldWord); at != std::string::npos; at = renamed.find(oldWord, at))
				{
					renamed.replace(at, oldLength, "playbook");
					changed = true;
				}
			}
			return (changed ? renamed : std::string());
		}

		// The best item for what the script names: an id (##...), else the shown words, exact before partial,
		// enabled before disabled; among equals the one in a tooltip, else a popup/menu, else (ordinary windows) the one drawn last,
		// as it always was: the frozen scripts name "##switch", "Home" or "Branch" and mean the last one on the page.
		// An item under another window is never the answer: with `coveredItem` it reports the best covered one instead.
		// `candidate` is preferred over `current`: in a window of a higher rank (tooltip, popup), else drawn later.
		bool ReadsBefore(const SeenItem& candidate, const SeenItem& current)
		{
			if (candidate.windowRank != current.windowRank)
				return (candidate.windowRank > current.windowRank);
			return (candidate.order > current.order);
		}

		// How well an item fits what the script names: 3 exact (the id, or the whole shown words), 1 partial (contained in them), 0 not at all.
		int MatchQuality(const SeenItem& item, bool byId, const std::string& query, const std::string& words, const std::string& renamedWords)
		{
			if (byId)
				return (IdPart(item.raw) == query || Lower(item.raw) == query ? 3 : Contains(IdPart(item.raw), query) ? 1 : 0);
			if (item.label.empty())
				return 0;
			int quality = item.label == words ? 3 : Contains(item.label, words) ? 1 : 0;
			if (quality == 0 && !renamedWords.empty())
				quality = item.label == renamedWords ? 3 : Contains(item.label, renamedWords) ? 1 : 0;
			return quality;
		}

		// True when the item is named exactly (a partial match is only the fallback).
		bool IsExactMatch(const SeenItem& item, const std::string& wanted)
		{
			const std::string query = Lower(wanted);
			const bool byId = query.rfind("##", 0) == 0;
			const std::string words = byId ? query : Shown(wanted);
			return (MatchQuality(item, byId, query, words, byId ? std::string() : RenamedWords(words)) == 3);
		}

		// Some window shows a scrolled part of its content: a row named exactly could be out of sight there.
		bool AnyScrollingWindow()
		{
			const ImGuiContext* context = ImGui::GetCurrentContext();
			if (context == nullptr)
				return false;
			for (const ImGuiWindow* window : context->Windows)
				if (window->Active && !window->Hidden && window->ScrollMax.y > 0.0f)
					return true;
			return false;
		}

		const SeenItem* FindItemIn(const std::vector<SeenItem>& items, const std::string& wanted, const std::string& window, bool enabledOnly, const SeenItem** coveredItem = nullptr)
		{
			const std::string query = Lower(wanted);
			const bool byId = query.rfind("##", 0) == 0;
			const std::string words = byId ? query : Shown(wanted);
			const std::string renamedWords = byId ? std::string() : RenamedWords(words);
			const std::string inWindow = Lower(window);
			const SeenItem* best = nullptr;
			int bestScore = 0;
			const SeenItem* bestCovered = nullptr;
			int bestCoveredScore = 0;
			for (const SeenItem& item : items)
			{
				if (!inWindow.empty() && !Contains(item.window, inWindow))
					continue;
				if (enabledOnly && item.disabled)
					continue;
				int score = MatchQuality(item, byId, query, words, renamedWords);
				if (score == 0)
					continue;
				score = score * 2 + (item.disabled ? 0 : 1);
				if (!item.coveredBy.empty())
				{
					if (bestCovered == nullptr || score > bestCoveredScore || (score == bestCoveredScore && ReadsBefore(item, *bestCovered)))
					{
						bestCovered = &item;
						bestCoveredScore = score;
					}
					continue;
				}
				if (best == nullptr || score > bestScore || (score == bestScore && ReadsBefore(item, *best)))
				{
					best = &item;
					bestScore = score;
				}
			}
			if (coveredItem != nullptr)
				*coveredItem = bestCovered;
			return best;
		}

		const SeenItem* FindItem(const std::string& wanted, const std::string& window, bool enabledOnly, const SeenItem** coveredItem = nullptr)
		{
			return (FindItemIn(Seen().items, wanted, window, enabledOnly, coveredItem));
		}

		bool TextShown(const std::string& wanted)
		{
			const std::string query = Lower(wanted);
			const std::string renamed = RenamedWords(query);
			const Capture& capture = Seen();
			for (const std::string& wording : { query, renamed })
			{
				if (wording.empty())
					continue;
				if (Contains(capture.text, wording))
					return true;
				for (const SeenItem& item : capture.items)
					if (item.coveredBy.empty() && Contains(item.label, wording))
						return true;
				for (const std::string& window : capture.windows)
					if (Contains(window, wording))
						return true;
			}
			return false;
		}

		// Gives the log text written since the last mark to the window it was drawn in.
		// `nextStart`: the screen row where the text that follows this call starts, as far as the cursor knows (FLT_MAX: unknown).
		// `itemRow`: the top of the item that ends this stretch of text (FLT_MAX: none). A table cell starts with ImGui forgetting the row
		// it logged (LogLinePosY), so text followed by an item in a later cell of the row (a button in the last column) would otherwise
		// keep the row of an earlier stretch: every row of the table then reads as the first one and a lower row is never scrolled to.
		void AttributeText(ImGuiContext& context, ImGuiID nextWindow, ImGuiID nextInner, float nextStart, float itemRow = FLT_MAX)
		{
			Capture& capture = Seen();
			bool attributed = false;
			if (context.LogEnabled && (context.LogFlags & ImGuiLogFlags_OutputBuffer) != 0)
			{
				const std::size_t size = static_cast<std::size_t>(context.LogBuffer.size());
				if (size > capture.textMark)
				{
					auto entry = std::find_if(capture.windowText.begin(), capture.windowText.end(), [&](const auto& pair) { return (pair.first == capture.textWindow); });
					if (entry == capture.windowText.end())
						entry = capture.windowText.insert(capture.windowText.end(), { capture.textWindow, std::string() });
					entry->second.append(context.LogBuffer.c_str() + capture.textMark, size - capture.textMark);
					float row = context.LogLinePosY < FLT_MAX * 0.5f ? context.LogLinePosY : capture.textRow;
					if (context.LogLinePosY >= FLT_MAX * 0.5f && itemRow < FLT_MAX * 0.5f)
						row = itemRow;
					TextSegment segment;
					segment.root = capture.textWindow;
					segment.inner = capture.textInner;
					segment.high = row;
					segment.low = (!capture.segments.empty() && capture.segments.back().inner == capture.textInner) ? (std::min)(capture.segments.back().high, row) : row;
					// ImGui logs a row only as the text is drawn, so a segment knows where it ends. Where it starts is the cursor when the item
					// before it was added: without it a long stretch of text between two items (no ID, so no hook) would read as one row,
					// the one it ends at, and a line scrolled far above would seem to be in view.
					if (capture.textStart < FLT_MAX * 0.5f)
						segment.low = (std::min)(segment.low, capture.textStart);
					segment.text = Lower(std::string(context.LogBuffer.c_str() + capture.textMark, size - capture.textMark));
					capture.segments.push_back(std::move(segment));
					attributed = true;
				}
				capture.textMark = size;
				if (context.LogLinePosY < FLT_MAX * 0.5f)
					capture.textRow = context.LogLinePosY;
			}
			// Items that log no text (a table's id, a child ending) leave the start where it was: the text still begins after the last
			// item that had some, or where the window began.
			if (attributed || capture.textInner != nextInner || capture.textStart >= FLT_MAX * 0.5f)
				capture.textStart = nextStart;
			capture.textWindow = nextWindow;
			capture.textInner = nextInner;
		}

		// The rows of the line a match is on: a segment knows only the rows it starts and ends at, so the line is placed by
		// its number among the segment's lines (the whole segment would read as tall and send the scroll the wrong way).
		void MatchRows(const TextSegment& segment, std::size_t at, float lineHeight, float& low, float& high)
		{
			const auto lines = static_cast<float>(std::count(segment.text.begin(), segment.text.end(), '\n'));
			const auto before = static_cast<float>(std::count(segment.text.begin(), segment.text.begin() + static_cast<std::ptrdiff_t>((std::min)(at, segment.text.size())), '\n'));
			const float span = (std::max)(0.0f, segment.high - segment.low);
			low = lines > 0.5f ? segment.low + span * (before / lines) : segment.low;
			high = low + lineHeight;
		}

		bool WindowShown(const std::string& wanted)
		{
			const std::string query = Shown(wanted);
			for (const std::string& window : Seen().windows)
				if (Contains(window, query))
					return true;
			return false;
		}

		std::string SomeLabels()
		{
			std::string list;
			int count = 0;
			for (const SeenItem& item : Seen().items)
				if (!item.label.empty() && count < 12 && !Contains(list, "\"" + item.label + "\""))
				{
					list += (count++ > 0 ? ", \"" : "\"") + item.label + "\"";
				}
			return list;
		}

		ImGuiKey KeyNamed(const std::string& name)
		{
			const std::string key = Lower(name);
			if (key == "enter" || key == "return")
				return ImGuiKey_Enter;
			if (key == "escape" || key == "esc")
				return ImGuiKey_Escape;
			if (key == "tab")
				return ImGuiKey_Tab;
			if (key == "down")
				return ImGuiKey_DownArrow;
			if (key == "up")
				return ImGuiKey_UpArrow;
			if (key == "backspace")
				return ImGuiKey_Backspace;
			if (key == "delete" || key == "del")
				return ImGuiKey_Delete;
			if (key.size() >= 2 && key.size() <= 3 && key[0] == 'f' && std::isdigit(static_cast<unsigned char>(key[1])))
			{
				const int number = std::atoi(key.c_str() + 1);
				if (number >= 1 && number <= 12)
					return (static_cast<ImGuiKey>(ImGuiKey_F1 + number - 1));
			}
			return ImGuiKey_None;
		}

		// Words, with "quoted words" as one.
		std::vector<std::string> Words(const std::string& text, std::string& error)
		{
			std::vector<std::string> words;
			std::size_t at = 0;
			while (at < text.size())
			{
				while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at])))
					++at;
				if (at >= text.size())
					break;
				if (text[at] == '"')
				{
					const std::size_t close = text.find('"', at + 1);
					if (close == std::string::npos)
					{
						error = "a quote is not closed";
						return {};
					}
					words.push_back(text.substr(at + 1, close - at - 1));
					at = close + 1;
				}
				else
				{
					// A bare word may hold a quoted part, as in query="Agent loop": the quotes go, the spaces stay.
					std::string word;
					while (at < text.size() && !std::isspace(static_cast<unsigned char>(text[at])))
					{
						if (text[at] == '"')
						{
							const std::size_t close = text.find('"', at + 1);
							if (close == std::string::npos)
							{
								error = "a quote is not closed";
								return {};
							}
							word += text.substr(at + 1, close - at - 1);
							at = close + 1;
						}
						else
							word += text[at++];
					}
					words.push_back(word);
				}
			}
			return words;
		}
	}
}

// ImGui's test-engine hooks (IMGUI_ENABLE_TEST_ENGINE): every labelled item reports itself while it is drawn.
void ImGuiTestEngineHook_ItemAdd(ImGuiContext* context, ImGuiID id, const ImRect& itemRect, const ImGuiLastItemData*)
{
	// The text logged since the last item belongs to that item's window; from here on it is this item's.
	// Where that text starts: for a window registering itself the top of its content (its cursor is not set yet at that point, and a
	// scrolled window starts above its top edge), else the cursor, which is below the item just added.
	const ImGuiWindow* window = context->CurrentWindow;
	float start = FLT_MAX;
	if (window != nullptr)
		start = id == window->ID ? window->Pos.y + window->TitleBarHeight + window->WindowPadding.y - window->Scroll.y : window->DC.CursorPos.y;
	redsquirrel::AttributeText(*context, window != nullptr && window->RootWindow != nullptr ? window->RootWindow->ID : 0, window != nullptr ? window->ID : 0, start, id == (window != nullptr ? window->ID : 0) ? FLT_MAX : itemRect.Min.y);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext* context, ImGuiID id, const char* label, ImGuiItemStatusFlags)
{
	if (label == nullptr || label[0] == '\0')
		return;
	ImGuiContext& g = *context;
	ImGuiWindow* window = g.CurrentWindow;
	if (ImGui::FindWindowByName(label) != nullptr)
		return;   // a child window ends as an item of its parent: not something to click
	ImRect rect = g.LastItemData.Rect;
	const ImRect fullRect = rect;
	if (window != nullptr)
		rect.ClipWith(window->ClipRect);
	if (const ImGuiViewport* viewport = window != nullptr && window->Viewport != nullptr ? window->Viewport : ImGui::GetMainViewport())
		rect.ClipWith(ImRect(viewport->Pos, ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y)));
	bool clipped = false;
	if (rect.GetWidth() < 1.0f || rect.GetHeight() < 1.0f)
	{
		// Scrolled out of sight or clipped away: a person could not click it either, but could scroll to it. Only a probe frame
		// (clipping off) gets here; it keeps such an item when the window clips it vertically (scrolling brings it back).
		const bool scrollable = redsquirrel::Seen().probeNow && window != nullptr && fullRect.GetWidth() >= 1.0f && fullRect.GetHeight() >= 1.0f
			&& window->InnerRect.GetWidth() >= 1.0f && window->InnerRect.GetHeight() >= 1.0f
			&& fullRect.Min.x < window->InnerRect.Max.x && fullRect.Max.x > window->InnerRect.Min.x;   // InnerRect, not ClipRect: a child outside its parent's view has no clip rect left
		if (!scrollable)
			return;
		rect = fullRect;
		clipped = true;
	}
	redsquirrel::SeenItem item;
	item.clipped = clipped;
	item.innerWindowId = window != nullptr ? window->ID : 0;
	item.id = id;
	item.raw = label;
	item.shown = redsquirrel::ShownWithCase(label);
	item.label = redsquirrel::Lower(item.shown);
	item.window = window != nullptr && window->RootWindow != nullptr ? redsquirrel::Shown(window->RootWindow->Name) : std::string();
	item.rect = rect;
	item.disabled = (g.LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
	auto& building = redsquirrel::Seen().building;
	item.order = static_cast<int>(building.size());
	item.windowId = window != nullptr && window->RootWindow != nullptr ? window->RootWindow->ID : 0;
	building.push_back(std::move(item));
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...)
{
}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID)
{
	return nullptr;
}

namespace redsquirrel
{
	std::vector<GearItem> RedSquirrelUiScript::DrawnItems()
	{
		std::vector<GearItem> items;
		for (const SeenItem& seen : Seen().building)
			if (!seen.clipped)
				items.push_back({ seen.id, seen.shown, seen.raw, seen.window, seen.rect, seen.order });
		return items;
	}

	namespace
	{
		// Tooltips and popups/menus are drawn on top of every other window, whatever their place in ImGui's list is while the
		// frame is still running (the list is sorted only at the very end of the frame, after our hook).
		int OverlayRank(const RedSquirrelUiScript::CoverWindow& window)
		{
			return (window.tooltip ? 2 : (window.popup || window.modal) ? 1 : 0);
		}

		bool IsAbove(const std::vector<RedSquirrelUiScript::CoverWindow>& stack, std::size_t upper, std::size_t lower)
		{
			const int upperRank = OverlayRank(stack[upper]);
			const int lowerRank = OverlayRank(stack[lower]);
			return (upperRank != lowerRank ? upperRank > lowerRank : upper > lower);
		}
	}

	int RedSquirrelUiScript::CoveringWindow(const std::vector<CoverWindow>& backToFront, unsigned itemWindow, float x, float y)
	{
		const auto own = std::find_if(backToFront.begin(), backToFront.end(), [&](const CoverWindow& window) { return (window.id == itemWindow); });
		if (own == backToFront.end())
			return (-1);
		const std::size_t ownIndex = static_cast<std::size_t>(own - backToFront.begin());
		int best = -1;
		for (std::size_t index = 0; index < backToFront.size(); ++index)
		{
			const CoverWindow& window = backToFront[index];
			if (index == ownIndex || !IsAbove(backToFront, index, ownIndex))
				continue;
			if (window.noInputs || window.tooltip)
				continue;
			if (!(window.modal || (x >= window.minX && x < window.maxX && y >= window.minY && y < window.maxY)))
				continue;
			if (best < 0 || IsAbove(backToFront, index, static_cast<std::size_t>(best)))
				best = static_cast<int>(index);
		}
		return (best);
	}

	bool RedSquirrelUiScript::WindowHidden(const std::vector<CoverWindow>& backToFront, std::size_t index)
	{
		if (index >= backToFront.size())
			return false;
		const CoverWindow& below = backToFront[index];
		if (below.tooltip)
			return false;   // a tooltip is the topmost thing there is
		for (std::size_t above = 0; above < backToFront.size(); ++above)
		{
			const CoverWindow& window = backToFront[above];
			if (above == index || !IsAbove(backToFront, above, index))
				continue;
			if (window.noInputs || window.tooltip || !window.opaque)
				continue;
			if (window.minX <= below.minX && window.minY <= below.minY && window.maxX >= below.maxX && window.maxY >= below.maxY)
				return true;
		}
		return false;
	}

	void RedSquirrelUiScript::Install()
	{
		static bool installed = false;   // a recording may ask for the hooks after a script did
		if (installed)
			return;
		installed = true;
		ImGuiContext* context = ImGui::GetCurrentContext();
		context->TestEngineHookItems = true;
		// Dear ImGui's recoverable errors: kept with their window for the report; a script fails on any of them.
		context->ErrorCallback = [](ImGuiContext* ctx, void*, const char* message)
		{
			if (Seen().script != nullptr)
				Seen().script->NoteImGuiError(ctx->CurrentWindow != nullptr ? ctx->CurrentWindow->Name : "", message != nullptr ? message : "");
		};
		// Before the frame: the script's input for it. ImGui reads its input queue later in NewFrame.
		ImGuiContextHook before;
		before.Type = ImGuiContextHookType_NewFramePre;
		before.Callback = [](ImGuiContext*, ImGuiContextHook*)
		{
			if (Seen().script != nullptr)
				Seen().script->BeforeNewFrame(Seen().now);
		};
		ImGui::AddContextHook(context, &before);
		// After NewFrame: items and text are collected while the app draws. Logging is ImGui's own text capture; it
		// runs only for a step that reads text, because while it runs ImGui stops clipping long lists and texts.
		ImGuiContextHook started;
		started.Type = ImGuiContextHookType_NewFramePost;
		started.Callback = [](ImGuiContext* ctx, ImGuiContextHook*)
		{
			ctx->TestEngineHookItems = true;
			Seen().building.clear();
			Seen().windowText.clear();
			Seen().segments.clear();
			Seen().textMark = 0;
			Seen().textWindow = 0;
			Seen().textInner = 0;
			Seen().textRow = 0.0f;
			Seen().textStart = FLT_MAX;
			Seen().probeNow = Seen().probeNext;
			Seen().probeNext = false;
			// A probe frame logs too, even for a step that reads no text: ImGui skips a child window that lies outside its parent's
			// clip rectangle altogether unless it is logging, so a button inside such a child is never submitted and cannot be found.
			if (!ctx->LogEnabled && ctx->CurrentWindow != nullptr && Seen().script != nullptr && (Seen().script->WantsText() || Seen().probeNow))
			{
				ImGui::LogBegin(ImGuiLogFlags_OutputBuffer, 0);
				ctx->ItemUnclipByLog = Seen().probeNow;   // a probe frame: items and text scrolled out of view report themselves too
			}
		};
		ImGui::AddContextHook(context, &started);
		ImGuiContextHook ended;
		ended.Type = ImGuiContextHookType_EndFramePre;
		ended.Callback = [](ImGuiContext* ctx, ImGuiContextHook*)
		{
			Capture& capture = Seen();
			const bool logged = ctx->LogEnabled && (ctx->LogFlags & ImGuiLogFlags_OutputBuffer) != 0;
			AttributeText(*ctx, 0, 0, FLT_MAX);
			if (logged)
				ImGui::LogFinish();
			// The top-level windows back to front (g.Windows is the z order): who covers what.
			std::vector<RedSquirrelUiScript::CoverWindow> stack;
			std::vector<std::string> stackNames;
			for (ImGuiWindow* window : ctx->Windows)
			{
				if (!window->Active || window->Hidden || window->IsFallbackWindow || ((window->Flags & ImGuiWindowFlags_ChildWindow) != 0 && !window->DockIsActive))
					continue;
				// Only a window drawn in this very frame, open and with a size, can cover anything (one that was drawn earlier and is
				// not now - a place the person left - is not on screen).
				if (window->LastFrameActive != ctx->FrameCount || window->Collapsed || window->Size.x <= 0.0f || window->Size.y <= 0.0f)
					continue;
				RedSquirrelUiScript::CoverWindow cover;
				cover.id = window->ID;
				cover.minX = window->Pos.x;
				cover.minY = window->Pos.y;
				cover.maxX = window->Pos.x + window->Size.x;
				cover.maxY = window->Pos.y + window->Size.y;
				cover.noInputs = (window->Flags & ImGuiWindowFlags_NoMouseInputs) != 0;
				cover.tooltip = (window->Flags & ImGuiWindowFlags_Tooltip) != 0;
				cover.modal = (window->Flags & ImGuiWindowFlags_Modal) != 0;
				cover.popup = (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_ChildMenu)) != 0;
				cover.opaque = (window->Flags & ImGuiWindowFlags_NoBackground) == 0;
				stack.push_back(cover);
				stackNames.push_back(ShownWithCase(window->Name));
			}
			if (capture.probeNow)
			{
				// A probe frame only tells where things are scrolled to; what the person sees stays what the frames before it showed.
				ctx->ItemUnclipByLog = false;
				capture.probeNow = false;
				if (capture.script != nullptr)
					capture.script->NoteProbeFrame();
				capture.probeItems.clear();
				for (SeenItem& item : capture.building)
					if (item.clipped)
						capture.probeItems.push_back(std::move(item));
				capture.building.clear();
				capture.probeSegments.clear();
				for (TextSegment& segment : capture.segments)
				{
					const auto at = std::find_if(stack.begin(), stack.end(), [&](const RedSquirrelUiScript::CoverWindow& cover) { return (cover.id == segment.root); });
					if (segment.root == 0 || at == stack.end() || !RedSquirrelUiScript::WindowHidden(stack, static_cast<std::size_t>(at - stack.begin())))
						capture.probeSegments.push_back(std::move(segment));
				}
				capture.segments.clear();
				capture.probeReady = true;
				return;
			}
			capture.items = std::move(capture.building);
			capture.building.clear();
			// A window not in the stack yet (opened in this frame, hidden for its first frame) is the newest: it ranks above the
			// ordinary windows, as a popup or tooltip when its flags say so.
			std::vector<RedSquirrelUiScript::CoverWindow> rankStack = stack;
			for (const SeenItem& item : capture.items)
			{
				if (item.windowId == 0 || std::any_of(rankStack.begin(), rankStack.end(), [&](const RedSquirrelUiScript::CoverWindow& cover) { return (cover.id == item.windowId); }))
					continue;
				RedSquirrelUiScript::CoverWindow fresh;
				fresh.id = item.windowId;
				if (const ImGuiWindow* window = ImGui::FindWindowByID(item.windowId))
				{
					fresh.tooltip = (window->Flags & ImGuiWindowFlags_Tooltip) != 0;
					fresh.modal = (window->Flags & ImGuiWindowFlags_Modal) != 0;
					fresh.popup = (window->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_ChildMenu)) != 0;
				}
				rankStack.push_back(fresh);
			}
			std::map<ImGuiID, int> firstDrawn;
			for (const SeenItem& item : capture.items)
				firstDrawn.emplace(item.windowId, item.order);
			for (SeenItem& item : capture.items)
			{
				const auto own = std::find_if(rankStack.begin(), rankStack.end(), [&](const RedSquirrelUiScript::CoverWindow& cover) { return (cover.id == item.windowId); });
				item.windowRank = own != rankStack.end() ? OverlayRank(*own) : 0;
				item.windowFirst = firstDrawn[item.windowId];
				const int covering = RedSquirrelUiScript::CoveringWindow(stack, item.windowId, (item.rect.Min.x + item.rect.Max.x) * 0.5f, (item.rect.Min.y + item.rect.Max.y) * 0.5f);
				item.coveredBy = covering >= 0 ? stackNames[static_cast<std::size_t>(covering)] : std::string();
				if (covering >= 0 && item.coveredBy.empty())
					item.coveredBy = "another window";
			}
			if (logged)
				capture.text.clear();   // else the last text read stays, as before
			capture.windows.clear();
			for (const auto& [windowId, text] : capture.windowText)
			{
				if (!logged)
					break;
				const auto at = std::find_if(stack.begin(), stack.end(), [&](const RedSquirrelUiScript::CoverWindow& cover) { return (cover.id == windowId); });
				if (windowId == 0 || at == stack.end() || !RedSquirrelUiScript::WindowHidden(stack, static_cast<std::size_t>(at - stack.begin())))
					capture.text += Lower(text);
			}
			for (std::size_t index = 0; index < stack.size(); ++index)
				if (!RedSquirrelUiScript::WindowHidden(stack, index))
					capture.windows.push_back(Lower(stackNames[index]));
		};
		ImGui::AddContextHook(context, &ended);
	}

	bool RedSquirrelUiScript::ParseLine(const std::string& text, int line, Step& step, std::string& error)
	{
		step = Step{};
		step.line = line;
		step.source = text;
		std::vector<std::string> words = Words(text, error);
		if (!error.empty() || words.empty())
			return false;
		step.verb = Lower(words[0]);
		const auto need = [&](std::size_t count) { if (words.size() < count) error = "\"" + step.verb + "\" needs more words"; return (words.size() >= count); };
		if (step.verb == "click" || step.verb == "hover")
		{
			if (!need(2))
				return false;
			step.argument = words[1];
			if (words.size() >= 4 && Lower(words[2]) == "in")
				step.window = words[3];
			else if (words.size() > 2)
			{
				error = "after the label only in \"window\" may follow";
				return false;
			}
			return true;
		}
		if (step.verb == "expect")
		{
			if (!need(3))
				return false;
			std::size_t at = 1;
			if (Lower(words[at]) == "no")
			{
				step.negated = true;
				++at;
			}
			if (!need(at + 1))
				return false;
			step.verb = "expect " + Lower(words[at]);
			step.argument = words.size() > at + 1 ? words[at + 1] : std::string();
			if (step.verb == "expect screenshot")
			{
				// expect screenshot "name" [tolerance=<percent>] [mask=x,y,w,h;...]
				if (step.negated)
				{
					error = "there is no expect no screenshot";
					return false;
				}
				if (step.argument.empty())
				{
					error = "\"expect screenshot\" needs a name";
					return false;
				}
				for (std::size_t index = at + 2; index < words.size(); ++index)
				{
					const std::string word = words[index];
					if (word.rfind("tolerance=", 0) == 0)
					{
						char* end = nullptr;
						step.tolerance = std::strtod(word.c_str() + 10, &end);
						if (word.size() == 10 || *end != 0 || step.tolerance < 0.0 || step.tolerance > 100.0)
						{
							error = "tolerance=<percent between 0 and 100>";
							return false;
						}
					}
					else if (word.rfind("mask=", 0) == 0)
					{
						std::vector<GoldenMask> parsed;
						if (!ParseGoldenMasks(word.substr(5), parsed, error))
							return false;
						step.masks += (step.masks.empty() ? "" : ";") + word.substr(5);
					}
					else
					{
						error = "expect screenshot \"name\" [tolerance=<percent>] [mask=x,y,w,h;x,y,w,h]";
						return false;
					}
				}
				return true;
			}
			if (words.size() == at + 4 && Lower(words[at + 2]) == "in" && step.verb == "expect item")
				step.window = words[at + 3];
			else if (words.size() > at + 2)
			{
				error = "only expect item takes in \"window\" after what to look for";
				return false;
			}
			if (step.verb != "expect text" && step.verb != "expect window" && step.verb != "expect screenshot" && step.verb != "expect item" && step.verb != "expect clipboard" && step.verb != "expect state")
			{
				error = "expect text|window|item|clipboard|state|screenshot";
				return false;
			}
			if (step.argument.empty() && step.verb != "expect clipboard")
			{
				error = "\"" + step.verb + "\" needs what to look for";
				return false;
			}
			return true;
		}
		if (step.verb == "wait" && words.size() >= 2 && Lower(words[1]) == "ready")
		{
			// wait ready [index]: until the app says it is ready (see ui_state app_ready, repo_open, index_ready).
			step.verb = "wait ready";
			if (words.size() == 3 && Lower(words[2]) == "index")
				step.argument = "index";
			else if (words.size() > 2)
			{
				error = "wait ready [index]";
				return false;
			}
			return true;
		}
		if (step.verb == "wait" || step.verb == "timeout")
		{
			if (!need(2))
				return false;
			try
			{
				step.seconds = std::stod(words[1]);
			}
			catch (...)
			{
				error = "\"" + words[1] + "\" is not a number of seconds";
				return false;
			}
			return true;
		}
		if (step.verb == "type" || step.verb == "screenshot" || step.verb == "place" || step.verb == "scene")
		{
			if (!need(2))
				return false;
			step.argument = words[1];
			static const char* const places[] = { "ask", "atlas", "pr", "memory", "home", "flows" };
			if (step.verb == "place" && std::none_of(std::begin(places), std::end(places), [&step](const char* place) { return (Lower(step.argument) == place); }))
			{
				error = "place ask|atlas|pr|memory|home|flows";
				return false;
			}
			return true;
		}
		if (step.verb == "scroll")
		{
			if (!need(2))
				return false;
			step.argument = Lower(words[1]);
			if (step.argument != "down" && step.argument != "up")
			{
				error = "scroll down|up [wheel steps]";
				return false;
			}
			if (words.size() > 2)
			{
				// Wheel steps: a long page has more than the default 30 steps to scroll past what the line wants to reach.
				try
				{
					step.seconds = std::stod(words[2]);
				}
				catch (const std::exception&)
				{
					error = "\"" + words[2] + "\" is not a number of wheel steps";
					return false;
				}
				if (step.seconds <= 0.0)
				{
					error = "wheel steps must be above 0";
					return false;
				}
			}
			return true;
		}
		if (step.verb == "press")
		{
			if (!need(2))
				return false;
			step.argument = words[1];
			if (KeyNamed(step.argument) == ImGuiKey_None)
			{
				error = "unknown key \"" + step.argument + "\" (Enter, Escape, Tab, Up, Down, Backspace, Delete, F1-F12)";
				return false;
			}
			return true;
		}
		if (step.verb == "do" || step.verb == "refuse")
		{
			if (!need(2))
				return false;
			step.argument = words[1];
			for (std::size_t at = 2; at < words.size(); ++at)
			{
				if (words[at].find('=') == std::string::npos || words[at].front() == '=')
				{
					error = "after the action id only name=value words may follow";
					return false;
				}
				step.extra.push_back(words[at]);
			}
			return true;
		}
		if (step.verb == "allow")
		{
			if (words.size() != 2 || Lower(words[1]) != "freeze")
			{
				error = "allow freeze";
				return false;
			}
			step.verb = "allow freeze";
			return true;
		}
		if (step.verb == "dump")
			return true;
		error = "unknown step \"" + words[0] + "\"";
		return false;
	}

	bool RedSquirrelUiScript::Load(const std::filesystem::path& file, std::string& error)
	{
		MarkUiThread();   // the thread that loads the script runs the frames
		EnableThreadChecksForUiScript();
		std::ifstream input(file);
		if (!input)
		{
			error = "cannot read " + file.string();
			return false;
		}
		scriptFile = file;
		steps.clear();
		std::string text;
		int line = 0;
		while (std::getline(input, text))
		{
			++line;
			if (!text.empty() && text.back() == '\r')
				text.pop_back();
			const std::size_t first = text.find_first_not_of(" \t");
			if (first == std::string::npos || text[first] == '#')
				continue;
			Step step;
			std::string problem;
			if (!ParseLine(text.substr(first), line, step, problem))
			{
				error = file.filename().string() + ":" + std::to_string(line) + ": " + problem;
				return false;
			}
			steps.push_back(step);
		}
		Seen().script = this;
		finished = steps.empty();
		return true;
	}

	void RedSquirrelUiScript::NoteImGuiError(const std::string& window, const std::string& message)
	{
		for (ImGuiError& known : imguiErrors)
			if (known.window == window && known.message == message)
			{
				++known.count;
				return;
			}
		ImGuiError error;
		error.window = window;
		error.message = message;
		error.line = (current < steps.size()) ? steps[current].line : 0;
		error.count = 1;
		imguiErrors.push_back(error);
	}

	std::string RedSquirrelUiScript::PlaybookWords(const std::string& lowerWords)
	{
		return RenamedWords(lowerWords);
	}

	bool RedSquirrelUiScript::RangeVisible(float low, float high, float viewLow, float viewHigh)
	{
		return ((std::min)(high, viewHigh) - (std::max)(low, viewLow) >= 1.0f);
	}

	float RedSquirrelUiScript::ScrollToReveal(float scroll, float scrollMax, float viewLow, float viewHigh, float low, float high)
	{
		const float viewHeight = viewHigh - viewLow;
		if (viewHeight < 1.0f || (high - low <= viewHeight && low >= viewLow && high <= viewHigh))
			return scroll;
		float wanted = scroll;
		if (high - low <= viewHeight)
			wanted = scroll + ((low + high) * 0.5f - (viewLow + viewHigh) * 0.5f);   // centred, like a person who stops when it is in the middle
		else if (low >= viewLow && low < viewHigh)
			wanted = scroll + viewHeight * 0.8f;   // starts in view and goes on below: read on by a page
		else if (low >= viewHigh)
			wanted = scroll + (low - viewLow);   // comes in from its top
		else if (high > viewHigh)
			wanted = scroll + viewHeight * 0.8f;   // spans the whole view and the text is not in it: a page further
		else
			wanted = scroll + (high - viewHigh);   // above: its bottom to the bottom of the view
		return ((std::max)(0.0f, (std::min)(wanted, scrollMax)));
	}

	bool RedSquirrelUiScript::SeekScrolledTarget(const Step& step, bool exactOnly)
	{
		Capture& capture = Seen();
		if (settleFrames > 0)
		{
			--settleFrames;   // a scroll is on its way: look again when it has arrived
			return true;
		}
		// A target that is merely late (a page still loading) needs no looking around: a person waits a moment before scrolling.
		// Probe frames render everything unclipped, which is slow on a big page, so they start only after the target was missing for a while.
		if (!capture.probeReady && lookFrames++ < kProbeAfterFrames)
			return false;
		const std::string query = Lower(step.argument);
		const std::string renamedQuery = RenamedWords(query);   // a script's old "flow" and "chain" words also find the "playbook" texts when seeking
		// Where the wanted thing lies: the window it was drawn in and its screen rows (from the last probe frame).
		ImGuiID inner = 0;
		float low = 0.0f;
		float high = 0.0f;
		bool located = false;
		if (capture.probeReady)
		{
			++exactLooks;
			// Every match, above the view as well as below: the one nearest to what the window shows wins (not the first one, and
			// not one further down while another is just above).
			float best = FLT_MAX;
			bool bestNeedsScroll = false;
			const auto consider = [&](ImGuiID matchInner, float matchLow, float matchHigh)
			{
				// How far the range lies from what the scrolling windows around it show (the window it is in and its parents). A child
				// window outside its parent's view has no clip rect left, so the views are the windows' inner rects. A match that is
				// in view everywhere already needs no scrolling: when it is not shown all the same (clipped away by a narrow cell, say) it
				// must not hold back a match that scrolling can bring in.
				float distance = 0.0f;
				bool needsScroll = false;
				for (const ImGuiWindow* matchWindow = ImGui::FindWindowByID(matchInner); matchWindow != nullptr; matchWindow = ((matchWindow->Flags & ImGuiWindowFlags_ChildWindow) != 0 ? matchWindow->ParentWindow : nullptr))
				{
					if (!matchWindow->Active || matchWindow->ScrollMax.y <= 0.0f)
						continue;
					const float viewLow = matchWindow->InnerRect.Min.y;
					const float viewHigh = matchWindow->InnerRect.Max.y;
					const float gap = matchHigh < viewLow ? viewLow - matchHigh : matchLow > viewHigh ? matchLow - viewHigh : 0.0f;
					if (gap > 0.0f)
						needsScroll = true;
					distance = (std::max)(distance, gap);
				}
				if (!located || (needsScroll && !bestNeedsScroll) || (needsScroll == bestNeedsScroll && distance < best))
				{
					best = distance;
					bestNeedsScroll = needsScroll;
					inner = matchInner;
					low = matchLow;
					high = matchHigh;
					located = true;
				}
			};
			for (const SeenItem& candidate : capture.probeItems)
			{
				const bool matches = step.verb == "expect text" ? (Contains(candidate.label, query) || (!renamedQuery.empty() && Contains(candidate.label, renamedQuery)))
					: (FindItemIn({ candidate }, step.argument, step.window, false) != nullptr && (!exactOnly || IsExactMatch(candidate, step.argument)));
				if (matches)
					consider(candidate.innerWindowId, candidate.rect.Min.y, candidate.rect.Max.y);
			}
			if (step.verb == "expect text")
			{
				const float lineHeight = ImGui::GetTextLineHeight();
				for (const std::string& wording : { query, renamedQuery })
				{
					if (wording.empty())
						continue;
					for (const TextSegment& segment : capture.probeSegments)
						for (std::size_t at = segment.text.find(wording); at != std::string::npos; at = segment.text.find(wording, at + 1))
						{
							float matchLow = 0.0f;
							float matchHigh = 0.0f;
							MatchRows(segment, at, lineHeight, matchLow, matchHigh);
							consider(segment.inner, matchLow, matchHigh);
						}
				}
			}
		}
		if (!located)
		{
			capture.probeNext = !capture.probeNow && (probeLooks++ % kProbeEvery) == 0;   // now and then looks at what is scrolled away
			return false;
		}
		// Scroll the window it is in and the scrolling windows around it, the inner one first: what each one moved is gone from the next.
		bool scrolled = false;
		for (ImGuiWindow* window = ImGui::FindWindowByID(inner); window != nullptr; window = ((window->Flags & ImGuiWindowFlags_ChildWindow) != 0 ? window->ParentWindow : nullptr))
		{
			if (!window->Active || window->ScrollMax.y <= 0.0f)
				continue;
			const float viewLow = window->InnerRect.Min.y;
			const float viewHigh = window->InnerRect.Max.y;
			const float target = ScrollToReveal(window->Scroll.y, window->ScrollMax.y, viewLow, viewHigh, low, high);
			if (std::fabs(target - window->Scroll.y) < 0.5f)
				continue;
			if (std::none_of(scrolledFrom.begin(), scrolledFrom.end(), [&](const std::pair<unsigned, float>& memo) { return (memo.first == window->ID); }))
				scrolledFrom.emplace_back(window->ID, window->Scroll.y);
			ImGui::SetScrollY(window, target);
			const float moved = target - window->Scroll.y;
			low -= moved;
			high -= moved;
			scrolled = true;
		}
		capture.probeReady = false;
		capture.probeItems.clear();
		capture.probeSegments.clear();
		if (scrolled)
			settleFrames = 3;
		else
			capture.probeNext = !capture.probeNow && (probeLooks++ % kProbeEvery) == 0;   // nothing left to scroll here: keep looking (it may be elsewhere)
		return scrolled;
	}

	bool RedSquirrelUiScript::RestoreScrolls()
	{
		bool restored = false;
		for (const std::pair<unsigned, float>& memo : scrolledFrom)
			if (ImGuiWindow* window = ImGui::FindWindowByID(memo.first); window != nullptr && window->Active && std::fabs(window->Scroll.y - memo.second) >= 0.5f)
			{
				ImGui::SetScrollY(window, (std::min)(memo.second, window->ScrollMax.y));
				restored = true;
			}
		scrolledFrom.clear();
		return restored;
	}

	void RedSquirrelUiScript::BeforeNewFrame(double)
	{
		// A script run reports a recoverable error instead of stopping on its assert; the report fails the script.
		ImGui::GetIO().ConfigErrorRecoveryEnableAssert = false;
		if (finished || current >= steps.size())
			return;
		ImGuiIO& io = ImGui::GetIO();
		const Step& step = steps[current];
		if (step.verb == "click" || step.verb == "hover")
		{
			// The next pointer step takes the mouse once it has aimed. Until then the pointer stays where the last hover left it: else a
			// focused window follows the real cursor at once, the hover panel closes, and what the step looks for is gone before it is seen.
			if (phase == 0 && holdingHover)
				io.AddMousePosEvent(targetX, targetY);
			else
				holdingHover = false;
		}
		else if (holdingHover)
			io.AddMousePosEvent(targetX, targetY);   // the backend would otherwise report the real cursor and the tooltip closes
		if (phase == 0)
			return;
		if (step.verb == "click" || step.verb == "hover")
		{
			// The place every frame: the backend may report the real cursor first (outside the window, unfocused).
			io.AddMousePosEvent(targetX, targetY);
			if (phase == 2 && step.verb == "click")
				io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
			else if (phase == 3 && step.verb == "click")
				io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
		}
		else if (step.verb == "type" && phase == 1)
			io.AddInputCharactersUTF8(step.argument.c_str());
		else if (step.verb == "press")
			io.AddKeyEvent(KeyNamed(step.argument), phase == 1);
		else if (step.verb == "scroll")
		{
			// The wheel over what the last hover pointed at, else over the middle of the screen: the panel under it scrolls.
			if (holdingHover)
				io.AddMousePosEvent(targetX, targetY);
			else
				io.AddMousePosEvent(io.DisplaySize.x * 0.6f, io.DisplaySize.y * 0.5f);
			if (phase == 2)
				{
				const float steps = step.seconds > 0.0 ? static_cast<float>(step.seconds) : 30.0f;
				io.AddMouseWheelEvent(0.0f, (step.argument == "down") ? -steps : steps);
			}
		}
	}

	void RedSquirrelUiScript::Finish(bool passed, const std::string& detail, double now, const std::string& screenshot)
	{
		Outcome outcome;
		outcome.line = steps[current].line;
		outcome.source = steps[current].source;
		outcome.passed = passed;
		outcome.detail = detail;
		outcome.screenshot = screenshot;
		outcome.seconds = stepStarted >= 0.0 ? now - stepStarted : 0.0;
		outcomes.push_back(outcome);
		if (current + 1 >= steps.size())
			scriptEndedAt = now;
		Seen().probeReady = false;
		Seen().probeNext = false;
		settleFrames = 0;
		lookFrames = 0;
		probeLooks = 0;
		exactLooks = 0;
		restoreFrames = 0;
		scrolledFrom.clear();
		++current;
		phase = 0;
		stepStarted = -1.0;
		finished = current >= steps.size();
	}

	std::optional<std::filesystem::path> RedSquirrelUiScript::AfterFrame(double now)
	{
		Seen().now = now;
		if (finished)
			return std::nullopt;
		if (scriptStartedAt < 0.0)
			scriptStartedAt = now;
		if (stepStarted < 0.0)
			stepStarted = now;
		const Step& step = steps[current];
		Seen().probeNext = false;
		frameAllowsFreeze = (current == allowedStep);
		frameLine = step.line;
		const bool late = now - stepStarted > stepTimeout;
		const auto fail = [&](const std::string& detail) -> std::optional<std::filesystem::path>
		{
			// The frame as it was when the step gave up: the picture says why more often than the words.
			char name[48];
			std::snprintf(name, sizeof(name), "fail-line%03d.png", step.line);
			Finish(false, detail, now, name);
			return (shotsFolder / name);
		};

		if (!appReadyChecked)
		{
			// Before the first step of every script: the window has drawn and the startup repository list has arrived. Up to 90 s;
			// then step 1 fails with the state, and the script goes on.
			std::string state = actions.uiState ? actions.uiState() : std::string();
			state.erase(std::remove(state.begin(), state.end(), '"'), state.end());
			std::replace(state.begin(), state.end(), ':', '=');
			if (!actions.uiState || state.find("app_ready=yes") != std::string::npos)
			{
				appReadyChecked = true;
				stepStarted = now;   // step 1 gets its own time
			}
			else if (now - stepStarted > 90.0)
			{
				appReadyChecked = true;
				return (fail("the app was not ready after 90 s (app_ready=yes missing); state: " + state.substr(0, 300)));
			}
			else
				return std::nullopt;
		}

		if (step.verb == "click" || step.verb == "hover")
		{
			if (phase == 0)
			{
				const SeenItem* covered = nullptr;
				const SeenItem* item = FindItem(step.argument, step.window, false, &covered);
				if (item == nullptr || (step.verb == "click" && item->disabled))
				{
					if (item == nullptr && covered == nullptr)
						SeekScrolledTarget(step);   // scrolled out of its window: a person scrolls to it
					if (late)
						return (fail(item == nullptr && covered != nullptr ? "\"" + step.argument + "\" is covered by \"" + covered->coveredBy + "\"" : item != nullptr ? "\"" + step.argument + "\" is there but disabled"
							: "no \"" + step.argument + "\"" + (step.window.empty() ? "" : " in \"" + step.window + "\"") + " on the screen; seen: " + SomeLabels()));
					return std::nullopt;
				}
				// Only a partial match is in view: a row named exactly wins over it even when it is scrolled out of sight, so look for it first
				// (once, and only where something scrolls); without one, the partial match is the fallback.
				if (!IsExactMatch(*item, step.argument) && (exactLooks == 0 || settleFrames > 0) && AnyScrollingWindow())
				{
					SeekScrolledTarget(step, true);
					return std::nullopt;
				}
				targetX = (item->rect.Min.x + item->rect.Max.x) * 0.5f;
				targetY = (item->rect.Min.y + item->rect.Max.y) * 0.5f;
				targetId = item->id;
				{
					char where[160];
					std::snprintf(where, sizeof(where), "aimed at \"%s\" in \"%s\" at (%.0f,%.0f)-(%.0f,%.0f)", item->shown.c_str(), item->window.c_str(),
						item->rect.Min.x, item->rect.Min.y, item->rect.Max.x, item->rect.Max.y);
					aimNote = where;
				}
				clickLost = false;
				phase = 1;
				return std::nullopt;
			}
			if (step.verb == "click" && phase <= 2)
			{
				// The item can turn disabled between the look and the press (a task starts after the page opened): a person waits
				// for it to become active, so the press is taken back to the look. From phase 2 the button is down already: the release is still due, then the click starts again. Not checked after the release (phase 3): the click has fired then, and what it opened (a popup over the button) must not count as a lost click.
				bool active = false;
				bool moved = false;
				for (const SeenItem& seenItem : Seen().items)
					if (seenItem.id == targetId && seenItem.coveredBy.empty())
					{
						active = active || !seenItem.disabled;
						// A page that fills in after it opened (rows arrive from a worker) pushes the target away: a person aims again.
						moved = moved || std::fabs((seenItem.rect.Min.x + seenItem.rect.Max.x) * 0.5f - targetX) > 1.0f
							|| std::fabs((seenItem.rect.Min.y + seenItem.rect.Max.y) * 0.5f - targetY) > 1.0f;
					}
				if (active && moved && phase < 2)
				{
					phase = 0;
					return std::nullopt;
				}
				// The page moved in the frame of the press (a job finished and its row went from Running to Past): the button is
				// no longer under the pointer, so the click will not land. Release, then aim again, as for a button that went away.
				if (active && moved && phase == 2)
					clickLost = true;
				if (!active)
				{
					if (phase >= 2)
						clickLost = true;
					else
					{
						phase = 0;
						return std::nullopt;
					}
				}
			}
			if (step.verb == "click" && phase == 4 && clickLost)
			{
				clickLost = false;
				phase = 0;
				return std::nullopt;
			}
			if (step.verb == "hover" && phase >= 1)
			{
				if (++phase > 12)   // long enough for a hover panel or a tooltip to open
				{
					holdingHover = true;
					Finish(true, "", now);
				}
				return std::nullopt;
			}
			if (++phase > 4)
				Finish(true, step.verb == "click" ? aimNote : std::string(), now);
			return std::nullopt;
		}
		if (step.verb == "type")
		{
			if (phase == 0)
				phase = 1;
			else
				Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "press")
		{
			if (++phase > 2)
				Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "scroll")
		{
			if (++phase > 4)
				Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "wait")
		{
			if (now - stepStarted >= step.seconds)
				Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "wait ready")
		{
			// The app has drawn and listed its repositories, a repository is open and (with `index`) its index is not being built.
			// Up to 90 s, or the step timeout when that is longer: a loaded PC opens a big repository slowly.
			std::string state = actions.uiState ? actions.uiState() : std::string();
			state.erase(std::remove(state.begin(), state.end(), '"'), state.end());
			std::replace(state.begin(), state.end(), ':', '=');
			const auto has = [&state](const char* key) { return (state.find(std::string(key) + "=yes") != std::string::npos); };
			const bool ready = has("app_ready") && has("repo_open") && (step.argument != "index" || has("index_ready"));
			if (ready)
			{
				if (++phase > 1)   // two frames running
					Finish(true, "", now);
				return std::nullopt;
			}
			phase = 0;
			if (now - stepStarted > (std::max)(stepTimeout, 90.0))
				return (fail(std::string("the app was not ready after ") + std::to_string(static_cast<int>((std::max)(stepTimeout, 90.0))) + " s (needs app_ready=yes, repo_open=yes"
					+ (step.argument == "index" ? ", index_ready=yes" : "") + "); state: " + state.substr(0, 300)));
			return std::nullopt;
		}
		if (step.verb == "allow freeze")
		{
			allowedStep = current + 1;   // set before Finish moves on
			Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "timeout")
		{
			stepTimeout = step.seconds;
			Finish(true, "", now);
			return std::nullopt;
		}
		// Before the generic expect branch below, which would wait for text that never comes.
		if (step.verb == "expect screenshot")
		{
			// A golden picture is of a settled page: while a card still shows its grey bars (the app says home_loading=yes) a person would
			// wait for it, up to most of the step's time.
			if (actions.uiState && now - stepStarted < (std::min)(stepTimeout * 0.75, 15.0))
			{
				std::string state = actions.uiState();
				state.erase(std::remove(state.begin(), state.end(), '"'), state.end());
				std::replace(state.begin(), state.end(), ':', '=');
				if (state.find("home_loading=yes") != std::string::npos)
					return std::nullopt;
			}
			// Taken like `screenshot`; the comparison waits for the end of the run (CompareScreenshots), when the PNG is written.
			std::string name = step.argument;
			if (name.size() >= 4 && name.substr(name.size() - 4) == ".png")
				name.erase(name.size() - 4);
			GoldenCheck check;
			check.outcome = outcomes.size();
			check.name = name;
			check.tolerance = step.tolerance;
			check.masks = step.masks;
			goldenChecks.push_back(check);
			Finish(true, "taken, compared when the run ends", now, name + ".png");
			return (shotsFolder / (name + ".png"));
		}
		if (step.verb.rfind("expect ", 0) == 0)
		{
			if (restoreFrames > 0)
			{
				// The step scrolled only to look: the page is back where it was before the next step starts.
				if (--restoreFrames == 0)
					Finish(true, "", now);
				return std::nullopt;
			}
			bool shown = false;
			const SeenItem* coveredItem = nullptr;
			if (step.verb == "expect text")
				shown = TextShown(step.argument);
			else if (step.verb == "expect window")
				shown = WindowShown(step.argument);
			else if (step.verb == "expect item")
				shown = FindItem(step.argument, step.window, false, &coveredItem) != nullptr;
			else if (step.verb == "expect state")
			{
				// The state as name=value words without quotes, so a script can say place=pr or ran=true.
				std::string state = actions.uiState ? actions.uiState() : std::string();
				state.erase(std::remove(state.begin(), state.end(), '"'), state.end());
				std::replace(state.begin(), state.end(), ':', '=');
				// The wanted words get the same ':' to '=' as the state, so a value with a time in it (nightly_next="2026-11-16 02:30") can match.
				std::string wanted = step.argument;
				std::replace(wanted.begin(), wanted.end(), ':', '=');
				shown = (state.find(wanted) != std::string::npos);
			}
			else
			{
				const char* clipboard = ImGui::GetClipboardText();
				const std::string text = clipboard != nullptr ? clipboard : "";
				shown = step.argument.empty() ? !text.empty() : Contains(Lower(text), Lower(step.argument));
			}
			if (!shown && !step.negated && (step.verb == "expect text" || step.verb == "expect item") && coveredItem == nullptr)
				SeekScrolledTarget(step);   // below the fold of a scrolling window: a person scrolls down to read it
			if (shown != step.negated)
			{
				if (++phase > 1)   // so in two frames running, not a flicker
				{
					if (RestoreScrolls())
						restoreFrames = 4;   // the scroll back arrives within a frame or two; the next step looks at the page as it was
					else
						Finish(true, "", now);
					return std::nullopt;
				}
			}
			else
				phase = 0;
			if (late)
				return (fail(!step.negated && coveredItem != nullptr ? "\"" + step.argument + "\" is covered by \"" + coveredItem->coveredBy + "\"" : step.negated ? "still there after " + std::to_string(static_cast<int>(stepTimeout)) + " s"
					: "not there after " + std::to_string(static_cast<int>(stepTimeout)) + " s" + ClipboardNote(step)));
			return std::nullopt;
		}
		if (step.verb == "screenshot")
		{
			std::string name = step.argument;
			if (name.size() < 4 || name.substr(name.size() - 4) != ".png")
				name += ".png";
			Finish(true, "", now, name);
			return (shotsFolder / name);
		}
		if (step.verb == "place" || step.verb == "scene")
		{
			if (phase == 0)
			{
				if (step.verb == "place" && actions.showPlace)
					actions.showPlace(Lower(step.argument));
				else if (step.verb == "scene" && actions.showScene)
					actions.showScene(Lower(step.argument));
				else
					return (fail("the app gave the script no way to do this"));
				phase = 1;
			}
			else if (++phase > 20)   // a third of a second for the place to come up
				Finish(true, "", now);
			return std::nullopt;
		}
		if (step.verb == "do" || step.verb == "refuse")
		{
			if (phase == 0)
			{
				if (!actions.doAction)
					return (fail("the app gave the script no actions"));
				std::vector<std::pair<std::string, std::string>> arguments;
				for (const std::string& word : step.extra)
					arguments.push_back({ word.substr(0, word.find('=')), word.substr(word.find('=') + 1) });
				const auto [ok, text] = actions.doAction(step.argument, arguments, step.verb == "do");
				if (step.verb == "do" && !ok)
					return (fail(step.argument + ": " + text));
				if (step.verb == "refuse" && ok)
					return (fail(step.argument + " was not refused for an AI caller: " + text));
				phase = 1;
			}
			else if (++phase > 6)   // a few frames for the screen to follow
			{
				// A hook that works off the UI thread (git, files) is waited for, up to 90 s; the frames go on meanwhile.
				if (actions.actionsPending && actions.actionsPending() && now - stepStarted < 90.0)
					phase = 7;
				else
					Finish(true, "", now);
			}
			return std::nullopt;
		}
		if (step.verb == "dump")
		{
			// Everything the script can click and read in this frame: for writing scripts.
			std::error_code ignored;
			std::filesystem::create_directories(shotsFolder, ignored);
			std::ofstream dump(shotsFolder / ("dump-line" + std::to_string(step.line) + ".txt"));
			dump << "# windows\n";
			for (const std::string& window : Seen().windows)
				dump << window << "\n";
			dump << "\n# items: label | id | window | x y w h | disabled\n";
			for (const SeenItem& item : Seen().items)
				dump << item.label << " | " << IdPart(item.raw) << " | " << item.window << " | " << static_cast<int>(item.rect.Min.x) << " "
					 << static_cast<int>(item.rect.Min.y) << " " << static_cast<int>(item.rect.GetWidth()) << " " << static_cast<int>(item.rect.GetHeight())
					 << (item.disabled ? " | disabled" : "") << "\n";
			dump << "\n# text\n" << Seen().text << "\n";
			if (actions.uiState)
				dump << "\n# state\n" << actions.uiState() << "\n";
			Finish(true, "", now);
			return std::nullopt;
		}
		return (fail("unknown step"));
	}

	void RedSquirrelUiScript::NoteFrame(double now, double frameMilliseconds, const std::string& waitName, double waitMilliseconds, const std::string& place)
	{
		if (firstFrame < 0.0)
			firstFrame = now;
		const bool captured = frameCaptured;
		frameCaptured = false;   // only the one frame
		const bool probed = frameProbed;
		frameProbed = false;     // a probe frame renders everything unclipped: its length is the runner's, not a freeze
		if (finished && !outcomes.empty())
			return;   // the script is over; closing may be slow
		const bool waited = !waitName.empty() && frameMilliseconds > kFreezeWaitMilliseconds;
		if (!waited && frameMilliseconds <= kFreezeAnyMilliseconds)
			return;
		if (now - firstFrame < kFreezeGraceSeconds || frameAllowsFreeze || captured || probed)
			return;
		Freeze freeze;
		freeze.at = now - firstFrame;
		freeze.milliseconds = frameMilliseconds;
		freeze.place = place;
		freeze.waitName = waitName;
		freeze.waitMilliseconds = waitMilliseconds;
		freeze.line = frameLine;
		freezes.push_back(freeze);
	}

	int RedSquirrelUiScript::Passed() const
	{
		return (static_cast<int>(std::count_if(outcomes.begin(), outcomes.end(), [](const Outcome& outcome) { return outcome.passed; })));
	}

	int RedSquirrelUiScript::Failed() const
	{
		return (static_cast<int>(outcomes.size()) - Passed() + static_cast<int>(steps.size() - (std::min)(steps.size(), outcomes.size())) + (freezes.empty() ? 0 : 1) + (imguiErrors.empty() ? 0 : 1) + (ThreadCheckFailed() ? 1 : 0));
	}

	std::filesystem::path RedSquirrelUiScript::WriteStartedStub() const
	{
		std::error_code ignored;
		std::filesystem::create_directories(shotsFolder, ignored);
		nlohmann::json stub;
		stub["script"] = scriptFile.string();
		stub["state"] = "started";
		stub["detail"] = "started, not finished";
		stub["passed"] = 0;
		stub["failed"] = 1;
		stub["steps"] = nlohmann::json::array();
		std::ofstream(shotsFolder / "report.json") << stub.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
		std::ofstream(shotsFolder / "report.md") << "# " << scriptFile.filename().string() << ": 0 passed, 1 failed (started, not finished)\n\n"
			<< "The script started (" << steps.size() << " steps) and has not written its report yet. If this text is still here after the run, "
			<< "the app died or was killed before the last step.\n";
		return (shotsFolder / "report.md");
	}

	bool RedSquirrelUiScript::ThreadCheckWarnRequested()
	{
		std::string text;
#ifdef _WIN32
		char* value = nullptr;
		std::size_t length = 0;
		if (_dupenv_s(&value, &length, "REDSQUIRREL_THREADCHECK_WARN") == 0 && value != nullptr)
		{
			text = value;
			std::free(value);
		}
#else
		if (const char* value = std::getenv("REDSQUIRREL_THREADCHECK_WARN"))
			text = value;
#endif
		// Warning by default until the startup callers are moved off the UI thread; REDSQUIRREL_THREADCHECK_WARN=0 makes it a FAIL.
		return (text.empty() || (text != "0" && text != "off" && text != "false"));
	}

	void RedSquirrelUiScript::NoteThreadChecks(const std::vector<ThreadCheckViolation>& violations, bool warnOnly)
	{
		threadCheckFirst.clear();
		threadCheckCount = 0;
		threadCheckDistinct = violations.size();
		threadCheckWarnOnly = warnOnly;
		for (const ThreadCheckViolation& violation : violations)
			threadCheckCount += violation.count;
		if (violations.empty())
			return;
		const ThreadCheckViolation& first = violations.front();
		// The same words as the log line the app prints, so the report and the log can be searched alike.
		threadCheckFirst = "thread-check: " + first.what + " on " + first.role + (first.area.empty() ? std::string() : " in " + first.area) + " at " + first.file + ":" +
			std::to_string(first.line) + (first.callers.empty() ? std::string() : " from " + first.callers);
	}

	std::vector<RedSquirrelUiScript::SlowStep> RedSquirrelUiScript::SlowestSteps(const std::vector<Outcome>& outcomes, std::size_t count)
	{
		std::vector<SlowStep> slowest;
		for (const Outcome& outcome : outcomes)
			if (outcome.seconds > 0.0)
				slowest.push_back({ outcome.line, outcome.source, outcome.seconds });
		std::stable_sort(slowest.begin(), slowest.end(), [](const SlowStep& left, const SlowStep& right) { return (left.seconds > right.seconds); });
		if (slowest.size() > count)
			slowest.resize(count);
		return slowest;
	}

	std::string RedSquirrelUiScript::TimingSummary(double wallSeconds, const std::vector<SlowStep>& slowest)
	{
		char seconds[32];
		std::snprintf(seconds, sizeof(seconds), "%.1f", wallSeconds);
		std::string line = wallSeconds > 0.0 ? std::string("Time: ") + seconds + " s." : std::string("Time: not measured.");
		for (std::size_t index = 0; index < slowest.size(); ++index)
		{
			std::string step = slowest[index].source;
			std::replace(step.begin(), step.end(), '|', '/');
			std::replace(step.begin(), step.end(), '`', '\'');
			if (step.size() > 50)
				step = step.substr(0, 47) + "...";
			std::snprintf(seconds, sizeof(seconds), "%.1f", slowest[index].seconds);
			line += (index == 0 ? " Slowest: " : "; ") + std::string("line ") + std::to_string(slowest[index].line) + " `" + step + "` " + seconds + " s";
		}
		return line;
	}

	void RedSquirrelUiScript::CompareScreenshots()
	{
		NoteThreadChecks(ThreadCheckViolationList(), ThreadCheckWarnRequested());   // the end of the run: everything that ran is known
		const std::filesystem::path folder = goldenFolder.empty() ? (scriptFile.parent_path() / "golden" / scriptFile.stem()) : goldenFolder;
		for (const GoldenCheck& check : goldenChecks)
		{
			if (check.outcome >= outcomes.size())
				continue;
			Outcome& outcome = outcomes[check.outcome];
			if (!outcome.passed)
				continue;
			GoldenOptions options;
			if (check.tolerance >= 0.0)
				options.tolerancePercent = check.tolerance;
			std::string problem;
			ParseGoldenMasks(check.masks, options.masks, problem);
			const GoldenResult result = CompareGoldenFiles(shotsFolder / (check.name + ".png"), folder / (check.name + ".png"), options);
			if (result.status == GoldenResult::Status::Match)
			{
				outcome.detail = result.detail;
				continue;
			}
			outcome.passed = false;
			ScreenshotChange change;
			change.name = check.name;
			change.percent = result.percent;
			change.detail = result.detail;
			change.status = (result.status == GoldenResult::Status::New) ? "new" : (result.status == GoldenResult::Status::Changed ? "changed" : "error");
			change.files.push_back(check.name + ".png");
			if (result.status == GoldenResult::Status::Changed)
			{
				change.files.push_back(check.name + ".golden.png");
				change.files.push_back(check.name + ".diff.png");
			}
			outcome.detail = (change.status == "new" ? "NEW: " : (change.status == "error" ? "ERROR: " : "CHANGED: ")) + result.detail;
			screenshotChanges.push_back(change);
		}
	}

	std::filesystem::path RedSquirrelUiScript::WriteReport() const
	{
		std::error_code ignored;
		std::filesystem::create_directories(shotsFolder, ignored);
		nlohmann::json report;
		report["script"] = scriptFile.string();
		report["passed"] = Passed();
		report["failed"] = Failed();
		const std::vector<SlowStep> slowest = SlowestSteps(outcomes, 5);
		report["wall_seconds"] = WallSeconds();
		report["slowest_steps"] = nlohmann::json::array();
		for (const SlowStep& slow : slowest)
			report["slowest_steps"].push_back({ { "line", slow.line }, { "step", slow.source }, { "seconds", slow.seconds } });
		report["steps"] = nlohmann::json::array();
		report["freezes"] = nlohmann::json::array();
		for (const Freeze& freeze : freezes)
			report["freezes"].push_back({ { "at", freeze.at }, { "milliseconds", freeze.milliseconds }, { "place", freeze.place }, { "wait", freeze.waitName },
				{ "wait_milliseconds", freeze.waitMilliseconds }, { "line", freeze.line } });
		report["imgui_errors"] = nlohmann::json::array();
		for (const ImGuiError& error : imguiErrors)
			report["imgui_errors"].push_back({ { "window", error.window }, { "message", error.message }, { "line", error.line }, { "count", error.count } });
		std::ostringstream markdown;
		markdown << "# " << scriptFile.filename().string() << ": " << Passed() << " passed, " << Failed() << " failed\n\n";
		markdown << TimingSummary(WallSeconds(), slowest) << "\n\n";
		markdown << "| Line | Step | Result | Detail | Picture |\n|---|---|---|---|---|\n";
		for (const Outcome& outcome : outcomes)
		{
			report["steps"].push_back({ { "line", outcome.line }, { "step", outcome.source }, { "passed", outcome.passed }, { "detail", outcome.detail },
				{ "screenshot", outcome.screenshot }, { "seconds", outcome.seconds } });
			std::string step = outcome.source;
			std::replace(step.begin(), step.end(), '|', '/');
			markdown << "| " << outcome.line << " | `" << step << "` | " << (outcome.passed ? "pass" : "**FAIL**") << " | " << outcome.detail << " | "
					 << (outcome.screenshot.empty() ? "" : "[" + outcome.screenshot + "](" + outcome.screenshot + ")") << " |\n";
		}
		for (std::size_t index = outcomes.size(); index < steps.size(); ++index)
		{
			report["steps"].push_back({ { "line", steps[index].line }, { "step", steps[index].source }, { "passed", false }, { "detail", "not reached" } });
			markdown << "| " << steps[index].line << " | `" << steps[index].source << "` | **not reached** | | |\n";
		}
		if (threadCheckCount > 0)
		{
			// One row for the whole run: a failing step (or a warning with REDSQUIRREL_THREADCHECK_WARN=1), the first line and the count.
			const std::string detail = threadCheckFirst + " (" + std::to_string(threadCheckCount) + " times, " + std::to_string(threadCheckDistinct) + " distinct)";
			std::string markdownDetail = detail;
			std::replace(markdownDetail.begin(), markdownDetail.end(), '|', '/');
			report["steps"].push_back({ { "line", 0 }, { "step", "thread-check" }, { "passed", threadCheckWarnOnly }, { "warning", threadCheckWarnOnly }, { "detail", detail } });
			markdown << "| - | `thread-check` | " << (threadCheckWarnOnly ? "warn" : "**FAIL**") << " | " << markdownDetail << " | |\n";
		}
		if (!freezes.empty())
		{
			markdown << "\n## Freezes\n\nThe window stopped answering (a frame over " << static_cast<int>(kFreezeAnyMilliseconds) << " ms, or over "
					 << static_cast<int>(kFreezeWaitMilliseconds) << " ms in a wait, lock or IO). **FAIL**: " << freezes.size() << " freeze(s). Put `allow freeze` before a deliberate heavy step.\n\n"
					 << "| At (s) | Frame (ms) | In | Wait | Step line |\n|---|---|---|---|---|\n";
			for (const Freeze& freeze : freezes)
			{
				char at[16];
				std::snprintf(at, sizeof(at), "%.1f", freeze.at);
				markdown << "| " << at << " | " << static_cast<int>(freeze.milliseconds + 0.5) << " | " << freeze.place << " | "
						 << (freeze.waitName.empty() ? std::string("-") : freeze.waitName + " " + std::to_string(static_cast<int>(freeze.waitMilliseconds + 0.5)) + " ms")
						 << " | " << freeze.line << " |\n";
			}
		}
		if (!imguiErrors.empty())
		{
			markdown << "\n## ImGui errors\n\nDear ImGui reported misuse (the red error tooltip a person would see). **FAIL**: " << imguiErrors.size() << " distinct error(s).\n\n"
					 << "| Step line | Window | Message | Frames |\n|---|---|---|---|\n";
			for (const ImGuiError& error : imguiErrors)
			{
				std::string message = error.message;
				std::replace(message.begin(), message.end(), '|', '/');
				std::replace(message.begin(), message.end(), '\n', ' ');
				markdown << "| " << error.line << " | `" << error.window << "` | " << message << " | " << error.count << " |\n";
			}
		}
		report["screenshots_changed"] = nlohmann::json::array();
		for (const ScreenshotChange& change : screenshotChanges)
			report["screenshots_changed"].push_back({ { "name", change.name }, { "status", change.status }, { "percent", change.percent }, { "detail", change.detail }, { "files", change.files } });
		if (!screenshotChanges.empty())
		{
			markdown << "\n## Screenshot changes\n\nA picture that differs from its golden, or has none yet, fails its step. Look at the diff (red = different) before accepting"
					 << " with `python tools/golden/accept.py`; never accept blindly.\n\n| Picture | State | Different | Files |\n|---|---|---|---|\n";
			for (const ScreenshotChange& change : screenshotChanges)
			{
				char percent[16];
				std::snprintf(percent, sizeof(percent), "%.2f%%", change.percent);
				markdown << "| " << change.name << " | " << change.status << " | " << (change.status == "changed" ? percent : "-") << " | ";
				for (std::size_t index = 0; index < change.files.size(); ++index)
					markdown << (index > 0 ? ", " : "") << "[" << change.files[index] << "](" << change.files[index] << ")";
				markdown << " |\n";
			}
		}
		report["thread_checks"] = nlohmann::json::array();
		const std::vector<ThreadCheckViolation> threadViolations = ThreadCheckViolationList();
		for (const ThreadCheckViolation& violation : threadViolations)
			report["thread_checks"].push_back({ { "what", violation.what }, { "role", violation.role }, { "area", violation.area }, { "file", violation.file }, { "line", violation.line }, { "count", violation.count }, { "callers", violation.callers } });
		markdown << "\n## Thread checks\n\n";
		if (threadViolations.empty())
		{
			markdown << "No IO on the wrong thread.\n";
		}
		else
		{
			markdown << "Work that belongs off the UI thread ran on it (a warning row above for now; REDSQUIRREL_THREADCHECK_WARN=0 makes it a FAIL): " << threadViolations.size() << " distinct place(s).\n\n"
					 << "| What | Thread | UI area | Where | Count | Called from |\n|---|---|---|---|---|---|\n";
			for (const ThreadCheckViolation& violation : threadViolations)
				markdown << "| " << violation.what << " | " << violation.role << " | " << (violation.area.empty() ? "-" : violation.area) << " | `" << violation.file << ":" << violation.line << "` | " << violation.count << " | " << (violation.callers.empty() ? "-" : violation.callers) << " |\n";
		}
		std::ofstream(shotsFolder / "report.json") << report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
		std::ofstream(shotsFolder / "report.md") << markdown.str();
		return (shotsFolder / "report.md");
	}
}
