#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"

#include <cctype>

#include <algorithm>
#include <cfloat>
#include <string>

#include <map>

#include "GUI_RedSquirrelGraphCanvas.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelNotes.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		float HeadingScale(int level)
		{
			switch (level)
			{
			case 1:  return 1.45f;
			case 2:  return 1.3f;
			case 3:  return 1.15f;
			default: return 1.05f;
			}
		}

		std::function<void(const std::string&)>& InlineCodeAction()
		{
			static std::function<void(const std::string&)> action;
			return action;
		}

		ImageDrawer& ImageDrawerSlot()
		{
			static ImageDrawer drawer;
			return drawer;
		}

		// A code run that names something: Colony::Update, AxisBase, src/aco/Colony.cpp; not a snippet like "x + 1".
		bool NamesSomething(const std::string& text)
		{
			if (text.empty() || text.size() > 120)
				return false;
			return std::all_of(text.begin(), text.end(), [](char character)
				{ return std::isalnum(static_cast<unsigned char>(character)) || character == '_' || character == ':' || character == '/' || character == '.'
					|| character == '(' || character == ')' || character == '~'; });
		}

		// Lays the runs out word by word from the cursor, wrapping at `width`; returns the height used.
		float FlowRuns(const RedSquirrelTheme& theme, const std::vector<InlineRun>& runs, float fontSize, Token baseColor,
			bool allBold, float width)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			ImFont* font = ImGui::GetFont();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lineHeight = fontSize * 1.3f;
			float x = origin.x;
			float y = origin.y;

			for (const InlineRun& run : runs)
			{
				const bool code = (run.style & StyleCode) != 0;
				const bool link = code && InlineCodeAction() && NamesSomething(run.text);
				bool hovered = false;
				const bool bold = allBold || (run.style & StyleBold) != 0;
				const Token color = code ? Token::SynFunction : (run.style & StyleItalic) ? Token::TextSecondary : baseColor;
				const char* text = run.text.c_str();
				const char* end = text + run.text.size();
				while (text < end)
				{
					const char* space = std::find(text, end, ' ');
					const char* wordEnd = space < end ? space + 1 : end;
					const float wordWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, wordEnd).x;
					if (x + wordWidth > origin.x + width && x > origin.x)
					{
						x = origin.x;
						y += lineHeight;
						if (*text == ' ')
						{
							text = wordEnd;
							continue;
						}
					}
					if (code)
						drawList->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + wordWidth + 1.0f, y + fontSize + 1.0f),
							ToU32(theme.Get(Token::Surface2)), 3.0f);
					const bool overWord = link && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(x, y), ImVec2(x + wordWidth, y + fontSize + 1.0f));
					hovered = hovered || overWord;
					drawList->AddText(font, fontSize, ImVec2(x, y), ToU32(theme.Get(link ? Token::Accent : color)), text, wordEnd);
					if (link)
						drawList->AddLine(ImVec2(x, y + fontSize + 1.0f), ImVec2(x + wordWidth, y + fontSize + 1.0f),
							ToU32(theme.Get(overWord ? Token::Accent : Token::Border)));
					if (bold)
						drawList->AddText(font, fontSize, ImVec2(x + 0.6f, y), ToU32(theme.Get(color)), text, wordEnd);
					x += wordWidth;
					text = wordEnd;
				}
				if (hovered)
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::SetTooltip("Open %s", run.text.c_str());
					if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
					{
						const std::function<void(const std::string&)> action = InlineCodeAction();   // a copy: the action may swap it
						action(run.text);
					}
				}
			}
			const float height = y - origin.y + lineHeight;
			ImGui::Dummy(ImVec2(width, height));
			return height;
		}

		// A Mermaid flowchart drawn as boxes and arrows, the same canvas as the Atlas pictures; false when it is
		// another kind of diagram, so the code is shown instead. Figures are kept by their text.
		bool DrawMermaid(const RedSquirrelTheme& theme, const MarkdownBlock& block, float width)
		{
			struct Drawn
			{
				GraphFigure figure;
				GraphView view;
				std::string error;
			};
			static std::map<std::string, Drawn> drawn;
			auto found = drawn.find(block.code);
			if (found == drawn.end())
			{
				if (drawn.size() > 64)
					drawn.clear();
				Drawn fresh;
				fresh.figure = MermaidFigure(block.code, fresh.error);
				found = drawn.emplace(block.code, std::move(fresh)).first;
			}
			if (!found->second.error.empty())
				return false;
			// Sized to the picture: a few boxes get a small canvas, not a wall of empty space.
			float lowest = 0.0f;
			float highest = 0.0f;
			float left = 0.0f;
			float right = 0.0f;
			for (const GraphNode& node : found->second.figure.nodes)
			{
				lowest = (std::min)(lowest, node.y);
				highest = (std::max)(highest, node.y);
				left = (std::min)(left, node.x);
				right = (std::max)(right, node.x);
			}
			const float height = (std::min)(theme.metrics.Scaled(520.0f), theme.metrics.Scaled(highest - lowest + 110.0f));
			const float canvasWidth = (std::min)(width, theme.metrics.Scaled(right - left + 420.0f));
			ImGui::PushID(block.code.c_str());
			DrawGraphCanvas(theme, found->second.figure, found->second.view, ImVec2(canvasWidth, height), false);
			ImGui::PopID();
			return true;
		}

		void DrawCode(const RedSquirrelTheme& theme, const MarkdownBlock& block, size_t index, ImFont* codeFont)
		{
			ImGui::PushID(static_cast<int>(index));
			ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", block.language.empty() ? "code" : block.language.c_str());
			ImGui::SameLine();
			if (ChipButton(theme, ICON_FA_COPY))
				ImGui::SetClipboardText(block.code.c_str());
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Copy");

			if (codeFont != nullptr)
			{
#if IMGUI_VERSION_NUM >= 19200
				ImGui::PushFont(codeFont, 0.0f);
#else
				ImGui::PushFont(codeFont);
#endif
			}
			const int lines = 1 + static_cast<int>(std::count(block.code.begin(), block.code.end(), '\n'));
			const float padding = theme.metrics.Space(2);
			const float height = (std::min)(lines, 24) * ImGui::GetTextLineHeight() + padding * 2.0f + ImGui::GetStyle().ScrollbarSize;
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(theme.Get(Token::Surface1)));
			ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme.metrics.Scaled(theme.metrics.radiusMedium));
			ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
			if (ImGui::BeginChild("##code", ImVec2(0.0f, height), true, ImGuiWindowFlags_HorizontalScrollbar))
				ImGui::TextUnformatted(block.code.c_str(), block.code.c_str() + block.code.size());
			ImGui::EndChild();
			ImGui::PopStyleVar(2);
			ImGui::PopStyleColor();
			if (codeFont != nullptr)
				ImGui::PopFont();
			ImGui::PopID();
		}
	}

	void DrawMarkdown(const RedSquirrelTheme& theme, const std::vector<MarkdownBlock>& blocks, float width, ImFont* codeFont)
	{
		const float fontSize = ImGui::GetFontSize();
		const float indentStep = theme.metrics.Space(4);
		for (size_t index = 0; index < blocks.size(); ++index)
		{
			const MarkdownBlock& block = blocks[index];
			if (index > 0)
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			switch (block.kind)
			{
			case BlockKind::Heading:
				if (index > 0 && block.level <= 2)
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
				FlowRuns(theme, block.runs, fontSize * HeadingScale(block.level), Token::Text, true, width);
				if (block.level <= 2)
				{
					// A document's chapters get a hairline under the title, as on GitHub.
					const ImVec2 at = ImGui::GetCursorScreenPos();
					ImGui::GetWindowDrawList()->AddLine(at, ImVec2(at.x + width, at.y), ToU32(theme.Get(Token::Border)));
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
				}
				break;
			case BlockKind::Table:
			{
				std::size_t columns = 0;
				for (const auto& row : block.cells)
					columns = (std::max)(columns, row.size());
				if (columns == 0)
					break;
				ImGui::PushID(static_cast<int>(index));
				ImGui::PushStyleColor(ImGuiCol_TableBorderStrong, ToVec4(theme.Get(Token::Border)));
				ImGui::PushStyleColor(ImGuiCol_TableBorderLight, ToVec4(theme.Get(Token::Border)));
				ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, ToVec4(theme.Get(Token::Surface2)));
				ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, ToVec4(theme.Get(Token::Surface1)));
				ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(theme.metrics.Space(2), theme.metrics.Space(1)));
				if (ImGui::BeginTable("##table", static_cast<int>((std::min)(columns, std::size_t(32))),
					ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp, ImVec2(width, 0.0f)))
				{
					// Each column as wide as its longest cell asks, within reason: names stay whole, numbers stay narrow.
					const std::size_t shownColumns = (std::min)(columns, std::size_t(32));
					for (std::size_t column = 0; column < shownColumns; ++column)
					{
						std::size_t longest = 3;
						float widest = 0.0f;
						for (const auto& row : block.cells)
							if (column < row.size())
							{
								std::string cellText;
								for (const InlineRun& run : row[column])
									cellText += run.text;
								longest = (std::max)(longest, cellText.size());
								widest = (std::max)(widest, ImGui::CalcTextSize(cellText.c_str()).x);
							}
						// Short columns (numbers, hashes, marks) fit their widest cell; the rest share what is left.
						if (longest <= 12)
							ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthFixed, widest * 1.1f + 2.0f);
						else
							ImGui::TableSetupColumn(nullptr, ImGuiTableColumnFlags_WidthStretch, static_cast<float>((std::min)(longest, std::size_t(60))));
					}
					for (std::size_t rowIndex = 0; rowIndex < block.cells.size(); ++rowIndex)
					{
						const auto& row = block.cells[rowIndex];
						ImGui::TableNextRow(rowIndex == 0 ? ImGuiTableRowFlags_Headers : ImGuiTableRowFlags_None);
						for (std::size_t column = 0; column < row.size() && column < 32; ++column)
						{
							ImGui::TableSetColumnIndex(static_cast<int>(column));
							ImGui::PushID(static_cast<int>(column));
							FlowRuns(theme, row[column], fontSize, Token::Text, rowIndex == 0, ImGui::GetContentRegionAvail().x);
							ImGui::PopID();
						}
					}
					ImGui::EndTable();
				}
				ImGui::PopStyleVar();
				ImGui::PopStyleColor(4);
				ImGui::PopID();
				break;
			}
			case BlockKind::Bullet:
			case BlockKind::Numbered:
			{
				const float indent = indentStep * static_cast<float>(block.level + 1);
				const ImVec2 marker = ImGui::GetCursorScreenPos();
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const ImU32 markerColor = ToU32(theme.Get(Token::TextSecondary));
				if (block.kind == BlockKind::Bullet)
				{
					drawList->AddCircleFilled(ImVec2(marker.x + indent - indentStep * 0.5f, marker.y + fontSize * 0.55f),
						(std::max)(2.0f, fontSize * 0.14f), markerColor);
				}
				else
				{
					const std::string number = std::to_string(block.number) + ".";
					const float numberWidth = ImGui::CalcTextSize(number.c_str()).x;
					drawList->AddText(ImVec2(marker.x + indent - numberWidth - fontSize * 0.4f, marker.y), markerColor, number.c_str());
				}
				ImGui::Indent(indent);
				FlowRuns(theme, block.runs, fontSize, Token::Text, false, width - indent);
				ImGui::Unindent(indent);
				break;
			}
			case BlockKind::Quote:
			{
				const ImVec2 top = ImGui::GetCursorScreenPos();
				ImGui::Indent(indentStep * 0.6f);
				const float height = FlowRuns(theme, block.runs, fontSize, Token::TextSecondary, false, width - indentStep * 0.6f);
				ImGui::Unindent(indentStep * 0.6f);
				ImGui::GetWindowDrawList()->AddRectFilled(top, ImVec2(top.x + 3.0f, top.y + height), ToU32(theme.Get(Token::Accent)), 1.5f);
				break;
			}
			case BlockKind::Rule:
				ImGui::Separator();
				break;
			case BlockKind::Image:
			{
				const std::string alt = block.runs.empty() ? std::string() : block.runs.front().text;
				if (ImageDrawerSlot() && ImageDrawerSlot()(theme, block.code, alt, width))
					break;
				ImGui::TextDisabled("[picture] %s  %s", alt.c_str(), block.code.c_str());
				break;
			}
			case BlockKind::Code:
				if (block.language == "mermaid" && DrawMermaid(theme, block, width))
					break;
				DrawCode(theme, block, index, codeFont);
				break;
			default:
				FlowRuns(theme, block.runs, fontSize, Token::Text, false, width);
				break;
			}
		}
	}

	void SetImageDrawer(ImageDrawer drawer)
	{
		ImageDrawerSlot() = std::move(drawer);
	}

	void SetInlineCodeAction(std::function<void(const std::string&)> action)
	{
		InlineCodeAction() = std::move(action);
	}

	ScopedInlineCodeAction::ScopedInlineCodeAction(std::function<void(const std::string&)> action)
		: previous(InlineCodeAction())
	{
		InlineCodeAction() = std::move(action);
	}

	ScopedInlineCodeAction::~ScopedInlineCodeAction()
	{
		InlineCodeAction() = std::move(previous);
	}
}
