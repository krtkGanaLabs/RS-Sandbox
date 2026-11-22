#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelWidgets.h"

#include <algorithm>
#include <cstdio>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string> Strings(const Json& value)
		{
			std::vector<std::string> result;
			if (!value.is_array())
				return result;
			for (const Json& item : value)
				if (item.is_string())
					result.push_back(item.get<std::string>());
			return result;
		}

		Token SyntaxToken(SpanKind kind)
		{
			switch (kind)
			{
			case SpanKind::Type:     return Token::SynType;
			case SpanKind::String:   return Token::SynString;
			case SpanKind::Comment:  return Token::SynComment;
			case SpanKind::Number:   return Token::SynNumber;
			case SpanKind::Function: return Token::SynFunction;
			default:                 return Token::SynKeyword;
			}
		}

		bool IsStrong(SpanKind kind) { return kind == SpanKind::AddStrong || kind == SpanKind::RemoveStrong; }

		void PushCodeFont(ImFont* font)
		{
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}

		enum class LineNumbers { Both, Old, New };

		void DrawRow(const RedSquirrelTheme& theme, const DiffRow& row, float gutterWidth, float rowWidth,
			LineNumbers numbers = LineNumbers::Both, bool highlighted = false)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lineHeight = ImGui::GetTextLineHeight();
			const float textX = origin.x + gutterWidth;

			if (row.kind == DiffRowKind::Gap)
			{
				drawList->AddRectFilled(origin, ImVec2(origin.x + rowWidth, origin.y + lineHeight), ToU32(theme.Get(Token::Surface2)));
				DrawLoggedText(drawList, ImVec2(textX, origin.y), ToU32(theme.Get(Token::TextMuted)), "...");
				ImGui::Dummy(ImVec2(rowWidth, lineHeight));
				return;
			}
			if (row.kind != DiffRowKind::Context || highlighted)
				drawList->AddRectFilled(origin, ImVec2(origin.x + rowWidth, origin.y + lineHeight),
					ToU32(theme.Get(highlighted ? Token::CardEnd : row.kind == DiffRowKind::Added ? Token::DiffAdd : Token::DiffRemove)));

			char gutter[32];
			if (numbers == LineNumbers::Both)
				std::snprintf(gutter, sizeof(gutter), "%5s %5s %c",
					row.oldLine ? std::to_string(row.oldLine).c_str() : "",
					row.newLine ? std::to_string(row.newLine).c_str() : "",
					row.kind == DiffRowKind::Added ? '+' : row.kind == DiffRowKind::Removed ? '-' : ' ');
			else
				std::snprintf(gutter, sizeof(gutter), "%5d  ", numbers == LineNumbers::Old ? row.oldLine : row.newLine);
			DrawLoggedText(drawList, origin, ToU32(theme.Get(Token::TextMuted)), gutter);

			const char* text = row.text.c_str();
			auto xAt = [&](size_t byte) { return textX + ImGui::CalcTextSize(text, text + byte).x; };

			// Changed words: a stronger background under the text.
			for (const DiffSpan& span : row.spans)
				if (IsStrong(span.kind))
					drawList->AddRectFilled(ImVec2(xAt(span.begin), origin.y), ImVec2(xAt(span.end), origin.y + lineHeight),
						ToU32(theme.Get(span.kind == SpanKind::AddStrong ? Token::DiffAddStrong : Token::DiffRemoveStrong)), 2.0f);

			// Text in pieces: plain between syntax spans, coloured inside them.
			const ImU32 plain = ToU32(theme.Get(Token::Text));
			size_t cursor = 0;
			for (const DiffSpan& span : row.spans)
			{
				if (IsStrong(span.kind) || span.begin < cursor)
					continue;
				if (span.begin > cursor)
					DrawLoggedText(drawList, ImVec2(xAt(cursor), origin.y), plain, text + cursor, text + span.begin);
				DrawLoggedText(drawList, ImVec2(xAt(span.begin), origin.y), ToU32(theme.Get(SyntaxToken(span.kind))), text + span.begin, text + span.end);
				cursor = span.end;
			}
			if (cursor < row.text.size())
				DrawLoggedText(drawList, ImVec2(xAt(cursor), origin.y), plain, text + cursor, text + row.text.size());

			ImGui::Dummy(ImVec2((std::max)(rowWidth, gutterWidth + xAt(row.text.size()) - textX), lineHeight));
		}
	}

	PlanView PlanFromJson(const Json& plan)
	{
		PlanView view;
		if (!plan.is_object())
			return view;
		view.title = plan.value("title", "Plan");
		view.concepts = Strings(plan.value("concepts", Json::array()));
		view.risks = Strings(plan.value("risks", Json::array()));
		for (const Json& function : plan.value("functions", Json::array()))
			if (function.is_object())
				view.functions.push_back({ function.value("name", ""), function.value("rel_path", ""), function.value("why", "") });
		for (const Json& step : plan.value("steps", Json::array()))
			if (step.is_object())
				view.steps.push_back({ step.value("goal", ""), Strings(step.value("files", Json::array())) });
		return view;
	}

	std::vector<DiffFile> DiffFilesFromProposal(const Json& proposal)
	{
		std::vector<DiffFile> files;
		for (const Json& diff : proposal.value("diffs", Json::array()))
		{
			DiffFile file;
			file.relPath = diff.value("rel_path", "");
			file.added = diff.value("lines_added", 0);
			file.removed = diff.value("lines_removed", 0);
			const Json hunks = diff.value("hunks", Json::array());
			if (hunks.empty())
			{
				file.rows = RowsFromUnified(diff.value("unified", ""));
			}
			else
			{
				std::vector<DiffHunkInput> inputs;
				for (const Json& hunk : hunks)
				{
					DiffHunkInput input;
					input.oldStart = hunk.value("old_start", 0);
					input.newStart = hunk.value("new_start", 0);
					input.lines = Strings(hunk.value("lines", Json::array()));
					for (const Json& line : hunk.value("spans", Json::array()))
					{
						auto& spans = input.spans.emplace_back();
						for (const Json& span : line)
							if (span.is_array() && span.size() == 3)
								spans.push_back({ span[0].get<int>(), span[1].get<int>(), span[2].get<std::string>() });
					}
					inputs.push_back(std::move(input));
				}
				file.rows = RowsFromHunks(inputs);
			}
			files.push_back(std::move(file));
		}
		return files;
	}

	DiffFile DiffFileFromInterrupt(const std::string& relPath, const Json& diff)
	{
		DiffFile file;
		file.relPath = relPath;
		if (diff.is_object())
		{
			file.added = diff.value("lines_added", 0);
			file.removed = diff.value("lines_removed", 0);
			file.rows = RowsFromUnified(diff.value("unified", ""));
		}
		return file;
	}

	GraphFigure FigureFromJson(const Json& figure)
	{
		GraphFigure result;
		for (const Json& node : figure.value("nodes", Json::array()))
			result.nodes.push_back({ node.value("id", ""), node.value("label", ""), node.value("kind", ""), node.value("rel_path", "") });
		for (const Json& edge : figure.value("edges", Json::array()))
			result.Connect(edge.value("from", ""), edge.value("to", ""));
		LayoutGraph(result);
		return result;
	}

	void DrawPlanCard(const RedSquirrelTheme& theme, PlanView& plan)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_LIST_CHECK "  %s", plan.title.c_str());
		for (size_t index = 0; index < plan.steps.size(); ++index)
		{
			const PlanView::Step& step = plan.steps[index];
			ImGui::TextWrapped("%zu.  %s", index + 1, step.goal.c_str());
			if (!step.files.empty())
			{
				std::string files;
				for (const std::string& file : step.files)
					files += (files.empty() ? "" : ", ") + file;
				ImGui::Indent();
				TextColoredWrapped(muted, ICON_FA_FILE_CODE "  %s", files.c_str());
				ImGui::Unindent();
			}
		}
		for (const std::string& risk : plan.risks)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", risk.c_str());
		if (!plan.figure.nodes.empty())
		{
			ImGui::SetNextItemOpen(true, ImGuiCond_Once);
			if (ImGui::TreeNode("##figure", "Figure (%zu %s)", plan.figure.nodes.size(), (plan.figure.nodes.size() == 1 ? "function" : "functions")))
			{
				DrawGraphCanvas(theme, plan.figure, plan.figureView,
					ImVec2(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(220.0f)), true);
				ImGui::TreePop();
			}
		}
		if (!plan.functions.empty() && ImGui::TreeNode("##functions", "Functions (%zu)", plan.functions.size()))
		{
			for (const PlanView::Function& function : plan.functions)
			{
				ImGui::BulletText("%s", function.name.c_str());
				ImGui::SameLine();
				TextColoredWrapped(muted, "%s  %s", function.relPath.c_str(), function.why.c_str());
			}
			ImGui::TreePop();
		}
		if (!plan.concepts.empty() && ImGui::TreeNode("##concepts", "Concepts (%zu)", plan.concepts.size()))
		{
			for (const std::string& idea : plan.concepts)
				ImGui::BulletText("%s", idea.c_str());
			ImGui::TreePop();
		}
	}

	void DrawCodeRows(const RedSquirrelTheme& theme, const std::vector<DiffRow>& rows, ImFont* codeFont, ImVec2 size,
		int& scrollToLine, int highlightLine, CodeLines* picked, const std::map<int, Token>* marks)
	{
		if (codeFont != nullptr)
			PushCodeFont(codeFont);
		const float lineHeight = ImGui::GetTextLineHeight();
		const float gutterWidth = ImGui::CalcTextSize("00000  ").x;
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
		if (ImGui::BeginChild("##codeRows", size, false, ImGuiWindowFlags_HorizontalScrollbar))
		{
			if (scrollToLine > 0)
			{
				ImGui::SetScrollY((std::max)(0.0f, (scrollToLine - 1) * lineHeight - ImGui::GetWindowHeight() * 0.3f));
				scrollToLine = 0;
			}
			const float rowWidth = ImGui::GetContentRegionAvail().x;
			const bool hovered = picked != nullptr && ImGui::IsWindowHovered();
			const float mouseY = ImGui::GetMousePos().y;
			static int dragFrom = 0;   // the line a drag started on; one drag at a time
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(rows.size()), lineHeight);
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const DiffRow& row = rows[static_cast<size_t>(index)];
					const ImVec2 rowStart = ImGui::GetCursorScreenPos();
					const float top = rowStart.y;
					DrawRow(theme, row, gutterWidth, rowWidth, LineNumbers::New,
						row.newLine == highlightLine || (picked != nullptr && picked->Contains(row.newLine)));
					if (marks != nullptr && row.newLine > 0)
						if (const auto marked = marks->find(row.newLine); marked != marks->end())
						{
							// A finding on this line: a dot at the gutter's left edge, in its severity's tone.
							const float radius = lineHeight * 0.2f;
							ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(rowStart.x + radius + 1.0f, top + lineHeight * 0.5f), radius,
								ToU32(theme.Get(marked->second)));
						}
					if (!hovered || row.newLine <= 0 || mouseY < top || mouseY >= top + lineHeight)
						continue;
					if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
					{
						if (ImGui::GetIO().KeyShift && picked->Has())
						{
							picked->first = (std::min)(picked->first, row.newLine);
							picked->last = (std::max)(picked->last, row.newLine);
						}
						else
							*picked = { row.newLine, row.newLine };
						dragFrom = row.newLine;
					}
					else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) && dragFrom > 0)
						*picked = { (std::min)(dragFrom, row.newLine), (std::max)(dragFrom, row.newLine) };
				}
			if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
				dragFrom = 0;
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		if (codeFont != nullptr)
			ImGui::PopFont();
	}

	void DrawDiffBody(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, ImVec2 size, bool sideBySide)
	{
		if (codeFont != nullptr)
			PushCodeFont(codeFont);
		const float lineHeight = ImGui::GetTextLineHeight();
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
		if (ImGui::BeginChild(("##diffBody/" + file.relPath).c_str(), size, false, sideBySide ? 0 : ImGuiWindowFlags_HorizontalScrollbar))
		{
			const float width = ImGui::GetContentRegionAvail().x;
			ImGuiListClipper clipper;
			if (!sideBySide)
			{
				const float gutterWidth = ImGui::CalcTextSize("00000 00000 + ").x;
				clipper.Begin(static_cast<int>(file.rows.size()), lineHeight);
				while (clipper.Step())
					for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
						DrawRow(theme, file.rows[static_cast<size_t>(index)], gutterWidth, width);
			}
			else
			{
				// Each half is clipped to its own column; long lines are cut, not wrapped.
				const std::vector<SideBySideRow> pairs = PairSideBySide(file.rows);
				const float gutterWidth = ImGui::CalcTextSize("00000  ").x;
				const float half = (width - 2.0f) * 0.5f;
				ImDrawList* drawList = ImGui::GetWindowDrawList();
				clipper.Begin(static_cast<int>(pairs.size()), lineHeight);
				while (clipper.Step())
				{
					for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
					{
						const SideBySideRow& pair = pairs[static_cast<size_t>(index)];
						const ImVec2 start = ImGui::GetCursorScreenPos();
						for (int side = 0; side < 2; ++side)
						{
							const int rowIndex = side == 0 ? pair.left : pair.right;
							const ImVec2 columnMin(start.x + side * (half + 2.0f), start.y);
							const ImVec2 columnMax(columnMin.x + half, start.y + lineHeight);
							drawList->PushClipRect(columnMin, columnMax, true);
							ImGui::SetCursorScreenPos(columnMin);
							if (rowIndex < 0)
								drawList->AddRectFilled(columnMin, columnMax, ToU32(theme.Get(Token::Surface2)));
							else
								DrawRow(theme, file.rows[static_cast<size_t>(rowIndex)], gutterWidth, half,
									side == 0 ? LineNumbers::Old : LineNumbers::New);
							drawList->PopClipRect();
						}
						ImGui::SetCursorScreenPos(start);
						ImGui::Dummy(ImVec2(width, lineHeight));
					}
				}
				drawList->AddLine(ImVec2(ImGui::GetWindowPos().x + half + 1.0f, ImGui::GetWindowPos().y),
					ImVec2(ImGui::GetWindowPos().x + half + 1.0f, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()),
					ToU32(theme.Get(Token::Border)));
			}
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		if (codeFont != nullptr)
			ImGui::PopFont();
	}

	void DrawDiffFile(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, int maxRows)
	{
		TextColoredWrapped(ToVec4(theme.Get(Token::Text)), ICON_FA_FILE_CODE "  %s", file.relPath.c_str());
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "+%d", file.added);
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "-%d", file.removed);
		if (file.rows.empty())
			return;

		if (codeFont != nullptr)
			PushCodeFont(codeFont);
		const float lineHeight = ImGui::GetTextLineHeight();
		const float gutterWidth = ImGui::CalcTextSize("00000 00000 + ").x;
		const int visibleRows = (std::min)(static_cast<int>(file.rows.size()), maxRows);
		const ImVec2 size(0.0f, visibleRows * lineHeight + ImGui::GetStyle().ScrollbarSize + 2.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
		if (ImGui::BeginChild(("##diff/" + file.relPath).c_str(), size, false, ImGuiWindowFlags_HorizontalScrollbar))
		{
			const float rowWidth = ImGui::GetContentRegionAvail().x;
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(file.rows.size()), lineHeight);
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
					DrawRow(theme, file.rows[static_cast<size_t>(index)], gutterWidth, rowWidth);
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		if (codeFont != nullptr)
			ImGui::PopFont();
	}
}
