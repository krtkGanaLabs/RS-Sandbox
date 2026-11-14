#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelWidgets.h"

#include <cctype>
#include <cmath>
#include <cstdlib>

#include <algorithm>
#include <cfloat>
#include <string>

#include <map>

#include "GUI_RedSquirrelGraphCanvas.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelSyntaxSpans.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		// Headings take the theme's text hierarchy: # a title, ## a section, the rest bold body text.
		float HeadingScale(const RedSquirrelTheme& theme, int level)
		{
			const float body = theme.metrics.fontBody > 0.0f ? theme.metrics.fontBody : 14.0f;
			if (level == 1)
				return (theme.metrics.fontTitle / body);
			if (level == 2)
				return (theme.metrics.fontSection / body);
			return 1.0f;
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

		std::function<void(const std::string&)>& LinkAction()
		{
			static std::function<void(const std::string&)> action;
			return action;
		}

		// A colour a document names (<span style="color:...">): a theme colour by its usual name, or #rgb / #rrggbb.
		Rgba NamedColor(const RedSquirrelTheme& theme, const std::string& name, Token fallback)
		{
			if (!name.empty() && name[0] == '#' && (name.size() == 4 || name.size() == 7))
			{
				const bool shortForm = name.size() == 4;
				const auto channel = [&](int at)
				{
					const std::string digits = shortForm ? std::string(2, name[1 + at]) : name.substr(1 + at * 2, 2);
					return (static_cast<float>(std::strtol(digits.c_str(), nullptr, 16)) / 255.0f);
				};
				return Rgba{ channel(0), channel(1), channel(2), 1.0f };
			}
			static const std::map<std::string, Token> kNames = {
				{ "accent", Token::Accent }, { "red", Token::Error }, { "green", Token::Success }, { "orange", Token::Warning },
				{ "yellow", Token::SynNumber }, { "blue", Token::Info }, { "purple", Token::SynKeyword }, { "violet", Token::SynKeyword },
				{ "teal", Token::SynFunction }, { "cyan", Token::SynFunction }, { "gray", Token::TextMuted }, { "grey", Token::TextMuted },
				{ "muted", Token::TextMuted }, { "brown", Token::SquirrelTail },
			};
			const auto found = kNames.find(name);
			return (theme.Get(found != kNames.end() ? found->second : fallback));
		}

		Rgba Faded(Rgba color, float alpha)
		{
			color.alpha *= alpha;
			return color;
		}

		// Lays the runs out word by word from the cursor, wrapping at `width`; returns the height used.
		// Bold is drawn twice a whole pixel apart, italics lean, strikes and highlights are drawn under or through the
		// word, links are underlined and open on a click.
		float FlowRuns(const RedSquirrelTheme& theme, const std::vector<InlineRun>& runs, float fontSize, Token baseColor,
			bool allBold, float width)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			ImFont* font = ImGui::GetFont();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lineHeight = fontSize * 1.3f;
			const float boldOffset = (std::max)(1.0f, std::floor(fontSize / 14.0f));
			float x = origin.x;
			float y = origin.y;
			bool afterSpace = true;   // a word may wrap only after a space: "tracker." keeps its full stop when the link ends

			for (const InlineRun& run : runs)
			{
				const bool code = (run.style & StyleCode) != 0;
				const bool linked = (run.style & StyleLink) != 0;
				const bool nameLink = code && !linked && InlineCodeAction() && NamesSomething(run.text);
				const bool link = linked || nameLink;
				bool hovered = false;
				const bool bold = allBold || (run.style & StyleBold) != 0;
				const bool italic = (run.style & StyleItalic) != 0;
				const Token tone = code ? Token::SynFunction : link ? Token::Accent : baseColor;
				const ImU32 color = ToU32(run.color.empty() ? theme.Get(tone) : NamedColor(theme, run.color, tone));
				const char* text = run.text.c_str();
				const char* end = text + run.text.size();
				while (text < end)
				{
					if (*text == '\n')
					{
						x = origin.x;
						y += lineHeight;
						afterSpace = true;
						++text;
						continue;
					}
					const char* stop = std::find_if(text, end, [](char character) { return character == ' ' || character == '\n'; });
					const char* wordEnd = stop < end && *stop == ' ' ? stop + 1 : stop;
					float wordWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, wordEnd).x + (bold ? boldOffset : 0.0f);
					if (wordWidth > width)
					{
						// A word wider than the whole line (a long name in a narrow card) starts a line of its own and is
						// broken where that line ends.
						if (x > origin.x)
						{
							x = origin.x;
							y += lineHeight;
						}
						const float room = width - (bold ? boldOffset : 0.0f);
						const char* cut = text;
						while (cut < stop)
						{
							const char* next = cut + 1;
							while (next < stop && (static_cast<unsigned char>(*next) & 0xC0) == 0x80)
								++next;   // whole UTF-8 letters
							if (font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, next).x > room && cut > text)
								break;
							cut = next;
						}
						if (cut == text)
							cut = text + 1;
						stop = cut;
						wordEnd = cut;
						wordWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, wordEnd).x + (bold ? boldOffset : 0.0f);
						afterSpace = true;   // the rest may go to the next line
					}
					if (x + wordWidth > origin.x + width && x > origin.x && afterSpace)
					{
						x = origin.x;
						y += lineHeight;
						if (*text == ' ')
						{
							text = wordEnd;
							continue;
						}
					}
					// The word's ink, without the space after it, for marks drawn under or through it.
					const float inkWidth = font->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, text, stop).x + (bold ? boldOffset : 0.0f);
					if (code)
						drawList->AddRectFilled(ImVec2(x - 1.0f, y), ImVec2(x + inkWidth + 1.0f, y + fontSize + 1.0f),
							ToU32(theme.Get(Token::Surface2)), 3.0f);
					if ((run.style & StyleHighlight) != 0)
						drawList->AddRectFilled(ImVec2(x - 2.0f, y - 1.0f), ImVec2(x + wordWidth, y + fontSize + 2.0f),
							ToU32(Faded(run.color.empty() ? theme.Get(Token::Warning) : NamedColor(theme, run.color, Token::Warning), 0.28f)));
					const bool overWord = link && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(x, y), ImVec2(x + wordWidth, y + fontSize + 1.0f));
					hovered = hovered || overWord;
					const int firstVertex = drawList->VtxBuffer.Size;
					DrawLoggedText(drawList, font, fontSize, ImVec2(x, y), color, text, wordEnd);
					if (bold)
						DrawLoggedText(drawList, font, fontSize, ImVec2(x + boldOffset, y), color, text, wordEnd);
					if (italic)
					{
						// Lean the glyphs: each vertex moves right by its height above the baseline.
						const float baseline = y + fontSize * 0.8f;
						for (int vertex = firstVertex; vertex < drawList->VtxBuffer.Size; ++vertex)
							drawList->VtxBuffer[vertex].pos.x += (baseline - drawList->VtxBuffer[vertex].pos.y) * 0.2f;
					}
					if (link)
						drawList->AddLine(ImVec2(x, y + fontSize + 1.0f), ImVec2(x + inkWidth, y + fontSize + 1.0f),
							overWord ? color : ToU32(Faded(theme.Get(Token::Accent), 0.45f)));
					if ((run.style & StyleStrike) != 0)
						drawList->AddLine(ImVec2(x, y + fontSize * 0.55f), ImVec2(x + inkWidth, y + fontSize * 0.55f), color, 1.0f);
					x += wordWidth;
					afterSpace = wordEnd > text && *(wordEnd - 1) == ' ';
					text = wordEnd;
				}
				if (hovered)
				{
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::SetTooltip("%s %s", linked ? (LinkAction() ? "Open" : "Copy") : "Open", linked ? run.target.c_str() : run.text.c_str());
					if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
					{
						if (linked)
						{
							const std::function<void(const std::string&)> action = LinkAction();   // a copy: the action may swap it
							if (action)
								action(run.target);
							else
								ImGui::SetClipboardText(run.target.c_str());
						}
						else
						{
							const std::function<void(const std::string&)> action = InlineCodeAction();
							action(run.text);
						}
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
			// The card's header: what the block is on the left (a Mermaid diagram that cannot be drawn says so), Copy at
			// the right edge, with room between them.
			{
				const bool diagram = block.language == "mermaid";
				const std::string label = diagram ? "Mermaid diagram" : block.language.empty() ? "code" : block.language;
				const char* copyLabel = ICON_FA_COPY "  Copy##codeCopy";
				const float copyWidth = ImGui::CalcTextSize(copyLabel, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f + theme.metrics.Scaled(8.0f);
				const float left = ImGui::GetCursorPosX();
				const float right = ImGui::GetContentRegionAvail().x + left;
				ImGui::AlignTextToFramePadding();
				const ImVec4 muted = ToVec4(theme.Get(Token::TextSecondary));
				PushTextRole(theme, TextRole::Caption);
				FittedText(diagram ? label + "  \xC2\xB7  diagram preview not available" : label, right - left - copyWidth - theme.metrics.Space(3), &muted);
				PopTextRole();
				if (diagram && ImGui::IsItemHovered())
					ImGui::SetTooltip("Only Mermaid flowcharts (flowchart / graph) are drawn here; this one is shown as its source.");
				ImGui::SameLine((std::max)(left, right - copyWidth));
				if (ChipButton(theme, copyLabel, copyWidth))
					ImGui::SetClipboardText(block.code.c_str());
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Copy the block's text");
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(2.0f)));
			}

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
			{
				static const char* const kCLike[] = { "cpp", "c++", "c", "h", "hpp", "cc", "cxx", "cs", "java", "js", "ts", "rust", "go" };
				const bool cLike = std::any_of(std::begin(kCLike), std::end(kCLike), [&](const char* name) { return block.language == name; });
				if (!cLike)
					ImGui::TextUnformatted(block.code.c_str(), block.code.c_str() + block.code.size());
				else
				{
					// Coloured as in the code view: keywords, types, strings, comments, numbers, function names.
					const auto spans = CppSyntaxSpans(block.code);
					std::size_t lineStart = 0;
					for (std::size_t row = 0; lineStart <= block.code.size(); ++row)
					{
						std::size_t lineEnd = block.code.find('\n', lineStart);
						if (lineEnd == std::string::npos)
							lineEnd = block.code.size();
						const std::string line = block.code.substr(lineStart, lineEnd - lineStart);
						std::vector<Token> tones(line.size(), Token::Text);
						if (row < spans.size())
							for (const SyntaxSpan& span : spans[row])
								for (int at = (std::max)(0, span.begin); at < span.end && at < static_cast<int>(line.size()); ++at)
									tones[static_cast<std::size_t>(at)] = span.kind == "keyword" ? Token::SynKeyword : span.kind == "type" ? Token::SynType
										: span.kind == "string" ? Token::SynString : span.kind == "comment" ? Token::SynComment
										: span.kind == "number" ? Token::SynNumber : span.kind == "function" ? Token::SynFunction : Token::Text;
						ImGui::TextUnformatted("");
						for (std::size_t at = 0; at < line.size();)
						{
							std::size_t stop = at + 1;
							while (stop < line.size() && tones[stop] == tones[at])
								++stop;
							ImGui::SameLine(0.0f, 0.0f);
							ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tones[at])));
							ImGui::TextUnformatted(line.c_str() + at, line.c_str() + stop);
							ImGui::PopStyleColor();
							at = stop;
						}
						lineStart = lineEnd + 1;
					}
				}
			}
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
				FlowRuns(theme, block.runs, fontSize * HeadingScale(theme, block.level), Token::Text, true, width);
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
				const float box = fontSize * 0.85f;   // a task's box takes the marker's place, with a gap before the words
				const float indent = indentStep * static_cast<float>(block.level + 1) + (block.task >= 0 ? box * 0.5f : 0.0f);
				const ImVec2 marker = ImGui::GetCursorScreenPos();
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const ImU32 markerColor = ToU32(theme.Get(Token::TextSecondary));
				if (block.task >= 0)
				{
					// A task: an empty box, or a filled one with a tick; done tasks read fainter.
					const ImVec2 boxMin(marker.x + indent - box - theme.metrics.Space(2), marker.y + (fontSize - box) * 0.5f + 1.0f);
					const ImVec2 boxMax(boxMin.x + box, boxMin.y + box);
					if (block.task == 1)
					{
						drawList->AddRectFilled(boxMin, boxMax, ToU32(theme.Get(Token::Success)), box * 0.25f);
						const ImVec2 tick = ImGui::CalcTextSize(ICON_FA_CHECK);
						const float tickScale = box * 0.75f / (std::max)(1.0f, tick.y);
						DrawLoggedText(drawList, ImGui::GetFont(), ImGui::GetFontSize() * tickScale, ImVec2(boxMin.x + (box - tick.x * tickScale) * 0.5f, boxMin.y + (box - tick.y * tickScale) * 0.5f), ToU32(theme.Get(Token::Surface0)), ICON_FA_CHECK);
					}
					else
						drawList->AddRect(boxMin, boxMax, markerColor, box * 0.25f, 0, 1.5f);
				}
				else if (block.kind == BlockKind::Bullet)
				{
					drawList->AddCircleFilled(ImVec2(marker.x + indent - indentStep * 0.5f, marker.y + fontSize * 0.55f),
						(std::max)(2.0f, fontSize * 0.14f), markerColor);
				}
				else
				{
					const std::string number = std::to_string(block.number) + ".";
					const float numberWidth = ImGui::CalcTextSize(number.c_str()).x;
					DrawLoggedText(drawList, ImVec2(marker.x + indent - numberWidth - fontSize * 0.4f, marker.y), markerColor, number.c_str());
				}
				ImGui::Indent(indent);
				FlowRuns(theme, block.runs, fontSize, block.task == 1 ? Token::TextMuted : Token::Text, false, width - indent);
				ImGui::Unindent(indent);
				break;
			}
			case BlockKind::Quote:
			{
				// A quote is a tinted box with a bar at its left; a callout ([!NOTE], [!WARNING], ...) adds its colour,
				// icon and name on top, as on GitHub.
				struct Look
				{
					const char* name;
					const char* icon;
					const char* title;
					Token tone;
				};
				static const Look kLooks[] = {
					{ "note", ICON_FA_CIRCLE_INFO, "Note", Token::Info },
					{ "tip", ICON_FA_LIGHTBULB, "Tip", Token::Success },
					{ "important", ICON_FA_STAR, "Important", Token::SynKeyword },
					{ "warning", ICON_FA_TRIANGLE_EXCLAMATION, "Warning", Token::Warning },
					{ "caution", ICON_FA_CIRCLE_EXCLAMATION, "Caution", Token::Error },
				};
				const Look* look = nullptr;
				for (const Look& candidate : kLooks)
					if (block.callout == candidate.name)
						look = &candidate;
				const Rgba tone = theme.Get(look != nullptr ? look->tone : Token::Accent);
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				const ImVec2 top = ImGui::GetCursorScreenPos();
				const float padding = theme.metrics.Space(2);
				drawList->ChannelsSplit(2);
				drawList->ChannelsSetCurrent(1);
				ImGui::Dummy(ImVec2(0.0f, padding * 0.5f));
				ImGui::Indent(padding * 1.5f);
				const float inner = width - padding * 2.5f;
				if (look != nullptr)
				{
					const std::string name = block.calloutTitle.empty() ? std::string(look->title) : block.calloutTitle;
					const std::vector<InlineRun> title = { InlineRun{ std::string(look->icon) + "  " + name, StylePlain, std::string(), std::string() } };
					FlowRuns(theme, title, fontSize, look->tone, true, inner);
				}
				if (!block.runs.empty())
					FlowRuns(theme, block.runs, fontSize, look != nullptr ? Token::Text : Token::TextSecondary, false, inner);
				ImGui::Unindent(padding * 1.5f);
				ImGui::Dummy(ImVec2(0.0f, padding * 0.5f));
				const float bottom = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
				drawList->ChannelsSetCurrent(0);
				const float rounding = theme.metrics.Scaled(theme.metrics.radiusSmall);
				drawList->AddRectFilled(top, ImVec2(top.x + width, bottom), ToU32(Faded(tone, look != nullptr ? 0.12f : 0.06f)), rounding);
				drawList->AddRectFilled(top, ImVec2(top.x + 3.0f, bottom), ToU32(tone), rounding, ImDrawFlags_RoundCornersLeft);
				drawList->ChannelsMerge();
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

	void DrawHtmlCards(const RedSquirrelTheme& theme, const std::vector<HtmlCard>& cards, float width, ImFont* codeFont)
	{
		const float gap = theme.metrics.Space(3);
		const float padding = theme.metrics.Space(3);
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		const auto columnsOf = [](const HtmlCard& card) { return (card.plain || card.size == "wide" ? 12 : card.size == "half" ? 6 : 4); };
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		std::size_t index = 0;
		while (index < cards.size())
		{
			// One row: cards while their columns fit in 12.
			std::size_t rowEnd = index;
			int used = 0;
			while (rowEnd < cards.size() && (rowEnd == index || used + columnsOf(cards[rowEnd]) <= 12))
				used += columnsOf(cards[rowEnd++]);
			const ImVec2 rowTop = ImGui::GetCursorScreenPos();
			float x = rowTop.x;
			float tallest = 0.0f;
			drawList->ChannelsSplit(2);
			std::vector<std::pair<ImVec2, ImVec2>> frames;
			for (std::size_t at = index; at < rowEnd; ++at)
			{
				const HtmlCard& card = cards[at];
				const float columns = static_cast<float>(columnsOf(card));
				const float cardWidth = (width + gap) * columns / 12.0f - gap;
				const float inner = card.plain ? cardWidth : cardWidth - padding * 2.0f;
				drawList->ChannelsSetCurrent(1);
				ImGui::SetCursorScreenPos(ImVec2(x + (card.plain ? 0.0f : padding), rowTop.y + (card.plain ? 0.0f : padding)));
				ImGui::PushID(static_cast<int>(at));
				ImGui::BeginGroup();
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + inner);
				// Nothing spills into the next card: a mark glued to a long name is cut at the card's edge.
				ImGui::PushClipRect(ImVec2(x, rowTop.y), ImVec2(x + cardWidth - (card.plain ? 0.0f : padding * 0.5f), rowTop.y + 100000.0f), true);
				DrawMarkdown(theme, card.blocks, inner, codeFont);
				ImGui::PopClipRect();
				ImGui::PopTextWrapPos();
				ImGui::EndGroup();
				ImGui::PopID();
				const float height = ImGui::GetItemRectMax().y - rowTop.y + (card.plain ? 0.0f : padding);
				tallest = (std::max)(tallest, height);
				if (!card.plain)
					frames.push_back({ ImVec2(x, rowTop.y), ImVec2(x + cardWidth, 0.0f) });
				x += cardWidth + gap;
			}
			// The frames, all as tall as the row, under their content.
			drawList->ChannelsSetCurrent(0);
			std::size_t frame = 0;
			for (std::size_t at = index; at < rowEnd; ++at)
			{
				const HtmlCard& card = cards[at];
				if (card.plain)
					continue;
				const ImVec2 min = frames[frame].first;
				const ImVec2 max(frames[frame].second.x, rowTop.y + tallest);
				++frame;
				const Token tone = card.tone == "ok" ? Token::Success : card.tone == "warn" ? Token::Warning : card.tone == "bad" ? Token::Error
					: card.tone == "accent" ? Token::Accent : Token::Border;
				drawList->AddRectFilled(min, max, ToU32(theme.Get(Token::Surface1)), rounding);
				if (tone != Token::Border)
					drawList->AddRectFilled(min, ImVec2(min.x + 3.0f, max.y), ToU32(theme.Get(tone)), rounding, ImDrawFlags_RoundCornersLeft);
				drawList->AddRect(min, max, ToU32(theme.Get(tone == Token::Border ? Token::Border : tone)), rounding, 0, tone == Token::Border ? 1.0f : 1.2f);
			}
			drawList->ChannelsMerge();
			ImGui::SetCursorScreenPos(ImVec2(rowTop.x, rowTop.y + tallest + gap));
			ImGui::Dummy(ImVec2(width, 0.0f));
			index = rowEnd;
		}
	}

	void SetLinkAction(std::function<void(const std::string&)> action)
	{
		LinkAction() = std::move(action);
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
