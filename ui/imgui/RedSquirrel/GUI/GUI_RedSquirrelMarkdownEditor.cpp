#include "GUI_RedSquirrelMarkdownEditor.h"

#include <algorithm>
#include <functional>
#include <vector>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelMarkdown.h"

namespace redsquirrel
{
	namespace
	{
		struct EditState
		{
			std::string* text = nullptr;
			int selectionStart = 0;
			int selectionEnd = 0;
			int restoreStart = -1;   // a selection to put back once the box has the keyboard again
			int restoreEnd = -1;
		};

		int EditCallback(ImGuiInputTextCallbackData* data)
		{
			auto* state = static_cast<EditState*>(data->UserData);
			if (data->EventFlag == ImGuiInputTextFlags_CallbackResize)
			{
				state->text->resize(static_cast<std::size_t>(data->BufTextLen));
				data->Buf = state->text->data();
				return 0;
			}
			if (state->restoreStart >= 0)
			{
				data->SelectionStart = (std::min)(state->restoreStart, data->BufTextLen);
				data->SelectionEnd = (std::min)(state->restoreEnd, data->BufTextLen);
				data->CursorPos = data->SelectionEnd;
				state->restoreStart = -1;
			}
			state->selectionStart = data->SelectionStart;
			state->selectionEnd = data->SelectionEnd;
			return 0;
		}

		struct Swatch
		{
			const char* name;
			Token tone;
		};
		const Swatch kSwatches[] = {
			{ "green", Token::Success }, { "orange", Token::Warning }, { "red", Token::Error }, { "blue", Token::Info },
			{ "purple", Token::SynKeyword }, { "teal", Token::SynFunction }, { "yellow", Token::SynNumber }, { "gray", Token::TextMuted },
		};
		const char* const kCallouts[] = { "NOTE", "TIP", "IMPORTANT", "WARNING", "CAUTION" };
	}

	bool MarkdownEditor(const RedSquirrelTheme& theme, const char* id, std::string& text, const MarkdownEditorOptions& options)
	{
		ImGui::PushID(id);
		ImGuiStorage* storage = ImGui::GetStateStorage();
		const ImGuiID startKey = ImGui::GetID("##start");
		const ImGuiID endKey = ImGui::GetID("##end");
		const ImGuiID restoreKey = ImGui::GetID("##restore");
		const ImGuiID previewKey = ImGui::GetID("##preview");
		const ImGuiID fadeKey = ImGui::GetID("##fade");
		EditState state;
		state.text = &text;
		state.selectionStart = storage->GetInt(startKey, static_cast<int>(text.size()));
		state.selectionEnd = storage->GetInt(endKey, static_cast<int>(text.size()));
		if (storage->GetBool(restoreKey, false))
		{
			state.restoreStart = state.selectionStart;
			state.restoreEnd = state.selectionEnd;
		}

		const float width = ImGui::GetContentRegionAvail().x;
		const float padding = theme.metrics.Space(2);
		const float barHeight = ChipHeight(theme);
		const int lines = 1 + static_cast<int>(std::count(text.begin(), text.end(), '\n'));
		const float textHeight = options.height > 0.0f ? options.height
			: static_cast<float>((std::clamp)(lines + 1, 6, 30)) * ImGui::GetTextLineHeight() + padding;
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 cardMin = ImGui::GetCursorScreenPos();
		drawList->ChannelsSplit(2);
		drawList->ChannelsSetCurrent(1);

		bool changed = false;
		bool active = false;
		const bool preview = storage->GetBool(previewKey, false);
		ImGui::SetCursorScreenPos(ImVec2(cardMin.x + padding, cardMin.y + padding));
		if (preview)
		{
			// How it reads: the same drawing as a note page.
			if (ImGui::BeginChild("##previewText", ImVec2(width - padding * 2.0f, textHeight), ImGuiChildFlags_None))
				DrawMarkdown(theme, ParseMarkdown(text), ImGui::GetContentRegionAvail().x, nullptr);
			ImGui::EndChild();
		}
		else
		{
			// The card draws the one frame and its focus ring; the text box inside has none of its own (no keyboard
			// navigation ring either, which drew a second, smaller frame inside the card's).
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
			ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
			ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
			if (storage->GetBool(restoreKey, false))
			{
				ImGui::SetKeyboardFocusHere();   // back to the text after a button, with the selection where it was
				storage->SetBool(restoreKey, false);
			}
			ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways;
#if IMGUI_VERSION_NUM >= 19230
			flags |= ImGuiInputTextFlags_WordWrap;   // long lines wrap like the page, where the ImGui in use can
#endif
			changed = ImGui::InputTextMultiline("##text", text.data(), text.capacity() + 1, ImVec2(width - padding * 2.0f, textHeight),
				flags, EditCallback, &state);
			active = ImGui::IsItemActive();
			ImGui::PopStyleVar(3);
			ImGui::PopStyleColor(2);
			storage->SetInt(startKey, state.selectionStart);
			storage->SetInt(endKey, state.selectionEnd);
		}

		// The formatting row: its strip is always kept, it only fades in when the mouse comes near.
		const float barTop = ImGui::GetCursorScreenPos().y + theme.metrics.Space(1) * 0.5f;
		const ImVec2 cardMax(cardMin.x + width, barTop + barHeight + padding);
		const ImVec2 mouse = ImGui::GetMousePos();
		const float reach = theme.metrics.Scaled(56.0f);
		const bool popupOpen = ImGui::IsPopupOpen("##mdColour") || ImGui::IsPopupOpen("##mdCallout");
		const bool near = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
			&& mouse.x >= cardMin.x && mouse.x <= cardMax.x && mouse.y >= barTop - reach && mouse.y <= cardMax.y;
		float& fade = *storage->GetFloatRef(fadeKey, 0.0f);
		const float target = near || popupOpen ? 1.0f : 0.0f;
		fade += (target - fade) * (std::min)(1.0f, ImGui::GetIO().DeltaTime * 12.0f);

		int begin = state.selectionStart;
		int end = state.selectionEnd;
		std::function<std::string()> edit;   // the button's edit, made once the row is drawn
		if (fade > 0.02f)
		{
			struct Button
			{
				const char* icon;
				const char* tip;
				std::function<std::string()> apply;
			};
			const bool multiline = text.substr(static_cast<std::size_t>((std::min)(begin, end)),
				static_cast<std::size_t>(std::abs(end - begin))).find('\n') != std::string::npos;
			std::vector<Button> buttons = {
				{ ICON_FA_BOLD, "Bold  **text**", [&] { return WrapSelection(text, begin, end, "**", "**"); } },
				{ ICON_FA_ITALIC, "Italic  *text*", [&] { return WrapSelection(text, begin, end, "*", "*"); } },
				{ ICON_FA_STRIKETHROUGH, "Strike  ~~text~~", [&] { return WrapSelection(text, begin, end, "~~", "~~"); } },
				{ ICON_FA_HIGHLIGHTER, "Highlight  ==text==", [&] { return WrapSelection(text, begin, end, "==", "=="); } },
				{ ICON_FA_PALETTE, "Colour", nullptr },
				{ ICON_FA_CODE, "Code  `name` or a block", [&] { return (multiline ? WrapSelection(text, begin, end, "```\n", "\n```") : WrapSelection(text, begin, end, "`", "`")); } },
				{ ICON_FA_HEADING, "Heading  ## ", [&] { return PrefixLines(text, begin, end, "## "); } },
				{ ICON_FA_LIST_UL, "List  - ", [&] { return PrefixLines(text, begin, end, "- "); } },
				{ ICON_FA_LIST_OL, "Numbered  1. ", [&] { return PrefixLines(text, begin, end, "1. "); } },
				{ ICON_FA_SQUARE_CHECK, "Task  - [ ] ", [&] { return PrefixLines(text, begin, end, "- [ ] "); } },
				{ ICON_FA_QUOTE_LEFT, "Quote or callout", nullptr },
				{ ICON_FA_LINK, "Link  [words](page or file)", [&] { return WrapSelection(text, begin, end, "[", "](docs/)"); } },
			};
			if (!options.picture.empty())
				buttons.push_back({ ICON_FA_IMAGE, "Put in the newest screenshot", [&] { return WrapSelection(text, begin, end, "\n![" ,
					"](" + options.picture + ")\n"); } });
			buttons.push_back({ preview ? ICON_FA_PEN : ICON_FA_EYE, preview ? "Back to the text" : "Preview", nullptr });

			const float gap = theme.metrics.Scaled(2.0f);
			const float rowWidth = static_cast<float>(buttons.size()) * (barHeight + gap);
			ImGui::SetCursorScreenPos(ImVec2(cardMax.x - padding - rowWidth, barTop));
			ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * fade);
			ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 0.0f));
			for (std::size_t index = 0; index < buttons.size(); ++index)
			{
				if (index > 0)
					ImGui::SameLine();
				ImGui::PushID(static_cast<int>(index));
				const bool clicked = ChipButton(theme, buttons[index].icon, barHeight);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", buttons[index].tip);
				if (clicked)
				{
					if (buttons[index].apply)
						edit = buttons[index].apply;
					else if (buttons[index].icon == std::string(ICON_FA_PALETTE))
						ImGui::OpenPopup("##mdColour");
					else if (buttons[index].icon == std::string(ICON_FA_QUOTE_LEFT))
						ImGui::OpenPopup("##mdCallout");
					else
						storage->SetBool(previewKey, !preview);
				}
				ImGui::PopID();
			}
			ImGui::PopStyleVar(2);
			if (ImGui::BeginPopup("##mdColour"))
			{
				for (const Swatch& swatch : kSwatches)
				{
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(swatch.tone)));
					if (ImGui::Selectable((std::string(ICON_FA_CIRCLE "  ") + swatch.name).c_str()))
					{
						const std::string colour = swatch.name;
						edit = [&, colour] { return WrapSelection(text, begin, end, "<span style=\"color:" + colour + "\">", "</span>"); };
					}
					ImGui::PopStyleColor();
				}
				ImGui::EndPopup();
			}
			if (ImGui::BeginPopup("##mdCallout"))
			{
				if (ImGui::Selectable(ICON_FA_QUOTE_LEFT "  Quote"))
					edit = [&] { return PrefixLines(text, begin, end, "> "); };
				for (const char* kind : kCallouts)
					if (ImGui::Selectable((std::string("[!") + kind + "]").c_str()))
					{
						const std::string mark = std::string("> [!") + kind + "]\n";
						edit = [&, mark]
						{
							std::string quoted = PrefixLines(text, begin, end, "> ");
							std::size_t lineStart = quoted.rfind('\n', begin == 0 ? 0 : static_cast<std::size_t>(begin - 1));
							lineStart = (begin == 0 || lineStart == std::string::npos) ? 0 : lineStart + 1;
							quoted.insert(lineStart, mark);
							begin += static_cast<int>(mark.size());
							end += static_cast<int>(mark.size());
							return quoted;
						};
					}
				ImGui::EndPopup();
			}
		}
		else
		{
			// At rest only a faint mark says the row is there.
			const ImVec2 markSize = ImGui::CalcTextSize(ICON_FA_PEN);
			DrawLoggedText(drawList, ImVec2(cardMax.x - padding - markSize.x, barTop + (barHeight - markSize.y) * 0.5f), ToU32(Rgba{ theme.Get(Token::TextMuted).red, theme.Get(Token::TextMuted).green, theme.Get(Token::TextMuted).blue, 0.35f }), ICON_FA_PEN);
		}
		if (edit)
		{
			text = edit();
			storage->SetInt(startKey, begin);
			storage->SetInt(endKey, end);
			storage->SetBool(restoreKey, true);
			changed = true;
		}

		// The card under it all, and its place in the layout: what follows starts below the formatting strip.
		drawList->ChannelsSetCurrent(0);
		drawList->AddRectFilled(cardMin, cardMax, ToU32(theme.Get(Token::Surface1)), rounding);
		drawList->AddRect(cardMin, cardMax, ToU32(theme.Get(active ? Token::Accent : Token::Border)), rounding, 0, active ? 1.5f : 1.0f);
		drawList->ChannelsMerge();
		ImGui::SetCursorScreenPos(cardMin);
		ImGui::Dummy(ImVec2(width, cardMax.y - cardMin.y));
		ImGui::PopID();
		return changed;
	}
}
