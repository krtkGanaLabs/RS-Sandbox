#include "GUI_RedSquirrelAdoViews.h"

#include <algorithm>

#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAdoDemo.h"
#include "RedSquirrelCoreSession.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		using namespace ado;

		Token StateTone(ReadyState state)
		{
			return state == ReadyState::Ok ? Token::Success : state == ReadyState::Blocked ? Token::Error : Token::Warning;
		}

		const char* StateIcon(ReadyState state)
		{
			return state == ReadyState::Ok ? ICON_FA_CIRCLE_CHECK : state == ReadyState::Blocked ? ICON_FA_CIRCLE_XMARK : ICON_FA_CLOCK;
		}

		Token ThreadTone(const std::string& status)
		{
			if (status == "active" || status == "pending")
				return Token::Warning;
			return (status == "fixed" || status == "closed" || status == "byDesign") ? Token::Success : Token::TextMuted;
		}

		Token VoteTone(int vote)
		{
			return vote >= 5 ? Token::Success : vote <= -10 ? Token::Error : vote < 0 ? Token::Warning : Token::TextMuted;
		}

		// ADO names files from the repository's root with a leading slash.
		std::string RelativePath(const std::string& adoPath)
		{
			return (adoPath.empty() || adoPath.front() != '/') ? adoPath : adoPath.substr(1);
		}

		std::string ColumnOf(const WorkItem& workItem)
		{
			return workItem.boardColumn.empty() ? workItem.state : workItem.boardColumn;
		}
	}

	void GUI_RedSquirrelAdoViews::UseDemo(bool on)
	{
		demo = on ? std::make_shared<const AdoSnapshot>(DemoSnapshot()) : nullptr;
		openedItem = 0;
	}

	const std::string& GUI_RedSquirrelAdoViews::DemoBranch() const
	{
		static const std::string branch = "story/1145-time-profile-improve-smartplanner-xml-export";
		return branch;
	}

	std::shared_ptr<const AdoSnapshot> GUI_RedSquirrelAdoViews::Current()
	{
		if (demo)
			return demo;
		AdoSync* sync = session.Ado();
		return sync != nullptr ? sync->Snapshot() : nullptr;
	}

	const std::vector<MarkdownBlock>& GUI_RedSquirrelAdoViews::Parsed(const std::string& markdown)
	{
		auto found = parsed.find(markdown);
		if (found == parsed.end())
		{
			if (parsed.size() > 64)
				parsed.clear();
			found = parsed.emplace(markdown, ParseMarkdown(markdown)).first;
		}
		return found->second;
	}

	bool GUI_RedSquirrelAdoViews::DrawHeader(const RedSquirrelTheme& theme, const AdoSnapshot& snapshot)
	{
		const std::int64_t now = NowSeconds();
		if (demo)
		{
			StatusChip(theme, ICON_FA_CIRCLE_INFO "  Demo · recorded APACE replies", Token::Info);
			ImGui::SameLine();
			if (ImGui::SmallButton("Leave the demo"))
				UseDemo(false);
			return true;
		}
		AdoSync* sync = session.Ado();
		if (sync == nullptr)
		{
			TextDisabledWrapped("This repository's remote is not on Azure DevOps, so there is nothing to sync.");
			if (ImGui::Button(ICON_FA_CIRCLE_INFO "  Try it with demo data"))
				UseDemo(true);
			return false;
		}
		const AdoSyncStatus status = sync->Status();
		const bool fresh = status.fetchedAt > 0 && now - status.fetchedAt < 900 && status.error.empty();
		const Token tone = status.mode == AdoSyncMode::Off ? Token::TextMuted : fresh ? Token::Success : Token::Warning;
		const std::string chip = std::string(status.syncing ? ICON_FA_SPINNER "  ADO · syncing" : "ADO · ") +
			(status.syncing ? "" : status.mode == AdoSyncMode::Off ? (session.AdoHeldOffline() ? "offline · copy from " : "off · copy from ") +
				AgeText(status.fetchedAt, now) : AgeText(status.fetchedAt, now));
		StatusChip(theme, chip.c_str(), tone);
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", status.error.empty() ? (status.signedInAs.empty() ? "Read only, with your Windows sign-in." : ("Read as " + status.signedInAs).c_str())
			                                             : ("Last pass stopped: " + status.error).c_str());
		ImGui::SameLine();
		// The person's choice; offline holds it off until connected, so the control waits greyed with the choice kept.
		int mode = static_cast<int>(session.ChosenAdoMode());
		const char* modes[] = { "Auto", "Manual", "No sync" };
		ImGui::BeginDisabled(session.AdoHeldOffline());
		if (SegmentedControl(theme, "##adoMode", modes, 3, &mode))
			session.SetAdoMode(static_cast<AdoSyncMode>(mode));
		ImGui::EndDisabled();
		if (session.AdoHeldOffline() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip("Offline: nothing leaves this PC, so Azure DevOps is not read. Your choice comes back once connected.");
		ImGui::SameLine();
		ImGui::BeginDisabled(status.mode == AdoSyncMode::Off || status.syncing || !status.canFetch);
		if (IconButton("##adoRefresh", ICON_FA_ROTATE, "Refresh from Azure DevOps now"))
			sync->RefreshNow();
		ImGui::EndDisabled();
		if (status.error.find("signed out") != std::string::npos && status.mode != AdoSyncMode::Off)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(ICON_FA_RIGHT_TO_BRACKET "  Sign in"))
				session.ShowAdoSignIn();
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(status.syncing);
		if (IconButton("##adoForget", ICON_FA_TRASH_CAN, "Sign out and forget the Azure DevOps copy on this PC"))
			session.SignOutOfAdo();
		ImGui::EndDisabled();

		if (!status.canFetch)
			Banner(theme, Token::Info, "Reader", "This RedSquirrel has no Azure DevOps reader built in yet (the WebView2 SDK goes in third_party/webview2). "
				"The last copy and the demo still work.");
		if (snapshot.fetchedAt == 0)
		{
			TextDisabledWrapped(status.mode == AdoSyncMode::Off ? "Sync is off and there is no copy yet." : "No copy yet: the first pass fills it.");
			if (ImGui::Button(ICON_FA_CIRCLE_INFO "  Try it with demo data"))
				UseDemo(true);
			return false;
		}
		return true;
	}

	void GUI_RedSquirrelAdoViews::DrawThread(const RedSquirrelTheme& theme, const Thread& thread)
	{
		ImGui::PushID(thread.id);
		if (BeginFlatCard(theme, "##thread"))
		{
			StatusChip(theme, thread.status.c_str(), ThreadTone(thread.status));
			if (!thread.filePath.empty())
			{
				ImGui::SameLine();
				const std::string where = RelativePath(thread.filePath) + (thread.line > 0 ? ":" + std::to_string(thread.line) : "");
				if (ImGui::SmallButton(where.c_str()) && openFile)
					openFile(RelativePath(thread.filePath), thread.line);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open it in the reader");
			}
			for (const ThreadComment& comment : thread.comments)
			{
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", comment.author.c_str());
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(comment.text.c_str());   // as written: people's words, never run or rendered as markup
				ImGui::PopTextWrapPos();
			}
		}
		EndFlatCard();
		ImGui::PopID();
	}

	void GUI_RedSquirrelAdoViews::DrawWorkItem(const RedSquirrelTheme& theme, const WorkItem& workItem, bool full)
	{
		ImGui::PushID(workItem.id);
		if (BeginFlatCard(theme, "##workItem"))
		{
			TextDisabledWrapped("%s %d · %s%s", workItem.type.c_str(), workItem.id, workItem.state.c_str(),
				workItem.assignedTo.empty() ? "" : (" · " + workItem.assignedTo).c_str());
			TitleText(theme, workItem.title.c_str());
			if (full)
			{
				const float width = ImGui::GetContentRegionAvail().x;
				if (!workItem.descriptionMarkdown.empty())
					DrawMarkdown(theme, Parsed(workItem.descriptionMarkdown), width, codeFont);
				if (!workItem.acceptanceMarkdown.empty())
				{
					SectionTitle(theme, "Acceptance");
					DrawMarkdown(theme, Parsed(workItem.acceptanceMarkdown), width, codeFont);
				}
			}
		}
		EndFlatCard();
		ImGui::PopID();
	}

	void GUI_RedSquirrelAdoViews::DrawMerge(const RedSquirrelTheme& theme, const std::string& branch)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!DrawHeader(theme, snapshot ? *snapshot : AdoSnapshot{}) || !snapshot)
			return;
		const std::string wanted = demo ? DemoBranch() : branch;
		const MergeView* view = snapshot->ForBranch(wanted);
		if (view == nullptr)
		{
			const auto completed = std::find_if(snapshot->completed.begin(), snapshot->completed.end(),
				[&wanted](const PullRequest& pullRequest) { return pullRequest.sourceBranch == wanted; });
			if (completed != snapshot->completed.end())
				TextDisabledWrapped("%s was completed as PR %d.", wanted.c_str(), completed->id);
			else
				TextDisabledWrapped("No active pull request from %s in the copy.", wanted.c_str());
			return;
		}
		const PullRequest& pullRequest = view->pullRequest;
		ImGui::Spacing();
		TitleText(theme, ("PR " + std::to_string(pullRequest.id) + " · " + pullRequest.title).c_str());
		TextDisabledWrapped("%s → %s · by %s%s%s", pullRequest.sourceBranch.c_str(), pullRequest.targetBranch.c_str(), pullRequest.createdBy.c_str(),
			pullRequest.draft ? " · draft" : "", pullRequest.autoCompleteBy.empty() ? "" : (" · auto-complete set by " + pullRequest.autoCompleteBy).c_str());

		// The checklist first: what still stands between this pull request and the merge.
		const ReadyState overall = Overall(view->readiness);
		if (BeginFlatCard(theme, "##readiness"))
		{
			TextColoredWrapped(ToVec4(theme.Get(StateTone(overall))), "%s  %s", StateIcon(overall),
				overall == ReadyState::Ok ? "Ready to merge" : overall == ReadyState::Blocked ? "Blocked" : "Waiting");
			for (const ReadinessItem& item : view->readiness)
			{
				ImGui::TextColored(ToVec4(theme.Get(StateTone(item.state))), "%s", StateIcon(item.state));
				ImGui::SameLine();
				ImGui::TextUnformatted(item.label.c_str());
				ImGui::SameLine();
				TextDisabledWrapped("%s", item.detail.c_str());
			}
			for (const Reviewer& reviewer : pullRequest.reviewers)
			{
				StatusChip(theme, (reviewer.name + " · " + VoteName(reviewer.vote) + (reviewer.required ? " · required" : "")).c_str(), VoteTone(reviewer.vote));
				ImGui::SameLine();
			}
			ImGui::NewLine();
		}
		EndFlatCard();

		// Threads on the left, the stories on the right; one column when the panel is narrow.
		const float room = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = room > theme.metrics.Scaled(760.0f);
		const float gap = theme.metrics.Scaled(12.0f);
		if (ImGui::BeginChild("##adoThreads", ImVec2(twoColumns ? (room - gap) * 0.55f : 0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			int open = 0;
			int resolved = 0;
			for (const Thread& thread : view->threads)
				if (!thread.system)
					++(thread.IsOpen() ? open : resolved);
			SectionTitle(theme, (ICON_FA_COMMENTS "  Comments · " + std::to_string(open) + " open, " + std::to_string(resolved) + " resolved").c_str());
			if (resolved > 0)
				Switch(theme, "##showResolved", &showResolved);
			if (resolved > 0)
			{
				ImGui::SameLine();
				TextDisabledWrapped("Show resolved");
			}
			for (const Thread& thread : view->threads)
				if (!thread.system && (thread.IsOpen() || showResolved))
					DrawThread(theme, thread);
			if (open + resolved == 0)
				TextDisabledWrapped("No comments from people yet.");
		}
		ImGui::EndChild();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		if (ImGui::BeginChild("##adoStories", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			SectionTitle(theme, ICON_FA_BOOK_OPEN "  Stories");
			for (const WorkItem& workItem : view->workItems)
				DrawWorkItem(theme, workItem, true);
			if (view->workItems.empty())
				TextDisabledWrapped("No work item is linked.");
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelAdoViews::DrawBoard(const RedSquirrelTheme& theme)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!DrawHeader(theme, snapshot ? *snapshot : AdoSnapshot{}) || !snapshot)
			return;
		if (openedItem != 0)
		{
			if (ImGui::SmallButton(ICON_FA_ARROW_LEFT "  Board"))
				openedItem = 0;
			else if (const WorkItem* workItem = snapshot->FindWorkItem(openedItem))
			{
				DrawWorkItem(theme, *workItem, true);
				for (const int pullRequestId : workItem->pullRequests)
				{
					const MergeView* view = snapshot->FindPullRequest(pullRequestId);
					const std::string label = ICON_FA_CODE_PULL_REQUEST "  PR " + std::to_string(pullRequestId) + (view ? " · open the merge view" : " · completed");
					ImGui::BeginDisabled(view == nullptr);
					if (ImGui::SmallButton(label.c_str()) && view != nullptr && openPullRequest)
						openPullRequest(view->pullRequest.sourceBranch);
					ImGui::EndDisabled();
				}
				return;
			}
		}

		Switch(theme, "##mine", &mineOnly);
		ImGui::SameLine();
		TextDisabledWrapped("Only mine%s · %s", snapshot->signedInAs.empty() ? "" : (" (" + snapshot->signedInAs + ")").c_str(), snapshot->team.c_str());
		if (!snapshot->boardError.empty())
			Banner(theme, Token::Warning, "Board", (snapshot->boardError + " · set ado_team in Settings").c_str());

		std::vector<std::string> columns = snapshot->boardColumns;
		for (const WorkItem& workItem : snapshot->workItems)
			if (std::find(columns.begin(), columns.end(), ColumnOf(workItem)) == columns.end())
				columns.push_back(ColumnOf(workItem));
		if (columns.empty())
		{
			TextDisabledWrapped("The board is empty.");
			return;
		}
		const float gap = theme.metrics.Scaled(10.0f);
		const float width = std::max(theme.metrics.Scaled(200.0f), (ImGui::GetContentRegionAvail().x - gap * static_cast<float>(columns.size() - 1)) /
			static_cast<float>(columns.size()));
		for (std::size_t index = 0; index < columns.size(); ++index)
		{
			if (index > 0)
				ImGui::SameLine(0.0f, gap);
			ImGui::PushID(static_cast<int>(index));
			if (ImGui::BeginChild("##column", ImVec2(width, 0.0f)))
			{
				int count = 0;
				for (const WorkItem& workItem : snapshot->workItems)
					if (ColumnOf(workItem) == columns[index] && (!mineOnly || workItem.assignedTo == snapshot->signedInAs))
						++count;
				SectionTitle(theme, (columns[index] + " · " + std::to_string(count)).c_str());
				for (const WorkItem& workItem : snapshot->workItems)
				{
					if (ColumnOf(workItem) != columns[index] || (mineOnly && workItem.assignedTo != snapshot->signedInAs))
						continue;
					ImGui::PushID(workItem.id);
					GridCard card{ workItem.title, std::to_string(workItem.id), workItem.type + (workItem.priority > 0 ? " · priority " + std::to_string(workItem.priority) : ""),
						workItem.assignedTo.empty() ? "unassigned" : workItem.assignedTo, workItem.assignedTo == snapshot->signedInAs ? Token::Accent : Token::Border, {} };
					for (const int pullRequestId : workItem.pullRequests)
						if (snapshot->FindPullRequest(pullRequestId) != nullptr)
							card.badge = "PR " + std::to_string(pullRequestId);
					if (CardGrid(theme, "##card", { card }, width - theme.metrics.Scaled(8.0f)) == 0)
						openedItem = workItem.id;
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::PopID();
		}
	}
}
