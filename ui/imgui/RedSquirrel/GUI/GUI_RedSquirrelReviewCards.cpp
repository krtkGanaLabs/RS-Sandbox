#include "GUI_RedSquirrelReviewCards.h"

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

		void DrawRow(const RedSquirrelTheme& theme, const DiffRow& row, float gutterWidth, float rowWidth,
			bool singleNumber = false, bool highlighted = false)
		{
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lineHeight = ImGui::GetTextLineHeight();
			const float textX = origin.x + gutterWidth;

			if (row.kind == DiffRowKind::Gap)
			{
				drawList->AddRectFilled(origin, ImVec2(origin.x + rowWidth, origin.y + lineHeight), ToU32(theme.Get(Token::Surface2)));
				drawList->AddText(ImVec2(textX, origin.y), ToU32(theme.Get(Token::TextMuted)), "...");
				ImGui::Dummy(ImVec2(rowWidth, lineHeight));
				return;
			}
			if (row.kind != DiffRowKind::Context || highlighted)
				drawList->AddRectFilled(origin, ImVec2(origin.x + rowWidth, origin.y + lineHeight),
					ToU32(theme.Get(highlighted ? Token::CardEnd : row.kind == DiffRowKind::Added ? Token::DiffAdd : Token::DiffRemove)));

			char numbers[32];
			if (singleNumber)
				std::snprintf(numbers, sizeof(numbers), "%5d  ", row.newLine);
			else
				std::snprintf(numbers, sizeof(numbers), "%5s %5s %c",
					row.oldLine ? std::to_string(row.oldLine).c_str() : "",
					row.newLine ? std::to_string(row.newLine).c_str() : "",
					row.kind == DiffRowKind::Added ? '+' : row.kind == DiffRowKind::Removed ? '-' : ' ');
			drawList->AddText(origin, ToU32(theme.Get(Token::TextMuted)), numbers);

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
					drawList->AddText(ImVec2(xAt(cursor), origin.y), plain, text + cursor, text + span.begin);
				drawList->AddText(ImVec2(xAt(span.begin), origin.y), ToU32(theme.Get(SyntaxToken(span.kind))),
					text + span.begin, text + span.end);
				cursor = span.end;
			}
			if (cursor < row.text.size())
				drawList->AddText(ImVec2(xAt(cursor), origin.y), plain, text + cursor, text + row.text.size());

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
		ImGui::TextColored(ToVec4(theme.Get(Token::Text)), ICON_FA_LIST_CHECK "  %s", plan.title.c_str());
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
				ImGui::TextColored(muted, ICON_FA_FILE_CODE "  %s", files.c_str());
				ImGui::Unindent();
			}
		}
		for (const std::string& risk : plan.risks)
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), ICON_FA_TRIANGLE_EXCLAMATION "  %s", risk.c_str());
		if (!plan.figure.nodes.empty())
		{
			ImGui::SetNextItemOpen(true, ImGuiCond_Once);
			if (ImGui::TreeNode("##figure", "Figure (%zu functions)", plan.figure.nodes.size()))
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
				ImGui::TextColored(muted, "%s  %s", function.relPath.c_str(), function.why.c_str());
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
		int& scrollToLine, int highlightLine)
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
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(rows.size()), lineHeight);
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const DiffRow& row = rows[static_cast<size_t>(index)];
					DrawRow(theme, row, gutterWidth, rowWidth, true, row.newLine == highlightLine);
				}
		}
		ImGui::EndChild();
		ImGui::PopStyleVar();
		if (codeFont != nullptr)
			ImGui::PopFont();
	}

	void DrawDiffFile(const RedSquirrelTheme& theme, const DiffFile& file, ImFont* codeFont, int maxRows)
	{
		ImGui::TextColored(ToVec4(theme.Get(Token::Text)), ICON_FA_FILE_CODE "  %s", file.relPath.c_str());
		ImGui::SameLine();
		ImGui::TextColored(ToVec4(theme.Get(Token::Success)), "+%d", file.added);
		ImGui::SameLine();
		ImGui::TextColored(ToVec4(theme.Get(Token::Error)), "-%d", file.removed);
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
