#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelMotion.h"
#include "GUI_RedSquirrelGuideMe.h"
#include "GUI_RedSquirrelIcons.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <string>

namespace redsquirrel
{
	namespace
	{
		constexpr float LabelColumn = 110.0f;
		constexpr float HeaderHeight = 40.0f;
		constexpr float CardPadX = 16.0f;
		constexpr float CardPadY = 12.0f;
		constexpr float MinimumColumn = 380.0f;

		ImU32 Tinted(const Rgba& colour, float alpha)
		{
			return ImGui::ColorConvertFloat4ToU32(ImVec4(colour.red, colour.green, colour.blue, alpha));
		}

		struct ColumnState
		{
			bool open = false;
		};
		std::vector<ColumnState> openColumns;   // UI thread only

		// Width of a chip made of a dot and `text`, in the caption size (it must be pushed).
		float ChipWidth(const Metrics& metrics, const char* text, const char* icon = nullptr)
		{
			const float mark = (icon != nullptr ? ImGui::CalcTextSize(icon).x : metrics.Scaled(6.0f));
			return (metrics.Scaled(9.0f) + mark + metrics.Scaled(5.0f) + ImGui::CalcTextSize(text).x + metrics.Scaled(9.0f));
		}

		void DrawChip(const RedSquirrelTheme& theme, ImVec2 at, const char* text, const Rgba& tone, const char* icon = nullptr)
		{
			const Metrics& metrics = theme.metrics;
			const float height = metrics.Scaled(20.0f);
			const float width = ChipWidth(metrics, text, icon);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 textSize = ImGui::CalcTextSize(text);
			if (theme.Crisp())
			{
				// A quiet chip: no fill, the words one step down; the dot or the icon keeps the tone, so a state is still
				// a colour. Same size and the same text as the classic chip, so nothing around it moves.
				float wordsX = at.x + metrics.Scaled(20.0f);
				if (icon != nullptr)
				{
					const ImVec2 iconSize = ImGui::CalcTextSize(icon);
					ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(tone));
					ImGui::RenderText(ImVec2(at.x + metrics.Scaled(9.0f), at.y + (height - iconSize.y) * 0.5f), icon);
					ImGui::PopStyleColor();
					wordsX = at.x + metrics.Scaled(9.0f) + iconSize.x + metrics.Scaled(5.0f);
				}
				else
					drawList->AddCircleFilled(ImVec2(at.x + metrics.Scaled(9.0f) + metrics.Scaled(3.0f), at.y + height * 0.5f), metrics.Scaled(3.0f), ToU32(tone));
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
				ImGui::RenderText(ImVec2(wordsX, at.y + (height - textSize.y) * 0.5f), text);
				ImGui::PopStyleColor();
				return;
			}
			drawList->AddRectFilled(at, ImVec2(at.x + width, at.y + height), Tinted(tone, 0.16f), metrics.Scaled(12.0f));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(tone));
			float textX = at.x + metrics.Scaled(20.0f);
			if (icon != nullptr)
			{
				const ImVec2 iconSize = ImGui::CalcTextSize(icon);
				ImGui::RenderText(ImVec2(at.x + metrics.Scaled(9.0f), at.y + (height - iconSize.y) * 0.5f), icon);
				textX = at.x + metrics.Scaled(9.0f) + iconSize.x + metrics.Scaled(5.0f);
			}
			else
				drawList->AddCircleFilled(ImVec2(at.x + metrics.Scaled(9.0f) + metrics.Scaled(3.0f), at.y + height * 0.5f), metrics.Scaled(3.0f), ToU32(tone));
			ImGui::RenderText(ImVec2(textX, at.y + (height - textSize.y) * 0.5f), text);
			ImGui::PopStyleColor();
		}
	}

	Token ChipTone(ChipState state)
	{
		return (state == ChipState::Ok ? Token::Success : state == ChipState::Warn ? Token::Warning : state == ChipState::Bad ? Token::Error
			: state == ChipState::Info ? Token::Info : Token::TextMuted);
	}

	void PageHeader(const RedSquirrelTheme& theme, const char* icon, const char* title, const char* oneLine)
	{
		const Metrics& metrics = theme.metrics;
		const float badge = metrics.Scaled(40.0f);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const Rgba& accent = theme.Get(Token::Accent);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddCircleFilled(ImVec2(origin.x + badge * 0.5f, origin.y + badge * 0.5f), badge * 0.5f, Tinted(accent, 0.18f));
		const ImVec2 iconSize = ImGui::CalcTextSize(icon);
		DrawLoggedText(drawList, ImVec2(origin.x + (badge - iconSize.x) * 0.5f, origin.y + (badge - iconSize.y) * 0.5f), ToU32(accent), icon);
		ImGui::SetCursorScreenPos(ImVec2(origin.x + badge + metrics.Space(3), origin.y - metrics.Scaled(2.0f)));
		ImGui::BeginGroup();
		TitleText(theme, title);
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::PushTextWrapPos(0.0f);   // a long line wraps at the page's edge instead of running out of it
		ImGui::TextUnformatted(oneLine);
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::EndGroup();
		ImGui::SetCursorScreenPos(ImVec2(origin.x, (std::max)(ImGui::GetCursorScreenPos().y, origin.y + badge) + metrics.Space(5)));
	}

	namespace
	{
		// The veil each open card still has to draw over itself when it ends: the card's own colour, thinner every
		// frame, so its content arrives instead of popping in. 0: nothing to draw. One entry per BeginSectionCard.
		struct CardVeil
		{
			ImU32 colour = 0;
			float rounding = 0.0f;
		};
		std::vector<CardVeil> cardVeils;
	}

	bool BeginSectionCard(const RedSquirrelTheme& theme, const char* id, const char* title, const std::vector<HeaderChip>& chips,
		const char* icon)
	{
		const Metrics& metrics = theme.metrics;
		const bool crisp = theme.Crisp();   // one raised surface: no outline, no header rule, no accent bar, a quiet title
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(crisp ? Token::Surface1 : Token::Surface2)));
		ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Border)));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, metrics.Scaled(crisp ? metrics.radiusLarge : 10.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, crisp ? 0.0f : 1.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(metrics.Scaled(CardPadX), metrics.Scaled(CardPadY)));
		const bool open = ImGui::BeginChild(id, ImVec2(0.0f, 0.0f),
			ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
		ImGui::PopStyleVar(3);
		ImGui::PopStyleColor(2);
		{
			// Pushed whether the card is open or not: EndSectionCard always follows.
			const float shown = motion::Appear(theme, ImGui::GetCurrentContext()->CurrentWindow->ID, metrics.motionCard, true);
			Rgba veil = theme.Get(Token::Surface1);
			veil.alpha = motion::Strength(theme) * (1.0f - shown);
			cardVeils.push_back(CardVeil{ shown < 1.0f ? ToU32(veil) : 0, metrics.Scaled(metrics.radiusLarge) });
			motion::EnterCard();
		}
		if (!open)
			return false;
		const float header = metrics.Scaled(HeaderHeight);
		const ImVec2 windowPos = ImGui::GetWindowPos();
		const float width = ImGui::GetWindowWidth();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		if (!crisp)
		{
			drawList->AddLine(ImVec2(windowPos.x + 1.0f, windowPos.y + header), ImVec2(windowPos.x + width - 1.0f, windowPos.y + header), ToU32(theme.Get(Token::Border)));
			drawList->AddRectFilled(ImVec2(windowPos.x, windowPos.y + metrics.Scaled(10.0f)), ImVec2(windowPos.x + metrics.Scaled(3.0f), windowPos.y + header - metrics.Scaled(10.0f)),
				ToU32(theme.Get(Token::Accent)), metrics.Scaled(3.0f), ImDrawFlags_RoundCornersRight);
		}
		PushTextRole(theme, TextRole::Section);
		const float lineHeight = ImGui::GetTextLineHeight();
		ImGui::SetCursorPos(ImVec2(metrics.Scaled(CardPadX), (header - lineHeight) * 0.5f));
		if (icon != nullptr)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(crisp ? Token::TextMuted : Token::Accent)));
			ImGui::TextUnformatted(icon);
			ImGui::PopStyleColor();
			ImGui::SameLine(0.0f, metrics.Space(2));
		}
		if (crisp)
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
		ImGui::TextUnformatted(title);
		if (crisp)
			ImGui::PopStyleColor();
		PopTextRole();
		// Chips at the right edge, the last one outermost.
		PushTextRole(theme, TextRole::Caption);
		float right = width - metrics.Scaled(CardPadX);
		const float chipHeight = metrics.Scaled(20.0f);
		for (auto chip = chips.rbegin(); chip != chips.rend(); ++chip)
		{
			const float chipWidth = ChipWidth(metrics, chip->text.c_str(), chip->icon);
			right -= chipWidth;
			ImGui::SetCursorPos(ImVec2(right, (header - chipHeight) * 0.5f));
			StateChip(theme, chip->text.c_str(), chip->state, chip->icon);
			right -= metrics.Space(2);
		}
		PopTextRole();
		ImGui::SetCursorPos(ImVec2(metrics.Scaled(CardPadX), header + metrics.Scaled(CardPadY)));
		return true;
	}

	void EndSectionCard()
	{
		// An empty body leaves the cursor moved by SetCursorPos without an item: Dear ImGui reports that as an error.
		if (ImGui::GetCurrentContext()->CurrentWindow->DC.IsSetPos)
			ImGui::Dummy(ImVec2(0.0f, 0.0f));
		if (!cardVeils.empty())
		{
			const CardVeil veil = cardVeils.back();
			cardVeils.pop_back();
			motion::LeaveCard();
			if (veil.colour != 0)
			{
				// Last on the card's own list, so over its content; drawing only, nothing under it is blocked.
				const ImGuiWindow* card = ImGui::GetCurrentContext()->CurrentWindow;
				const ImVec2 max(card->Pos.x + card->Size.x, card->Pos.y + card->Size.y);
				card->DrawList->PushClipRect(card->Pos, max, false);
				card->DrawList->AddRectFilled(card->Pos, max, veil.colour, veil.rounding);
				card->DrawList->PopClipRect();
			}
		}
		ImGui::EndChild();
	}

	int BeginCardColumns(const RedSquirrelTheme& theme, const char* id)
	{
		const Metrics& metrics = theme.metrics;
		const float width = ImGui::GetContentRegionAvail().x;
		const int columns = width >= metrics.Scaled(MinimumColumn) * 2.0f + metrics.Space(4) ? 2 : 1;
		ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(metrics.Space(4) * 0.5f, metrics.Space(4) * 0.5f));
		const bool open = ImGui::BeginTable(id, columns, ImGuiTableFlags_SizingStretchSame);
		if (!open)
			ImGui::PopStyleVar();
		openColumns.push_back({ open });
		return columns;
	}

	void NextCardCell()
	{
		if (!openColumns.empty() && openColumns.back().open)
			ImGui::TableNextColumn();
	}

	void EndCardColumns()
	{
		if (openColumns.empty())
			return;
		if (openColumns.back().open)
		{
			ImGui::EndTable();
			ImGui::PopStyleVar();
		}
		openColumns.pop_back();
	}

	void KeyValue(const RedSquirrelTheme& theme, const char* label, const std::string& value, ImFont* font)
	{
		const float column = theme.metrics.Scaled(LabelColumn);
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float room = ImGui::GetContentRegionAvail().x;
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted(label);
		ImGui::PopStyleColor();
		ImGui::SetCursorScreenPos(ImVec2(at.x + column, at.y));
		if (font != nullptr)
		{
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}
		FittedText(value, room - column);
		if (font != nullptr)
			ImGui::PopFont();
	}

	void KeyLabel(const RedSquirrelTheme& theme, const char* label)
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted(label);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, 0.0f);
		ImGui::SetCursorScreenPos(ImVec2(at.x + theme.metrics.Scaled(LabelColumn), at.y));
	}

	void StateChip(const RedSquirrelTheme& theme, const char* text, ChipState state, const char* icon)
	{
		PushTextRole(theme, TextRole::Caption);
		const float height = theme.metrics.Scaled(20.0f);
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float width = ChipWidth(theme.metrics, text, icon);
		DrawChip(theme, at, text, theme.Get(ChipTone(state)), icon);
		PopTextRole();
		ImGui::Dummy(ImVec2(width, height));
	}

	void LevelPill(const RedSquirrelTheme& theme, int level, bool atRight)
	{
		const Rgba& tone = theme.Get(level <= 0 ? Token::Error : level == 1 ? Token::Warning : level == 2 ? Token::Info : Token::TextMuted);
		const std::string text = "L" + std::to_string(level);
		PushTextRole(theme, TextRole::Caption);
		const ImVec2 textSize = ImGui::CalcTextSize(text.c_str());
		const float height = theme.metrics.Scaled(18.0f);
		const float width = textSize.x + theme.metrics.Scaled(14.0f);
		if (atRight)
		{
			ImGui::SameLine();
			ImGui::SetCursorPosX(ImGui::GetWindowWidth() - theme.metrics.Scaled(CardPadX) - width);
		}
		const ImVec2 at = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + height), Tinted(tone, 0.20f), theme.metrics.Scaled(9.0f));
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(tone));
		ImGui::RenderText(ImVec2(at.x + theme.metrics.Scaled(7.0f), at.y + (height - textSize.y) * 0.5f), text.c_str());
		ImGui::PopStyleColor();
		PopTextRole();
		ImGui::Dummy(ImVec2(width, height));
	}

	void InfoBanner(const RedSquirrelTheme& theme, ChipState state, const char* text)
	{
		const Metrics& metrics = theme.metrics;
		const Rgba& tone = theme.Get(ChipTone(state));
		const float width = ImGui::GetContentRegionAvail().x;
		const float pad = metrics.Space(3);
		// The state's icon leads the note, in its tone.
		const char* icon = (state == ChipState::Ok ? icons::Ok : state == ChipState::Warn ? icons::Warning : state == ChipState::Bad ? icons::Failed
			: state == ChipState::Info ? icons::Note : icons::Tip);
		const float iconWidth = ImGui::CalcTextSize(icon).x + metrics.Space(2);
		const float wrap = (std::max)(40.0f, width - pad * 2.0f - iconWidth);
		const ImVec2 textSize = ImGui::CalcTextSize(text, nullptr, false, wrap);
		const ImVec2 origin = ImGui::GetCursorScreenPos();
		const ImVec2 max(origin.x + width, origin.y + textSize.y + pad * 2.0f);
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(origin, max, Tinted(tone, 0.14f), metrics.Scaled(8.0f));
		drawList->AddRect(origin, max, Tinted(tone, 0.45f), metrics.Scaled(8.0f));
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(tone));
		ImGui::RenderText(ImVec2(origin.x + pad, origin.y + pad), icon);
		ImGui::PopStyleColor();
		ImGui::SetCursorScreenPos(ImVec2(origin.x + pad + iconWidth, origin.y + pad));
		ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + wrap);
		ImGui::TextUnformatted(text);
		ImGui::PopTextWrapPos();
		ImGui::SetCursorScreenPos(origin);
		ImGui::Dummy(ImVec2(width, max.y - origin.y));
	}

	void SectionLabel(const RedSquirrelTheme& theme, const char* text)
	{
		std::string upper = text;
		std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char letter) { return static_cast<char>(std::toupper(letter)); });
		PushTextRole(theme, TextRole::Caption);
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::TextUnformatted(upper.c_str());
		ImGui::PopStyleColor();
		PopTextRole();
	}

	void GroupSeparator(const RedSquirrelTheme& theme, bool tight)
	{
		const float gap = tight ? theme.metrics.Space(2) : theme.metrics.Space(3);
		ImGui::Dummy(ImVec2(0.0f, gap * 0.5f - ImGui::GetStyle().ItemSpacing.y * 0.5f));
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x + width, at.y), ToU32(theme.Get(Token::Border)));
		ImGui::Dummy(ImVec2(width, gap * 0.5f));
	}

	namespace
	{
		bool DrawButton(const RedSquirrelTheme& theme, const char* label, bool primary, bool enabled)
		{
			const Metrics& metrics = theme.metrics;
			const char* hidden = std::strstr(label, "##");
			const std::string shown = hidden != nullptr ? std::string(label, hidden) : std::string(label);
			const ImVec2 textSize = ImGui::CalcTextSize(shown.c_str());
			const ImVec2 size(textSize.x + metrics.Scaled(24.0f), ControlHeight(theme));
			const ImVec2 at = ImGui::GetCursorScreenPos();
			ImGui::BeginDisabled(!enabled);
			const bool clicked = ImGui::InvisibleButton(label, size);
			ImGui::EndDisabled();
			GuideMarkItem(label);   // the target of an open Guide me step gets a soft outline
			const bool hovered = enabled && ImGui::IsItemHovered();
			const float hoverAmount = HoverAmount(theme, hovered);   // 0 or 1 in the classic look, eased in the crisp one
			// The crisp look answers a press: the button draws one pixel smaller while it is held.
			const float press = theme.Crisp() && enabled && ImGui::IsItemActive() ? metrics.Scaled(1.0f) : 0.0f;
			if (hovered)
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			const ImVec2 max(at.x + size.x, at.y + size.y);
			const ImVec2 shapeMin(at.x + press, at.y + press);
			const ImVec2 shapeMax(max.x - press, max.y - press);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float rounding = metrics.Scaled(8.0f);
			const float dim = enabled ? 1.0f : 0.45f;
			if (primary)
			{
				Rgba fill = Mix(theme.Get(Token::Accent), Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, 0.12f * hoverAmount);
				fill.alpha = dim;
				drawList->AddRectFilled(shapeMin, shapeMax, ToU32(fill), rounding);
				ImGui::PushStyleColor(ImGuiCol_Text, theme.dark ? ImVec4(0.043f, 0.043f, 0.047f, dim) : ImVec4(1.0f, 1.0f, 1.0f, dim));
			}
			else
			{
				drawList->AddRectFilled(shapeMin, shapeMax, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(Token::Text), 0.06f * hoverAmount)), rounding);
				drawList->AddRect(shapeMin, shapeMax, ToU32(theme.Get(Token::Border)), rounding);
				Rgba text = theme.Get(Token::Text);
				text.alpha = dim;
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(text));
			}
			ImGui::RenderText(ImVec2(at.x + (size.x - textSize.x) * 0.5f, at.y + (size.y - textSize.y) * 0.5f), shown.c_str());
			ImGui::PopStyleColor();
			return clicked;
		}
	}

	bool PrimaryButton(const RedSquirrelTheme& theme, const char* label, bool enabled)
	{
		return DrawButton(theme, label, true, enabled);
	}

	bool SecondaryButton(const RedSquirrelTheme& theme, const char* label)
	{
		return DrawButton(theme, label, false, true);
	}

	bool BeginSplitPane(const RedSquirrelTheme& theme, const char* id, float leftWidth)
	{
		(void)theme;
		ImGui::PushID(id);
		return ImGui::BeginChild("##splitLeft", ImVec2(leftWidth, 0.0f));
	}

	void SplitPaneNext(const RedSquirrelTheme& theme)
	{
		ImGui::EndChild();
		const float gap = theme.metrics.Space(5) * 0.5f;
		ImGui::SameLine(0.0f, gap);
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float height = ImGui::GetContentRegionAvail().y;
		ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x, at.y + height), ToU32(theme.Get(Token::Border)));
		ImGui::Dummy(ImVec2(1.0f, height));
		ImGui::SameLine(0.0f, gap);
		ImGui::BeginChild("##splitRight", ImVec2(0.0f, 0.0f));
	}

	void EndSplitPane()
	{
		ImGui::EndChild();
		ImGui::PopID();
	}

	void EmptyState(const RedSquirrelTheme& theme, const char* icon, const char* sentence)
	{
		const Metrics& metrics = theme.metrics;
		const float badge = metrics.Scaled(32.0f);
		const ImVec2 left = ImGui::GetCursorScreenPos();
		ImVec2 origin = left;
		if (theme.Crisp())
		{
			// The badge and its sentence sit in the middle of the room, as one block. A sentence long enough to wrap
			// fills the width, so it starts at the left as before.
			const float room = ImGui::GetContentRegionAvail().x;
			const float textRoom = room - badge - metrics.Space(3);
			if (textRoom > 0.0f)
			{
				const float block = badge + metrics.Space(3) + ImGui::CalcTextSize(sentence, nullptr, false, textRoom).x;
				origin.x += std::floor((std::max)(0.0f, (room - block) * 0.5f));
			}
		}
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddCircleFilled(ImVec2(origin.x + badge * 0.5f, origin.y + badge * 0.5f), badge * 0.5f, Tinted(theme.Get(Token::Accent), 0.18f));
		const ImVec2 iconSize = ImGui::CalcTextSize(icon);
		DrawLoggedText(drawList, ImVec2(origin.x + (badge - iconSize.x) * 0.5f, origin.y + (badge - iconSize.y) * 0.5f), ToU32(theme.Get(Token::Accent)), icon);
		ImGui::SetCursorScreenPos(ImVec2(origin.x + badge + metrics.Space(3), origin.y));
		ImGui::BeginGroup();
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
		ImGui::PushTextWrapPos(0.0f);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(sentence);
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::EndGroup();
		ImGui::SetCursorScreenPos(ImVec2(left.x, (std::max)(ImGui::GetCursorScreenPos().y, origin.y + badge)));
		ImGui::Dummy(ImVec2(0.0f, 0.0f));
	}

	Token SeverityTone(const char* severity)
	{
		const char first = (severity != nullptr ? severity[0] : 'n');
		return (first == 'e' ? Token::Error : first == 'w' ? Token::Warning : Token::Info);
	}

	void SeverityMark(const RedSquirrelTheme& theme, const char* severity)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(SeverityTone(severity))));
		ImGui::TextUnformatted(icons::ForSeverity(severity));
		ImGui::PopStyleColor();
	}

	void IconLabel(const RedSquirrelTheme& theme, const char* icon, Token tone, const char* text)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
		ImGui::TextUnformatted(text);
	}
}
