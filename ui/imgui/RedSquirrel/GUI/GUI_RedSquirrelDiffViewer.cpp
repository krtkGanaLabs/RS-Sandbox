#include "GUI_RedSquirrelDiffViewer.h"

#include "GUI_RedSquirrelReviewCards.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"

namespace redsquirrel
{
	namespace
	{
		bool PillToggle(const RedSquirrelTheme& theme, const char* label, bool chosen)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(chosen ? Token::CardEnd : Token::Surface1)));
			ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
			const bool clicked = ChipButton(theme, label);
			ImGui::PopStyleVar();
			ImGui::PopStyleColor();
			return clicked;
		}
	}

	void GUI_RedSquirrelDiffViewer::Show(std::string newTitle, std::vector<DiffFile> newFiles)
	{
		title = std::move(newTitle);
		files = std::move(newFiles);
		selectedFile = 0;
		focusWindow = true;
	}

	void GUI_RedSquirrelDiffViewer::Draw(const RedSquirrelTheme& theme)
	{
		if (files.empty())
			return;   // opens from a diff card
		if (focusWindow)
		{
			ImGui::SetNextWindowFocus();
			focusWindow = false;
		}
		bool open = true;
		// Each time it opens: centred and large over the panels, like Settings and Flows (a docked one stays docked).
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
			ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.75f, viewport->WorkSize.y * 0.8f), ImGuiCond_Appearing);
		if (BeginFloatingWindow(theme, ICON_FA_CODE_COMPARE "  Diff###RedSquirrel/Diff", &open))
		{
			ImGui::TextUnformatted(title.c_str());
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			if (PillToggle(theme, "Side by side", sideBySide))
				sideBySide = true;
			ImGui::SameLine();
			if (PillToggle(theme, "Unified", !sideBySide))
				sideBySide = false;
			if (files.size() > 1)
			{
				for (size_t index = 0; index < files.size(); ++index)
				{
					ImGui::PushID(static_cast<int>(index));
					if (index > 0)
						ImGui::SameLine();
					if (PillToggle(theme, files[index].relPath.c_str(), index == selectedFile))
						selectedFile = index;
					ImGui::PopID();
				}
			}
			const DiffFile& file = files[selectedFile < files.size() ? selectedFile : 0];
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_FILE_CODE "  %s", file.relPath.c_str());
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(Token::Success)), "+%d", file.added);
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "-%d", file.removed);
			DrawDiffBody(theme, file, codeFont, ImGui::GetContentRegionAvail(), sideBySide);
		}
		ImGui::End();
		if (!open)
			files.clear();
	}

	void GUI_RedSquirrelTracePanel::Show(const std::string& id)
	{
		traceId = id;
		steps.clear();
		error.clear();
		summary.clear();
		loading = true;
		focusWindow = true;
	}

	void GUI_RedSquirrelTracePanel::Load(const std::string& id, bool ok, const std::string& loadError,
		const std::vector<TraceStepRow>& loadedSteps, std::string loadedSummary)
	{
		if (id != traceId)
			return;
		loading = false;
		error = ok ? std::string() : loadError;
		steps = loadedSteps;
		summary = std::move(loadedSummary);
	}

	void GUI_RedSquirrelTracePanel::Draw(const RedSquirrelTheme& theme)
	{
		if (traceId.empty())
			return;
		if (focusWindow)
		{
			ImGui::SetNextWindowFocus();
			focusWindow = false;
		}
		bool open = true;
		// Each time it opens: centred and large over the panels, like Settings and Flows (a docked one stays docked).
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
			ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.5f, viewport->WorkSize.y * 0.7f), ImGuiCond_Appearing);
		if (BeginFloatingWindow(theme, ICON_FA_LIST "  What it did###RedSquirrel/Trace", &open))
		{
			const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
			if (loading)
				TextColoredWrapped(muted, "Loading...");
			else if (!error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", error.c_str());
			else
			{
				ImGui::TextWrapped("%s", summary.c_str());
				ImGui::Spacing();
				DrawTokens(theme);
				for (size_t index = 0; index < steps.size(); ++index)
				{
					const TraceStepRow& step = steps[index];
					ImGui::PushID(static_cast<int>(index));
					const char* icon = step.kind == "tool" ? ICON_FA_WRENCH : step.kind == "llm" ? ICON_FA_BRAIN : ICON_FA_GEAR;
					const std::string time = step.durationMs > 0 ? std::to_string(step.durationMs) + " ms" : std::string();
					NavRow(theme, "##step", icon, step.name.c_str(), time.c_str(), false, 0.0f, false);
					if ((!step.input.empty() || !step.output.empty()) && ImGui::IsItemHovered())
					{
						ImGui::BeginTooltip();
						ImGui::PushTextWrapPos(theme.metrics.Scaled(520.0f));
						if (!step.input.empty())
							TextColoredWrapped(muted, "In: %s", step.input.c_str());
						if (!step.output.empty())
							ImGui::Text("Out: %s", step.output.c_str());
						ImGui::PopTextWrapPos();
						ImGui::EndTooltip();
					}
					if (!step.error.empty())
						TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "    %s", step.error.c_str());
					ImGui::PopID();
				}
				if (steps.empty())
					TextColoredWrapped(muted, "No steps were recorded.");
			}
		}
		ImGui::End();
		if (!open)
			traceId.clear();
	}

	void GUI_RedSquirrelTracePanel::DrawTokens(const RedSquirrelTheme& theme)
	{
		if (tokens.empty())
			return;
		TraceTokenRow total{ "All steps", 0, 0, 0, 0 };
		for (const TraceTokenRow& row : tokens)
		{
			total.input += row.input;
			total.output += row.output;
			total.cached += row.cached;
			total.calls += row.calls;
		}
		if (BeginFlatCard(theme, "##tokens"))
		{
			ImGui::TextUnformatted(ICON_FA_COINS "  Tokens per step");
			const ImGuiTableFlags flags = ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH;
			if (ImGui::BeginTable("##tokenTable", 5, flags))
			{
				ImGui::TableSetupColumn("Step", ImGuiTableColumnFlags_WidthStretch, 3.0f);
				for (const char* heading : { "In", "Out", "Cached", "Calls" })
					ImGui::TableSetupColumn(heading, ImGuiTableColumnFlags_WidthStretch, 1.0f);
				ImGui::TableHeadersRow();
				const auto drawRow = [&theme](const TraceTokenRow& row, bool strong)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (strong)
						ImGui::TextUnformatted(row.step.c_str());
					else
						TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", row.step.c_str());
					for (const int value : { row.input, row.output, row.cached, row.calls })
					{
						ImGui::TableNextColumn();
						ImGui::Text("%d", value);
					}
				};
				drawRow(total, true);
				for (const TraceTokenRow& row : tokens)
					drawRow(row, false);
				ImGui::EndTable();
			}
		}
		EndFlatCard();
		ImGui::Spacing();
	}
}
