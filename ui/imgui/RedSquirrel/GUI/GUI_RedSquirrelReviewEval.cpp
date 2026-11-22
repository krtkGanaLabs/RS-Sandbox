#include "GUI_RedSquirrelReviewEval.h"

#include <cstdio>
#include <string>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelUiCall.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelLocalModelManager.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReviewEval.h"
#include "imgui.h"

namespace redsquirrel
{
	ReviewExplainFn ReviewLocalExplain()
	{
		return [](const ReviewFinding& finding)
		{
			ReviewExplanation explanation;
			LocalModelManager& model = LocalModelManager::Shared();
			if (model.State() != LocalModelManager::Status::Ready)
			{
				explanation.error = "The local model is not running. Start it in Settings, then ask again.";
				return explanation;
			}
			const LocalAnswer answer = model.Ask(ReviewExplainPrompt(finding), nullptr, nullptr);
			explanation.tokens = answer.tokens;
			if (!answer.error.empty())
			{
				explanation.error = answer.error;
				return explanation;
			}
			const ReviewExplanation parsed = ReviewParseExplanation(answer.text);
			explanation.reason = parsed.reason;
			explanation.priority = parsed.priority;
			return explanation;
		};
	}

	std::string ReviewSourceSetting()
	{
		return (RedSquirrelCapabilities::Setting("review_source") == "local" ? "local" : "rules");
	}

	std::string ReviewEvalStart(const std::filesystem::path& repoRoot, const std::string& source)
	{
		if (repoRoot.empty())
			return "Open a repository first";
		if (source != "rules" && source != "local")
			return "source is rules or local";
		ReviewEvalService& service = ReviewEvalService::Shared();
		if (service.GetState() == ReviewEvalService::State::Running)
			return "The evaluation is already running";
		ReviewEvalSetup setup;
		setup.repoRoot = repoRoot;
		setup.dataFolder = DefaultDataFolder() / "revieweval-jobs";   // its own folder: these jobs are not the Jobs place's
		setup.source = source;
		if (source == "local")
			setup.explain = ReviewLocalExplain();
		service.Start([setup](const ReviewCase& reviewCase, const std::atomic<bool>* cancel) { return RunReviewCase(reviewCase, setup, cancel); }, source);
		return std::string();
	}

	void ReviewEvalDraw(const RedSquirrelTheme& theme, const std::filesystem::path& repoRoot, const UiCall& uiCall)
	{
		ReviewEvalService& service = ReviewEvalService::Shared();
		PageHeader(theme, ICON_FA_LIST_CHECK, "Review eval",
			"Scores the known review cases (tests/eval/reviews.json) on the rules: what the review found, missed and made up, and how long it took. Nothing leaves this PC.");
		const ReviewEvalService::State state = service.GetState();
		const bool running = (state == ReviewEvalService::State::Running);
		ImGui::BeginDisabled(running || repoRoot.empty());
		if (MotionButton(ICON_FA_PLAY "  Run review eval"))
			ChooseVia(uiCall, "review.eval", nlohmann::json::object(), [&] { ReviewEvalStart(repoRoot, ReviewSourceSetting()); });
		ImGui::EndDisabled();
		if (repoRoot.empty())
		{
			ImGui::SameLine();
			TextDisabledWrapped("Open the demo repository to run it.");
		}
		else if (running)
		{
			ImGui::SameLine();
			TextDisabledWrapped("%s", service.Message().c_str());
		}
		else if (state == ReviewEvalService::State::Problem)
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", service.Message().c_str());
		const ReviewRun run = service.Current();
		if (run.rows.empty())
		{
			TextDisabledWrapped("No run yet. The explain and rank step uses the local model only when the review source setting is local.");
			return;
		}
		if (ImGui::BeginTable("##reviewEvalTable", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingStretchProp))
		{
			ImGui::TableSetupColumn("Case", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(56.0f));
			ImGui::TableSetupColumn("Branch");
			ImGui::TableSetupColumn("Found", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(72.0f));
			ImGui::TableSetupColumn("Missed", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(72.0f));
			ImGui::TableSetupColumn("Invented", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(72.0f));
			ImGui::TableSetupColumn("Tokens", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(72.0f));
			ImGui::TableHeadersRow();
			char seconds[32] = {};
			for (const ReviewRow& row : run.rows)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.id.c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.branch.c_str());
				ImGui::TableNextColumn();
				ImGui::Text("%d of %d", row.found, row.expected);
				ImGui::TableNextColumn();
				ImGui::Text("%d", static_cast<int>(row.missed.size()));
				if (!row.missed.empty() && ImGui::IsItemHovered())
				{
					std::string list;
					for (const std::string& missed : row.missed)
						list += (list.empty() ? "" : "\n") + missed;
					ImGui::SetTooltip("%s", list.c_str());
				}
				ImGui::TableNextColumn();
				if (row.invented > 0)
					ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%d", row.invented);
				else
					ImGui::Text("0");
				ImGui::TableNextColumn();
				std::snprintf(seconds, sizeof(seconds), "%.2f s", row.seconds);
				ImGui::TextUnformatted(seconds);
				if (!row.stepTimes.empty() && ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", ReviewStepTimesText(row.stepTimes).c_str());   // where the seconds went, step by step
				ImGui::TableNextColumn();
				ImGui::Text("%d", row.tokens);
			}
			ImGui::EndTable();
		}
		for (const ReviewRow& row : run.rows)
			if (!row.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s: %s", row.id.c_str(), row.error.c_str());
		ImGui::Spacing();
		ImGui::TextUnformatted(run.Score().c_str());
		if (state == ReviewEvalService::State::Done)
			TextDisabledWrapped("%s", service.Comparison().c_str());
	}
}
