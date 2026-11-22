#include "GUI_RedSquirrelAdoViews.h"

#include "RedSquirrelStoryCheck.h"

#include <algorithm>

#include "GUI_RedSquirrelAdoWidgets.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#ifdef REDSQUIRREL_DEMO_DATA
#include "RedSquirrelAdoDemo.h"
#endif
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
#ifdef REDSQUIRREL_DEMO_DATA
		demo = on ? std::make_shared<const AdoSnapshot>(DemoSnapshot()) : nullptr;
#else
		(void)on;
		demo = nullptr;   // a build without the demo data: the views show the person's own copy or their empty states
#endif
		openedItem = 0;
	}

	const std::string& GUI_RedSquirrelAdoViews::DemoBranch() const
	{
#ifdef REDSQUIRREL_DEMO_DATA
		static const std::string branch = "story/1145-motion-profile-xml-export";
#else
		static const std::string branch;
#endif
		return branch;
	}

	std::shared_ptr<const AdoSnapshot> GUI_RedSquirrelAdoViews::Current()
	{
		if (demo)
			return demo;
		AdoSync* sync = session.Ado();
		return sync != nullptr ? sync->Snapshot() : nullptr;
	}

	GUI_RedSquirrelAdoViews::Source GUI_RedSquirrelAdoViews::PullRequestSource(std::int64_t* fetchedAt, std::string* error)
	{
		if (demo)
			return Source::Demo;
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!snapshot || snapshot->fetchedAt == 0)
			return Source::None;
		if (fetchedAt != nullptr)
			*fetchedAt = snapshot->fetchedAt;
		if (error != nullptr)
			*error = snapshot->error;
		return Source::Sync;
	}

	std::vector<SessionSeed> GUI_RedSquirrelAdoViews::SessionSeeds()
	{
		std::vector<SessionSeed> seeds;
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!snapshot)
			return seeds;
		const std::string& me = snapshot->signedInAs;
		for (const MergeView& view : snapshot->pullRequests)
		{
			const PullRequest& pullRequest = view.pullRequest;
			if (pullRequest.status != "active" && !pullRequest.status.empty())
				continue;
			SessionSeed seed{ pullRequest.id, pullRequest.title, pullRequest.sourceBranch, !me.empty() && pullRequest.createdBy == me, false };
			for (const Reviewer& reviewer : pullRequest.reviewers)
				seed.reviewer = seed.reviewer || (!me.empty() && reviewer.name == me);
			seeds.push_back(seed);
		}
		return seeds;
	}

	void GUI_RedSquirrelAdoViews::DrawPullRequestLanes(const RedSquirrelTheme& theme, const std::string& selectedBranch,
		const std::function<void(const std::string& branch)>& pick)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!snapshot || (snapshot->pullRequests.empty() && snapshot->completed.empty()))
			return;
		const std::string& me = snapshot->signedInAs;
		// One pull request as a row: its state in the tone, "!1174  title", who and where, and the votes at the right.
		const auto row = [&](const PullRequest& pullRequest, bool done)
		{
			int approved = 0;
			int waiting = 0;
			int rejected = 0;
			bool mine = false;
			int myVote = 0;
			for (const Reviewer& reviewer : pullRequest.reviewers)
			{
				approved += reviewer.vote >= 5 ? 1 : 0;
				waiting += (reviewer.vote < 0 && reviewer.vote > -10) || (reviewer.vote == 0 && reviewer.required) ? 1 : 0;
				rejected += reviewer.vote <= -10 ? 1 : 0;
				if (!me.empty() && reviewer.name == me)
				{
					mine = true;
					myVote = reviewer.vote;
				}
			}
			Token tone = Token::Info;
			const char* icon = ICON_FA_CODE_PULL_REQUEST;
			std::string right;
			Token rightTone = Token::TextMuted;
			if (done)
			{
				tone = Token::Success;
				icon = ICON_FA_CIRCLE_CHECK;
				right = "completed";
			}
			else if (pullRequest.draft)
			{
				tone = Token::TextMuted;
				icon = ICON_FA_PEN_TO_SQUARE;
				right = "draft";
			}
			else if (pullRequest.mergeStatus == "conflicts" || rejected > 0)
			{
				tone = Token::Error;
				icon = ICON_FA_TRIANGLE_EXCLAMATION;
				right = rejected > 0 ? "rejected" : "conflicts";
				rightTone = Token::Error;
			}
			else if (waiting > 0 || approved == 0)
			{
				tone = Token::Warning;
				right = mine && myVote == 0 ? "you review" : std::to_string(approved) + " of " + std::to_string(pullRequest.reviewers.size()) + " approved";
				rightTone = mine && myVote == 0 ? Token::Accent : Token::Warning;
			}
			else
			{
				tone = Token::Success;
				right = "approved";
				rightTone = Token::Success;
			}
			const std::string name = "!" + std::to_string(pullRequest.id) + "  " + pullRequest.title;
			const std::string detail = pullRequest.createdBy + " · " + pullRequest.sourceBranch + " → " + pullRequest.targetBranch;
			if (DrawNodeRow(theme, tone, icon, nullptr, name, detail, right, rightTone, pullRequest.sourceBranch == selectedBranch, true) && pick)
				pick(pullRequest.sourceBranch);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		};
		const auto group = [&](const char* title, const std::vector<const PullRequest*>& members, bool done)
		{
			if (members.empty())
				return;
			ImGui::Spacing();
			ImGui::TextDisabled("%s · %zu", title, members.size());
			for (const PullRequest* pullRequest : members)
			{
				ImGui::PushID(pullRequest->id);
				row(*pullRequest, done);
				ImGui::PopID();
			}
		};
		std::vector<const PullRequest*> yours;
		std::vector<const PullRequest*> team;
		std::vector<const PullRequest*> completed;
		for (const MergeView& view : snapshot->pullRequests)
			(!me.empty() && view.pullRequest.createdBy == me ? yours : team).push_back(&view.pullRequest);
		for (const PullRequest& pullRequest : snapshot->completed)
			if (me.empty() || pullRequest.createdBy == me ||
				std::any_of(pullRequest.reviewers.begin(), pullRequest.reviewers.end(), [&me](const Reviewer& reviewer) { return reviewer.name == me; }))
				completed.push_back(&pullRequest);
		// The ones that wait for you first in Team: you are named as reviewer and have not voted.
		std::stable_sort(team.begin(), team.end(), [&me](const PullRequest* left, const PullRequest* right)
		{
			const auto waitsForMe = [&me](const PullRequest* pullRequest)
			{
				return std::any_of(pullRequest->reviewers.begin(), pullRequest->reviewers.end(),
					[&me](const Reviewer& reviewer) { return (reviewer.name == me && reviewer.vote == 0); });
			};
			return (waitsForMe(left) && !waitsForMe(right));
		});
		if (BeginSectionCard(theme, "##prLanes", "Pull requests",
			{ HeaderChip{ demo ? std::string("recorded demo") : AgeText(snapshot->fetchedAt, NowSeconds()), demo ? ChipState::Info : ChipState::Ok } }))
		{
			TextDisabledWrapped("%s", me.empty() ? "Azure DevOps" : ("as " + me).c_str());
			group("Yours", yours, false);
			group("Team", team, false);
			group("Completed lately", completed, true);
			if (yours.empty() && team.empty())
				EmptyState(theme, ICON_FA_CODE_PULL_REQUEST, "No active pull requests. Check the ADO chip above, or click Refresh.");
		}
		EndSectionCard();
	}

	std::string GUI_RedSquirrelAdoViews::StoryLabel(const std::string& branch, std::size_t maxTitle)
	{
		int story = StoryFromBranch(branch);
		std::string title;
		if (const std::shared_ptr<const AdoSnapshot> snapshot = Current())
		{
			if (const MergeView* view = snapshot->ForBranch(branch); view != nullptr && story == 0 && !view->workItems.empty())
				story = view->workItems.front().id;
			if (const WorkItem* workItem = story != 0 ? snapshot->FindWorkItem(story) : nullptr)
				title = workItem->title;
		}
		return (StoryChipText(story, title, maxTitle));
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
			StatusChip(theme, ICON_FA_CIRCLE_INFO "  Demo · recorded replies", Token::Info);
			ImGui::SameLine();
			PillStyle leave = TintedPill(theme, Token::TextSecondary, 0.06f);
			leave.outline = true;
			leave.surface = Token::Surface1;
			if (DrawPill(theme, ICON_FA_RIGHT_FROM_BRACKET "  Leave the demo", leave))
				UseDemo(false);
			ImGui::Spacing();
			return true;
		}
		AdoSync* sync = session.Ado();
		if (sync == nullptr && session.AdoOpening())
		{
			TextDisabledWrapped(ICON_FA_SPINNER "  Opening Azure DevOps...");
			return false;
		}
		if (sync == nullptr)
		{
			TextDisabledWrapped("This repository's remote is not on Azure DevOps, so there is nothing to sync.");
			if (DemoAvailable() && MotionButton(ICON_FA_CIRCLE_INFO "  Try it with demo data"))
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
		// Refresh reads once on the click, also with the sync off or held offline: the person asked for this one read.
		ImGui::BeginDisabled(status.syncing || !status.canFetch);
		const char* refreshTip = status.mode != AdoSyncMode::Off ? "Refresh from Azure DevOps now"
			: session.AdoHeldOffline() ? "Offline: one read of Azure DevOps on this click; the sync stays off"
			: "One read of Azure DevOps now; the sync stays off";
		if (IconButton("##adoRefresh", ICON_FA_ROTATE, refreshTip))
		{
			if (status.mode == AdoSyncMode::Off)
				session.RefreshAdoOnce();
			else
				sync->RefreshNow();
		}
		ImGui::EndDisabled();
		if (!status.error.empty() && status.mode != AdoSyncMode::Off)
		{
			ImGui::SameLine();
			if (ImGui::SmallButton(ICON_FA_RIGHT_TO_BRACKET "  Sign in"))
				session.ShowAdoSignIn();
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Sign in again with your Windows account; the last read stopped.");
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(status.syncing);
		if (IconButton("##adoForget", ICON_FA_TRASH_CAN, "Sign out and forget the Azure DevOps copy on this PC"))
			session.SignOutOfAdo();
		ImGui::EndDisabled();

		if (!status.canFetch)
			Banner(theme, Token::Info, "Reader", "Azure DevOps reader is not in this build. "
				"The last copy still works.");
		if (snapshot.fetchedAt == 0)
		{
			TextDisabledWrapped(status.mode == AdoSyncMode::Off ? "Sync is off and there is no copy yet." : "No copy yet: the first pass fills it.");
			if (DemoAvailable() && MotionButton(ICON_FA_CIRCLE_INFO "  Try it with demo data"))
				UseDemo(true);
			return false;
		}
		return true;
	}

	std::map<std::pair<std::string, int>, std::vector<ThreadMarker>> GUI_RedSquirrelAdoViews::Markers(const std::string& branch)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!snapshot)
			return {};
		const MergeView* view = snapshot->ForBranch(demo ? DemoBranch() : branch);
		return (view != nullptr ? ThreadMarkers(*view) : std::map<std::pair<std::string, int>, std::vector<ThreadMarker>>{});
	}

	void GUI_RedSquirrelAdoViews::FocusThread(int threadId)
	{
		focusedThread = threadId;
		scrollToFocus = true;
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (!snapshot)
			return;
		// A resolved thread is listed only with "show resolved": open it so the jump lands.
		for (const MergeView& view : snapshot->pullRequests)
			for (const Thread& thread : view.threads)
				if (thread.id == threadId && !thread.IsOpen())
					showResolved = true;
	}

	void GUI_RedSquirrelAdoViews::DrawStory(const RedSquirrelTheme& theme, const AdoSnapshot& snapshot, const WorkItem& workItem)
	{
		if (SecondaryButton(theme, ICON_FA_ARROW_LEFT "  Board##backToBoard"))
		{
			openedItem = 0;
			return;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		PageHeader(theme, ICON_FA_LIST_CHECK, workItem.title.c_str(), (workItem.type + " " + std::to_string(workItem.id)).c_str());
		// The state, who has it, priority and iteration: one row on the control's middle.
		DrawNodePill(theme, workItem.state + "##state", workItem.state == "Closed" || workItem.state == "Done" ? Token::Success : Token::Info);
		ImGui::SameLine(0.0f, theme.metrics.Space(3));
		DrawAvatar(theme, workItem.assignedTo.empty() ? "Unassigned" : workItem.assignedTo, ImGui::GetFrameHeight());
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s%s%s", workItem.assignedTo.empty() ? "Unassigned" : workItem.assignedTo.c_str(),
			workItem.priority > 0 ? ("  ·  priority " + std::to_string(workItem.priority)).c_str() : "",
			workItem.iterationPath.empty() ? "" : ("  ·  " + workItem.iterationPath).c_str());
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));

		const StoryLinks links = LinksOf(snapshot, workItem);
		const float room = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = room > theme.metrics.Scaled(760.0f);
		const float gap = theme.metrics.Scaled(12.0f);
		const float mainWidth = twoColumns ? (room - gap) * 0.64f : room;
		if (ImGui::BeginChild("##storyMain", ImVec2(mainWidth, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			if (BeginSectionCard(theme, "##description", "Description"))
			{
				if (workItem.descriptionMarkdown.empty())
					TextDisabledWrapped("No description.");
				else
					DrawMarkdown(theme, Parsed(workItem.descriptionMarkdown), ImGui::GetContentRegionAvail().x, codeFont);
			}
			EndSectionCard();
			if (BeginSectionCard(theme, "##acceptance", "Acceptance criteria"))
			{
				if (workItem.acceptanceMarkdown.empty())
					TextDisabledWrapped("None written.");
				else
					DrawMarkdown(theme, Parsed(workItem.acceptanceMarkdown), ImGui::GetContentRegionAvail().x, codeFont);
			}
			EndSectionCard();
		}
		ImGui::EndChild();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		if (ImGui::BeginChild("##storySide", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			if (BeginSectionCard(theme, "##links", "Development"))
			{
				for (const int pullRequestId : links.activePullRequests)
				{
					const MergeView* view = snapshot.FindPullRequest(pullRequestId);
					ImGui::PushID(pullRequestId);
					if (DrawNodePill(theme, ICON_FA_CODE_PULL_REQUEST "  Pull request !" + std::to_string(pullRequestId) + "##pr", Token::Accent) && openPullRequest)
					{
						openedItem = 0;   // leave the story page, or it stays in front of the Merge page
						openPullRequest(view->pullRequest.sourceBranch);
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("Open its merge page");
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextUnformatted(view->pullRequest.title.c_str());
					ImGui::PopTextWrapPos();
					const std::string target = ICON_FA_CODE_BRANCH "  " + view->pullRequest.targetBranch + "##target";
					const float arrow = ImGui::CalcTextSize(ICON_FA_ARROW_RIGHT).x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
					DrawNodePill(theme, ICON_FA_CODE_BRANCH "  " + view->pullRequest.sourceBranch + "##source", Token::SynFunction,
						ImGui::GetContentRegionAvail().x - NodePillWidth(theme, target) - arrow);
					ImGui::SameLine();
					ImGui::AlignTextToFramePadding();
					ImGui::TextDisabled(ICON_FA_ARROW_RIGHT);
					ImGui::SameLine();
					DrawNodePill(theme, target, Token::SynFunction);
					ImGui::PopID();
				}
				for (const int pullRequestId : links.completedPullRequests)
					TextDisabledWrapped(ICON_FA_CODE_MERGE "  !%d · completed", pullRequestId);
				if (links.activePullRequests.empty() && links.completedPullRequests.empty())
					TextDisabledWrapped("No pull request is linked.");
			}
			EndSectionCard();
			if (BeginSectionCard(theme, "##parent", "Parent"))
			{
				if (links.parent != nullptr)
				{
					if (DrawWorkItemCard(theme, *links.parent, ImGui::GetContentRegionAvail().x))
						openedItem = links.parent->id;
				}
				else if (workItem.parent != 0)
					TextDisabledWrapped("%d (not in the copy)", workItem.parent);
				else
					TextDisabledWrapped("None.");
			}
			EndSectionCard();
		}
		ImGui::EndChild();
	}

	int GUI_RedSquirrelAdoViews::PullRequestIdFor(const std::string& branch)
	{
		if (demo)
			return 0;   // the recorded pull requests are not in the database the command reads
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		const MergeView* view = snapshot ? snapshot->ForBranch(branch) : nullptr;
		return (view != nullptr ? view->pullRequest.id : 0);
	}

	PrData GUI_RedSquirrelAdoViews::PrDataFor(const std::string& branch)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		const MergeView* view = snapshot ? snapshot->ForBranch(branch) : nullptr;
		return (view != nullptr ? PrDataFromMergeView(*view) : PrData{});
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
		if (openedItem != 0)
		{
			if (const WorkItem* workItem = snapshot->FindWorkItem(openedItem))
			{
				DrawStory(theme, *snapshot, *workItem);
				return;
			}
			openedItem = 0;
		}
		const PullRequest& pullRequest = view->pullRequest;
		ImGui::Spacing();
		DrawPullRequestHeader(theme, pullRequest, Overall(view->readiness));
		ImGui::Spacing();

		// ADO's layout: the conversation on the left, the side bar (reviewers, checks, work items) on the right.
		const float room = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = room > theme.metrics.Scaled(760.0f);
		const float gap = theme.metrics.Scaled(12.0f);
		if (ImGui::BeginChild("##adoConversation", ImVec2(twoColumns ? (room - gap) * 0.62f : 0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			if (!pullRequest.description.empty() && BeginSectionCard(theme, "##prDescription", "Description"))
				DrawMarkdown(theme, Parsed(pullRequest.description), ImGui::GetContentRegionAvail().x, codeFont);
			if (!pullRequest.description.empty())
				EndSectionCard();
			if (storyCheck)
			{   // the branch against its story, before the conversation: what is still missing is the first question at merge
				StoryCheckLinks links{ openSymbol, [this](const std::string& relPath) { if (openFile) openFile(relPath, 1); } };
				const Json* check = storyCheck(branch);
				storyCheckTop = ImGui::GetCursorScreenPos().y;
				const std::function<void()> draft = draftPullRequest ? std::function<void()>([this, branch]() { draftPullRequest(branch); }) : nullptr;
				DrawStoryCheckCard(theme, check != nullptr ? *check : Json(), links, draft);
			}
			int open = 0;
			int resolved = 0;
			for (const Thread& thread : view->threads)
				if (!thread.system)
					++(thread.IsOpen() ? open : resolved);
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
			ImGui::AlignTextToFramePadding();   // the title and the switch on one line
			ImGui::Text(ICON_FA_COMMENTS "  Comments · %d active, %d resolved", open, resolved);
			if (resolved > 0)
			{
				// The switch and its words at the right of the title, on the title's line.
				const float switchWidth = ImGui::GetFrameHeight() * 1.65f;
				ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize("Show resolved").x - switchWidth - ImGui::GetStyle().ItemSpacing.x);
				Switch(theme, "##showResolved", &showResolved);
				ImGui::SameLine();
				ImGui::AlignTextToFramePadding();
				ImGui::TextDisabled("Show resolved");
			}
			ThreadActions actions{ openFile, showInDiff };
			for (const Thread* thread : VisibleThreads(*view, showResolved))
			{
				DrawThreadCard(theme, *thread, thread->id == focusedThread, actions);
				if (thread->id == focusedThread && scrollToFocus)
				{
					ImGui::SetScrollHereY(0.3f);
					scrollToFocus = false;
				}
			}
			if (open + resolved == 0)
				TextDisabledWrapped("No comments from people yet.");
		}
		ImGui::EndChild();
		if (twoColumns)
			ImGui::SameLine(0.0f, gap);
		if (ImGui::BeginChild("##adoSide", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			if (BeginSectionCard(theme, "##reviewers", "Reviewers"))
			{
				DrawReviewers(theme, pullRequest);
			}
			EndSectionCard();
			if (BeginSectionCard(theme, "##policies", "Checks"))
			{
				for (const ReadinessItem& item : view->readiness)
					if (std::none_of(view->policies.begin(), view->policies.end(), [&item](const Policy& policy) { return policy.name == item.label; }))
						DrawReadinessRow(theme, item.state, item.label, item.detail);   // the policies get their own rows below
				for (const Policy& policy : view->policies)
					DrawPolicyRow(theme, policy);
				if (view->policies.empty())
					TextDisabledWrapped("No branch policies.");
			}
			EndSectionCard();
			if (BeginSectionCard(theme, "##workItems", "Work items"))
			{
				for (const WorkItem& workItem : view->workItems)
					if (DrawWorkItemCard(theme, workItem, ImGui::GetContentRegionAvail().x))
						openedItem = workItem.id;
				if (view->workItems.empty())
					TextDisabledWrapped("No work item is linked.");
			}
			EndSectionCard();
		}
		ImGui::EndChild();
		if (scrollToStoryCheck && storyCheckTop > 0.0f)
		{   // the page scrolls, not the column: bring the card to the top of the window
			ImGui::SetScrollY(ImGui::GetScrollY() + storyCheckTop - ImGui::GetWindowPos().y - ImGui::GetStyle().WindowPadding.y);
			scrollToStoryCheck = false;
		}
	}

	void GUI_RedSquirrelAdoViews::DrawBoard(const RedSquirrelTheme& theme)
	{
		const std::shared_ptr<const AdoSnapshot> snapshot = Current();
		if (openedItem == 0)
			PageHeader(theme, ICON_FA_TABLE_LIST, "Board", "The team's stories by column, with the pull request each one has. Stories tagged ToDescribe, ToReview or ToDiscuss are on hold.");
		if (!DrawHeader(theme, snapshot ? *snapshot : AdoSnapshot{}) || !snapshot)
			return;
		if (openedItem != 0)
		{
			if (const WorkItem* workItem = snapshot->FindWorkItem(openedItem))
			{
				DrawStory(theme, *snapshot, *workItem);
				return;
			}
			openedItem = 0;
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
		Switch(theme, "##mine", &mineOnly);
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		TextDisabledWrapped("Only mine%s · %s", snapshot->signedInAs.empty() ? "" : (" (" + snapshot->signedInAs + ")").c_str(), snapshot->team.c_str());
		if (!snapshot->boardError.empty())
			Banner(theme, Token::Warning, "Board", (snapshot->boardError + " · set ado_team in Settings").c_str());

		const std::vector<BoardColumn> columns = BoardColumns(*snapshot, mineOnly);
		if (columns.empty())
		{
			EmptyState(theme, ICON_FA_TABLE_LIST, "The board is empty.");
			return;
		}
		// Columns side by side, as wide as the panel allows; below 180 px each they wrap to a new row (no sideways scrolling).
		const float gap = theme.metrics.Scaled(10.0f);
		const float available = ImGui::GetContentRegionAvail().x;
		const float minWidth = theme.metrics.Scaled(180.0f);
		const int perRow = (std::max)(1, (std::min)(static_cast<int>(columns.size()), static_cast<int>((available + gap) / (minWidth + gap))));
		const float width = (available - gap * static_cast<float>(perRow - 1)) / static_cast<float>(perRow);
		for (std::size_t index = 0; index < columns.size(); ++index)
		{
			if (index % static_cast<std::size_t>(perRow) != 0)
				ImGui::SameLine(0.0f, gap);
			ImGui::PushID(static_cast<int>(index));
			ImGui::BeginGroup();
			DrawColumnHead(theme, columns[index].name, columns[index].items.size(), width);
			for (const WorkItem* workItem : columns[index].items)
			{
				const StoryLinks links = LinksOf(*snapshot, *workItem);
				const int activePullRequest = links.activePullRequests.empty() ? 0 : links.activePullRequests.front();
				if (DrawWorkItemCard(theme, *workItem, width, activePullRequest, !snapshot->signedInAs.empty() && workItem->assignedTo == snapshot->signedInAs))
					openedItem = workItem->id;
			}
			if (columns[index].items.empty())
				TextDisabledWrapped("Nothing here.");
			ImGui::EndGroup();
			ImGui::PopID();
		}
	}
}
