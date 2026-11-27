#include "GUI_RedSquirrelReviewPanel.h"
#include "GUI_RedSquirrelJobs.h"
#include "GUI_RedSquirrelAgentBranch.h"
#include "GUI_RedSquirrelAgentCard.h"
#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelAgentSend.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <set>
#include <fstream>
#include <sstream>

#include "GUI_RedSquirrelChangeSetCards.h"
#include "GUI_RedSquirrelCodeOverlays.h"
#include "GUI_RedSquirrelMarkdown.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "RedSquirrelReviewBrief.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelWidgets.h"
#include "GUI_RedSquirrelIcons.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelGuideMe.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelGreyed.h"
#ifdef REDSQUIRREL_DEMO_DATA
#include "RedSquirrelAdoDemo.h"
#endif
#include "RedSquirrelFocus.h"
#include "RedSquirrelFocusHub.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelStoryCheck.h"
#include "RedSquirrelStoryCommands.h"
#include "RedSquirrelWorkState.h"
#include "RedSquirrelSlowScope.h"
#include "imgui.h"
#include "imgui_internal.h"   // BringWindowToDisplayFront: the connected overlay stays over the chat

namespace redsquirrel
{
	// The array under a key, by reference: value("x", Json::array()) deep-copies the whole array every call, per frame.
	static const Json& ArrayOf(const Json& object, const char* key)
	{
		static const Json none = Json::array();
		return (object.contains(key) && object.at(key).is_array() ? object.at(key) : none);
	}

	// A small icon in a tone drawn as its own text; the paragraph that follows stays on its line.
	static void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
	{
		ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
		ImGui::TextUnformatted(icon);
		ImGui::PopStyleColor();
		ImGui::SameLine(0.0f, theme.metrics.Space(2));
	}

	namespace
	{
		std::string Now()
		{
			const std::time_t now = std::time(nullptr);
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &now);
#else
			localtime_r(&now, &parts);
#endif
			char text[16];
			std::strftime(text, sizeof(text), "%H:%M", &parts);
			return text;
		}

		std::string ExpandTabs(const std::string& line)
		{
			std::string expanded;
			for (const char ch : line)
			{
				if (ch == '\t')
					expanded.append(4 - expanded.size() % 4, ' ');
				else if (ch != '\r')
					expanded += ch;
			}
			return expanded;
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			std::istringstream stream(text);
			for (std::string line; std::getline(stream, line);)
				lines.push_back(line);
			return lines;
		}

		void PushCodeFont(ImFont* font)
		{
			if (font == nullptr)
				return;
#if IMGUI_VERSION_NUM >= 19200
			ImGui::PushFont(font, 0.0f);
#else
			ImGui::PushFont(font);
#endif
		}

		// The hunks of a file's diff that overlap lines first..last of the new file.
		std::string HunksFor(const std::string& patch, int first, int last)
		{
			std::string kept;
			bool keep = false;
			for (const std::string& line : Lines(patch))
			{
				if (line.rfind("@@", 0) == 0)
				{
					const std::size_t plus = line.find('+');
					int start = plus == std::string::npos ? 0 : std::atoi(line.c_str() + plus + 1);
					const std::size_t comma = line.find(',', plus);
					const std::size_t space = line.find(' ', plus);
					int count = comma != std::string::npos && comma < space ? std::atoi(line.c_str() + comma + 1) : 1;
					keep = start <= last && start + (std::max)(count, 1) - 1 >= first;
				}
				else if (line.rfind("diff --git", 0) == 0 || line.rfind("index ", 0) == 0 || line.rfind("---", 0) == 0 || line.rfind("+++", 0) == 0)
					continue;
				if (keep)
					kept += line + "\n";
			}
			return kept;
		}
	}

	GUI_RedSquirrelReviewPanel::GUI_RedSquirrelReviewPanel(RedSquirrelBridge& bridgeToUse) : bridge(bridgeToUse), adoViews(bridgeToUse.Session())
	{
		adoViews.SetOpenPullRequest([this](const std::string& branch)
		{
			adoPage = AdoPage::Merge;
			adoBranch = branch;
		});
		adoViews.SetShowInDiff([this](const std::string& relPath, int line)
		{
			view = 1;   // the Diff tab
			adoPage = AdoPage::None;
			diffJump = { relPath, line, ImGui::GetTime() };
		});
		adoViews.SetStoryCheck([this](const std::string& branch) { return StoryCheckFor(branch); });
		prChecks.SetPullRequestData([this](const std::string& branch) { return adoViews.PrDataFor(branch); });   // PR hygiene and the checklist
		adoViews.SetDraftPullRequest([this](const std::string& branch) { DraftPullRequest(branch); });
		adoViews.SetOpenSymbol([this](const std::string& name)
		{
			if (openName)
				openName(name);
		});
		SetBranchStoryNamer([this](const std::string& branch) { return adoViews.StoryLabel(branch); });
	}

	const Json* GUI_RedSquirrelReviewPanel::StoryCheckFor(const std::string& branch)
	{
		if (const auto found = storyChecks.find(branch); found != storyChecks.end())
			return &found->second;
		if (storyAsked.insert(branch).second)
			bridge.RunCommand("story_check", { { "branch", branch } }, "story:" + branch);
		return nullptr;
	}

	void GUI_RedSquirrelReviewPanel::DraftPullRequest(const std::string& branch)
	{
		if (branch == adoViews.DemoBranch() && demoDraft.is_object())
			prDraft.Open(demoDraft);
		else
			bridge.RunCommand("pr_draft", { { "branch", branch } }, "prdraft:" + branch);
	}

#ifdef REDSQUIRREL_DEMO_DATA
	namespace
	{
		// The tour's branch is not in git: its change is written here, then checked against the demo story by the
		// same code the commands run, so the card and the draft on screen are what a real branch gets.
		ChangeSet DemoChangeSet()
		{
			ChangeSet changeSet;
			changeSet.base = "master";
			auto add = [&changeSet](const char* qualified, const char* name, const char* kind, SymbolChange change, const char* file, int line)
			{
				ChangedSymbol symbol;
				symbol.qualifiedName = qualified;
				symbol.name = name;
				symbol.kind = kind;
				symbol.change = change;
				symbol.relPath = file;
				symbol.headLine = line;
				changeSet.symbols.push_back(symbol);
			};
			add("PlannerXmlExport::WriteLimits", "WriteLimits", "method", SymbolChange::BodyChanged, "Planner/PlannerXmlExport.cpp", 212);
			add("PlannerXmlExport::AxisLimit", "AxisLimit", "method", SymbolChange::Added, "Planner/PlannerXmlExport.cpp", 248);
			changeSet.files = { "Planner/PlannerXmlExport.cpp", "Planner/PlannerXmlExport.h" };
			return changeSet;
		}
	}

#endif

	void GUI_RedSquirrelReviewPanel::ShowAdoDemo(bool board, int story)
	{
#ifndef REDSQUIRREL_DEMO_DATA
		// A build without the demo data: nothing recorded to show; the PR place keeps its empty states.
		(void)board;
		(void)story;
		return;
#else
		adoViews.UseDemo(true);
		adoPage = board ? AdoPage::Board : AdoPage::Merge;
		adoBranch = adoViews.DemoBranch();
		if (story != 0)
			adoViews.OpenStory(story);
		const ado::AdoSnapshot snapshot = ado::DemoSnapshot();
		const ado::WorkItem* demoStory = snapshot.FindWorkItem(StoryFromBranch(adoBranch));
		const ChangeSet changeSet = DemoChangeSet();
		const auto known = [](const std::string& name) { return name == "PlannerXmlExport" || name == "MotionProfile" || name == "WriteLimits"; };
		if (demoStory != nullptr)
		{
			const StoryCheck check = CheckStory(*demoStory, changeSet, known);
			storyChecks[adoBranch] = StoryCheckData(check, adoBranch, "master");
			demoDraft = PullRequestDraftData(adoBranch, demoStory, "linked by pull request 1174", changeSet, &check);
		}
#endif
	}

	void GUI_RedSquirrelReviewPanel::EndAdoDemo()
	{
		adoViews.UseDemo(false);
		adoPage = AdoPage::None;
	}

	void GUI_RedSquirrelReviewPanel::SetRepository(const std::string& repo)
	{
		if (repo == repoId)
			return;
		repoId = repo;
		prChecks.SetRepositoryId(repo);   // the review checklist is kept per repository
		reviews.clear();
		shown.clear();
		building.clear();
		lastBranch.clear();
		agentPages.clear();
		pageHistory.clear();
		openMine.clear();
		reviewOpen = false;
		mineAutoOpened = false;
		mineListShownSince = {};
		ownCommits.reset();
	}

	void GUI_RedSquirrelReviewPanel::SetRepositoryRoot(const std::filesystem::path& folder)
	{
		repoRootFolder = folder;
		AgentBranchSetRepository(folder);   // the agent jobs of this repository (cheap when it is the same folder)
		prChecks.SetRoot(folder);
		mineStudio.SetRoot(folder);
		reviewStudio.SetRoot(folder);
		// The focus needs the repository the app is on (it is also opened by "Open a repository"; a restored one only comes here).
		if (!folder.empty() && focusRootRequested != folder && RedSquirrelFocusHub::Instance().Snapshot().repoRoot != folder)
			RedSquirrelFocusHub::Instance().OpenRepository(folder);
		focusRootRequested = folder;
	}

	void GUI_RedSquirrelReviewPanel::OpenMine(const std::string& branch, int pullRequest)
	{
		if (branch.empty())
			return;
		pageHistory.push_back(CurrentPage());
		RedSquirrelFocusHub::Instance().Open(pullRequest > 0 ? "pr:" + std::to_string(pullRequest) : "branch:" + branch);
		openDiffFile.clear();
		const bool wasOpen = reviewOpen;
		Review(branch);   // builds the packet for the page; the Reviews tab keeps its own list or page
		reviewOpen = wasOpen;
		openMine = branch;
		myPrPage = 0;
	}

	void GUI_RedSquirrelReviewPanel::OpenReview(const std::string& branch)
	{
		if (branch.empty())
			return;
		pageHistory.push_back(CurrentPage());
		RedSquirrelFocusHub::Instance().Open("branch:" + branch);
		Review(branch);   // sets shown and reviewOpen
		adoPage = AdoPage::None;
		view = 0;
	}

	void GUI_RedSquirrelReviewPanel::GoBack()
	{
		if (pageHistory.empty())
			return;
		const PageState previous = pageHistory.back();
		pageHistory.pop_back();
		prView = previous.view;
		myPrPage = previous.myPage;
		openMine = previous.mine;
		reviewOpen = previous.reviewOpen;
		shown = previous.shown;
		view = previous.reviewView;
		adoPage = AdoPage::None;
	}

	GUI_RedSquirrelReviewPanel::Marks GUI_RedSquirrelReviewPanel::CurrentMarks() const
	{
		return MarksFor(shown);
	}

	GUI_RedSquirrelReviewPanel::Marks GUI_RedSquirrelReviewPanel::MarksFor(const std::string& branch) const
	{
		Marks marks;
		const auto found = reviews.find(branch);
		if (found == reviews.end())
			return marks;
		marks.branch = branch;
		if (found->second.report.contains("files"))
			for (const Json& file : found->second.report.at("files"))
			{
				marks.files.insert(file.value("path", std::string()));
				if (file.contains("functions"))
					for (const Json& function : file.at("functions"))
						marks.functions.insert(function.value("name", std::string()));
			}
		return marks;
	}

	std::string GUI_RedSquirrelReviewPanel::CriterionFor(const std::string& branch, const std::string& relPath, const std::string& symbol)
	{
		const Json* check = branch.empty() ? nullptr : StoryCheckFor(branch);
		if (check == nullptr || !check->contains("criteria"))
			return {};
		// The first criterion whose evidence names the symbol (or, with none, the file).
		const std::string shortName = symbol.substr(symbol.rfind("::") == std::string::npos ? 0 : symbol.rfind("::") + 2);
		for (const bool byFile : { false, true })
			for (const Json& criterion : check->at("criteria"))
				for (const Json& evidence : ArrayOf(criterion, "evidence"))
				{
					const std::string named = evidence.is_string() ? evidence.get<std::string>() : std::string();
					const bool matches = byFile ? (!relPath.empty() && named.find(relPath) != std::string::npos)
						: (!shortName.empty() && named.find(shortName) != std::string::npos);
					if (matches)
						return (criterion.value("text", std::string()) + " · " + criterion.value("state", std::string()));
				}
		return {};
	}

	void GUI_RedSquirrelReviewPanel::ShowInDiff(const std::string& branch, const std::string& relPath, int line)
	{
		Review(branch);
		prView = 2;
		view = 1;   // the Diff tab
		adoPage = AdoPage::None;
		diffJump = { relPath, line, ImGui::GetTime() };
	}

	void GUI_RedSquirrelReviewPanel::Review(const std::string& branch)
	{
		if (branch.empty() || repoId.empty())
			return;
		shown = branch;
		reviewOpen = true;
		selectedFunction = 0;
		if (reviews.count(branch) == 0 && building != branch)
		{
			building = branch;
			error.clear();
			bridge.BuildReviewData(repoId, "", branch);
		}
		else if (reviews.count(branch) != 0)
			ReviewDone(branch);   // already built: showing it is the review
	}

	// Guide me: the review of a branch is on screen. findings: what the PR checks found on it, 0 when they did not run.
	void GUI_RedSquirrelReviewPanel::ReviewDone(const std::string& branch)
	{
		GuideEventBus::Instance().Emit("review.done", { { "branch", branch }, { "findings", std::to_string(prChecks.SummaryFor(branch).found) } });
	}

	// Rebuilds a built review when the branch or its base moved since (a commit, a fetch, a pull), in the background.
	// The check is two git calls on a worker; at most one runs, and not more often than every few seconds.
	void GUI_RedSquirrelReviewPanel::CheckFresh(const std::string& branch)
	{
		const auto found = reviews.find(branch);
		if (found == reviews.end() || branch.empty() || repoId.empty() || !building.empty() || !checking.empty())
			return;
		const auto now = std::chrono::steady_clock::now();
		if (now - lastFreshCheck < std::chrono::seconds(4))
			return;
		lastFreshCheck = now;
		const Json& report = found->second.report;
		checking = branch;
		bridge.BuildReviewData(repoId, "", branch, report.value("base_tip", std::string()), report.value("head_tip", std::string()));
	}

	void GUI_RedSquirrelReviewPanel::OnEvent(const Event& event)
	{
		const SlowScope slow("pr event");
		if (event.type == EventType::CommandRun && event.ctxStr.rfind("story:", 0) == 0)
		{
			storyChecks[event.ctxStr.substr(6)] = event.ok ? event.payload : Json{ { "error", event.error } };
			return;
		}
		if (event.type == EventType::CommandRun && event.ctxStr.rfind("prctx:", 0) == 0)
		{
			mineStudio.OnEvent(event);
			reviewStudio.OnEvent(event);
			return;
		}
		if (event.type == EventType::CommandRun && event.ctxStr.rfind("prdraft:", 0) == 0)
		{
			if (event.ok)
				prDraft.Open(event.payload);
			else
				error = event.error;
			return;
		}
		if (event.type != EventType::ReviewData || event.ctxRepo != repoId)
			return;
		const bool askedByPerson = (building == event.ctxStr);   // a review the person asked for, not a freshness check
		if (building == event.ctxStr)
			building.clear();
		if (checking == event.ctxStr)
			checking.clear();
		if (!event.ok)
		{
			if (reviews.count(event.ctxStr) == 0)
				error = event.error;   // a failed freshness check keeps the review that is there
			return;
		}
		if (event.payload.value("unchanged", false))
			return;   // the branch and its base are where the built review started from
		reviews[event.ctxStr] = { event.payload, Now() };
		if (askedByPerson)
			ReviewDone(event.ctxStr);
		WorkState::Instance().Touch({ "review:" + event.ctxStr, "review", event.ctxStr, "branch review", 0 });
		parsed.erase(event.ctxStr);
	}

	std::string GUI_RedSquirrelReviewPanel::AgentPageId(const std::string& branch) const
	{
		if (const auto found = agentPages.find(branch); found != agentPages.end())
			return found->second;
		// An earlier import for this branch: the newest note that names it.
		const NoteStore notes = bridge.Notes(repoId);
		for (const NoteInfo& note : notes.List())
			if (note.kind == "imported" && (note.title.find(branch) != std::string::npos || notes.Read(note.id).find(branch) != std::string::npos))
				return note.id;
		return {};
	}

	void GUI_RedSquirrelReviewPanel::ImportPage(const std::string& branch)
	{
		const char* clipboard = ImGui::GetClipboardText();
		if (clipboard == nullptr || clipboard[0] == '\0')
		{
			error = "The clipboard is empty: copy the agent's page first, then Import page.";
			return;
		}
		std::string page = CleanImported(clipboard);
		if (page.find(branch) == std::string::npos)
			page += "\n\n<!-- review of " + branch + " -->\n";
		NoteStore notes = bridge.Notes(repoId);
		const std::string id = notes.Save("imported", page);
		if (id.empty())
		{
			error = "Could not save the page under " + ToUtf8(notes.Folder()) + ". Check that the folder can be written.";
			return;
		}
		agentPages[branch] = id;
		parsed.erase(branch);
		error.clear();
		view = 2;
	}

	void GUI_RedSquirrelReviewPanel::Draw(const RedSquirrelTheme& theme, bool* open)
	{
		DrawPanel(theme, open);
		prDraft.Draw(theme, bridge.Session().Quick(), RedSquirrelCapabilities::Check(Feature::PrDraftModel).allowed);   // its own window, over the panel
	}

	void GUI_RedSquirrelReviewPanel::DrawPanel(const RedSquirrelTheme& theme, bool* open)
	{
		ImGuiWindowFlags placement = ImGuiWindowFlags_None;
		if (overlay)
		{
			ImGui::SetNextWindowPos(overlayPosition, ImGuiCond_Always);
			ImGui::SetNextWindowSize(overlaySize, ImGuiCond_Always);
			placement = ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
				| ImGuiWindowFlags_NoTitleBar;
		}
		const bool visible = ImGui::Begin(ICON_FA_CODE_PULL_REQUEST "  PR###RedSquirrel/PR", open, placement);
		if (overlay)
			if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))   // under a popup from the header (the camera, View)
				ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
		if (!visible)
		{
			ImGui::End();
			return;
		}
		if (repoId.empty())
		{
			TextDisabledWrapped("Open a repository to review its branches.");
			ImGui::End();
			return;
		}
		// A switch of branch, in RedSquirrel or in Visual Studio, builds that branch's review when asked to.
		const GitSnapshot snapshot = bridge.Git().Snapshot();
		if (snapshot.repository && snapshot.branch != lastBranch)
		{
			const bool first = lastBranch.empty();
			lastBranch = snapshot.branch;
			if (snapshot.branch != snapshot.base && (first ? shown.empty() : true) && RedSquirrelCapabilities::Setting("review_on_switch") != "off")
			{
				const bool wasOpen = reviewOpen;
				Review(snapshot.branch);
				reviewOpen = wasOpen;
			}
		}

		// A branch picked but not built yet (after a restart, or picked elsewhere): build it, so the review shows, not a blank.
		if (!shown.empty() && reviews.count(shown) == 0 && building.empty() && error.empty())
		{
			const bool wasOpen = reviewOpen;
			Review(shown);
			reviewOpen = wasOpen;
		}
		CheckFresh(shown);

		{
			static const char* const views[] = { ICON_FA_HOUSE "  Home", ICON_FA_USER "  My PRs", ICON_FA_USERS "  Reviews" };
			// Three even segments with room around them, so the page below never crowds the switch.
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
			int pickedView = prView;
			if (SegmentedControl(theme, "##prView", views, 3, &pickedView, theme.metrics.Scaled(420.0f)) && pickedView != prView)
			{
				static const char* const names[] = { "home", "mine", "reviews" };
				ChooseVia(uiCall, "pr.view", { { "view", names[pickedView] } }, [&] { prView = pickedView; });
			}
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(10.0f)));
		}
		if (prView == 0 && adoPage == AdoPage::None)
		{
			DrawHome(theme, snapshot);
			ImGui::End();
			return;
		}
		if (prView == 1)
		{
			DrawForMe(theme, snapshot);
			ImGui::End();
			return;
		}
		// Two columns with room on both sides of the line between them, so nothing touches it or is cut by it.
		const float sideWidth = theme.metrics.Scaled(330.0f);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(4.0f), theme.metrics.Scaled(4.0f)));
		if (ImGui::BeginChild("##prSide", ImVec2(sideWidth, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding))
			DrawSide(theme);
		ImGui::EndChild();
		ImGui::PopStyleVar();
		ImGui::SameLine(0.0f, theme.metrics.Scaled(14.0f));
		const ImVec2 lineTop = ImGui::GetCursorScreenPos();
		ImGui::GetWindowDrawList()->AddLine(ImVec2(lineTop.x - theme.metrics.Scaled(7.0f), lineTop.y),
			ImVec2(lineTop.x - theme.metrics.Scaled(7.0f), lineTop.y + ImGui::GetContentRegionAvail().y), ToU32(theme.Get(Token::Border)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(12.0f), theme.metrics.Scaled(4.0f)));
		const bool mainOpen = ImGui::BeginChild("##prMain", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
		ImGui::PopStyleVar();
		if (mainOpen && adoPage != AdoPage::None)
		{
			const bool back = ChipButton(theme, ICON_FA_ARROW_LEFT "  Branches");
			ImGui::SameLine();
			const bool toBoard = adoPage != AdoPage::Board && ChipButton(theme, ICON_FA_TABLE_COLUMNS "  Board");
			if (back)
				adoPage = AdoPage::None;
			else if (toBoard)
				adoPage = AdoPage::Board;
			else if (adoPage == AdoPage::Board)
				adoViews.DrawBoard(theme);
			else
				adoViews.DrawMerge(theme, adoBranch);
		}
		else if (mainOpen)
		{
			if (!error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", error.c_str());
			const auto found = reviews.find(shown);
			if (reviewOpen && !building.empty() && building == shown)
				TextDisabledWrapped(ICON_FA_SPINNER "  Reading %s: diff, both sides, callers...", building.c_str());
			else if (reviewOpen && found == reviews.end())
				TextDisabledWrapped(ICON_FA_SPINNER "  Reading %s...", shown.c_str());
			else if (!reviewOpen)
			{
				// The PR panel's first view: what it does in two lines, the branches as cards to review with one click,
				// and the reviews already built.
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(4)));
				PageHeader(theme, ICON_FA_LIST_CHECK, "Review a branch",
					("RedSquirrel reads the diff against " + (snapshot.base.empty() ? std::string("the base branch") : snapshot.base) +
						", both sides of each changed function and who calls it, then runs the checks. No model, nothing leaves this PC.").c_str());
				if (SecondaryButton(theme, ICON_FA_TABLE_COLUMNS "  Azure DevOps board"))
					adoPage = AdoPage::Board;
				ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
				std::vector<GridCard> branchCards;
				std::vector<std::string> branchNames;
				for (const GitBranch& candidate : snapshot.local)
				{
					if (candidate.name == snapshot.base)
						continue;
					std::string meta = candidate.current ? "checked out" : "";
					if (const std::string story = adoViews.StoryLabel(candidate.name, 28); !story.empty())
						meta = story + (meta.empty() ? "" : " · " + meta);
					std::string text = candidate.when.empty() ? std::string() : "last commit " + candidate.when;
					if (candidate.ahead > 0 || candidate.behind > 0)
						text += (text.empty() ? "" : " · ") + std::to_string(candidate.ahead) + " ahead, " + std::to_string(candidate.behind) + " behind";
					branchCards.push_back({ candidate.name, meta, text, reviews.count(candidate.name) != 0 ? "reviewed: open it" : "click to review",
						candidate.current ? Token::Accent : Token::Border, {} });
					branchNames.push_back(candidate.name);
				}
				if (!branchCards.empty())
				{
					SectionLabel(theme, "Branches");
					const int picked = CardGrid(theme, "##branchCards", branchCards, 240.0f);
					if (picked >= 0)
						OpenReview(branchNames[static_cast<std::size_t>(picked)]);
				}
				else
					TextDisabledWrapped("Only %s here: make a branch to review it against %s.", snapshot.base.c_str(), snapshot.base.c_str());
				const std::vector<RecentItem> recentReviews = WorkState::Instance().Recent("review", 4);
				if (!recentReviews.empty())
				{
					ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
					GroupSeparator(theme);
					SectionLabel(theme, "Reviewed lately");
					std::vector<GridCard> reviewCards;
					for (const RecentItem& item : recentReviews)
						reviewCards.push_back({ item.title, "review", item.detail, "", Token::Border, {} });
					for (std::size_t index = 0; index < reviewCards.size(); ++index)
						reviewCards[index].fade = AgeFade(index, reviewCards.size());   // newest strongest, oldest faintest
					const int picked = CardGrid(theme, "##reviewCards", reviewCards, 240.0f);
					if (picked >= 0)
						OpenReview(recentReviews[static_cast<std::size_t>(picked)].title);
				}
			}
			else
			{
				const Json& report = found->second.report;
				// Header: the branch and its numbers, the views, then what to do with it.
				int added = 0;
				int removed = 0;
				for (const Json& file : ArrayOf(report, "files"))
				{
					added += file.value("added", 0);
					removed += file.value("removed", 0);
				}
				const std::string agentNotes = NotesMarkdown(shown);
				const std::string notesHash = std::to_string(std::hash<std::string>{}(agentNotes));   // the cache id of both Copy to agent buttons
				TextDisabledWrapped("PR › Reviews › %s", shown.c_str());
				PageHeaderWithAgentCopy(theme, ICON_FA_LIST_CHECK, "Reviews", "The diff, both sides of each changed function, who calls it and the checks, for one branch.", false,
					"pr|" + shown + "|" + found->second.when + "|" + notesHash, shown, agentNotes);
				TitleText(theme, shown.c_str());
				if (const std::string story = adoViews.StoryLabel(shown, 90); !story.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::Info)), ICON_FA_BOOKMARK "  %s", story.c_str());
				diffBase = report.value("base", std::string());   // the diff's two sides are named after these
				diffHead = shown;
				std::string numbers = "against " + report.value("base", std::string()) + " · " + std::to_string(ArrayOf(report, "commits").size()) +
					(ArrayOf(report, "commits").size() == 1 ? " commit · " : " commits · ") + std::to_string(ArrayOf(report, "files").size()) +
					(ArrayOf(report, "files").size() == 1 ? " file · +" : " files · +") + std::to_string(added) + " −" + std::to_string(removed);
				const int merges = report.value("merges", -1);
				numbers += merges == 1 ? " · merges cleanly" : merges == 0 ? " · conflicts with " + report.value("base", std::string()) : "";
				numbers += " · built " + found->second.when;
				if (ArrayOf(report, "commits").empty() && ArrayOf(report, "files").empty())
				{
					const std::string baseSha = report.value("base_sha", std::string());
					numbers = "No commits of its own on this branch yet (compared with " + report.value("base", std::string()) + (baseSha.empty() ? std::string() : " @ " + baseSha) +
						") · built " + found->second.when;
				}
				TextDisabledWrapped("%s", numbers.c_str());
				DrawFocusBlock(theme, "Reviews", shown);   // the focus branch's own commits: under the title and numbers, not above the page header
				ImGui::Spacing();
				{
					// The agent review: a Review job on the Background lane, rules only unless the review source is local. It reads, it never changes.
					const std::string running = JobsReviewRunningReason(shown);
					ImGui::BeginDisabled(!running.empty());
					if (MotionButton(ICON_FA_MAGNIFYING_GLASS "  Review with agent"))
						ChooseVia(uiCall, "review.start", { { "branch", shown } }, [] {});
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("%s", running.empty() ? "Runs the review as a job (Jobs place): the changed functions, callers, the team's rules and the analysers. It reads only; nothing is changed or sent." : running.c_str());
					if (!running.empty())
					{
						ImGui::SameLine();
						TextDisabledWrapped("%s", running.c_str());
					}
					ImGui::Spacing();
				}
				const std::string pageId = AgentPageId(shown);
				const char* views[] = { "Review", "Diff", pageId.empty() ? "Agent page (none yet)" : "Agent page", "Merge", "Board", "Checks", "Packet", "Agent branch" };
				const int viewCount = AgentBranchHasJobs() ? 8 : 7;   // the Agent branch segment exists once a job was started
				if (view >= viewCount)
					view = 0;
				int pickedPage = view;
				if (SegmentedControl(theme, "##prView", views, viewCount, &pickedPage) && pickedPage != view)
				{
					static const char* const names[] = { "review", "diff", "agent", "merge", "board", "checks", "packet", "agent_branch" };
					ChooseVia(uiCall, "pr.view", { { "view", "reviews" }, { "page", names[pickedPage] } }, [&] { view = pickedPage; });
				}
				ImGui::SameLine();
				const float actions = ImGui::CalcTextSize(ICON_FA_FILE_IMPORT "  Import page").x + ImGui::CalcTextSize("Copy to agent ≈ 999K tokens").x + (AgentSendHasCopy() ? theme.metrics.Scaled(90.0f) : 0.0f) +
					theme.metrics.Scaled(110.0f) + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
				ImGui::SameLine((std::max)(ImGui::GetCursorPosX(), ImGui::GetContentRegionMax().x - actions));
				if (MotionButton(ICON_FA_FILE_IMPORT "  Import page"))
					ImportPage(shown);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Copy the agent's answer, then click: it is kept as a note and opens as the Agent page.");
				// The Agent card is docked at the right of the body: Ask, Copy to agent, and under its arrow the parts and the route.
				AgentCardOptions agentCard = AgentCardPage("pr", "pr|" + shown + "|" + found->second.when + "|" + notesHash,
					[branch = shown, notes = agentNotes] { return Json{ { "kind", "pr" }, { "key", branch }, { "notes", notes } }; });
				agentCard.uiCall = uiCall;
				agentCard.saveName = "review-" + shown;
				agentCard.extras = AgentCopyExtras{ [branch = shown] { return PageRequest("this review of `" + branch + "`"); }, "review-" + shown, nullptr };
				agentCard.chips = { std::to_string(ArrayOf(report, "files").size()) + (ArrayOf(report, "files").size() == 1 ? " file" : " files") };
				ImGui::Separator();
				const bool agentDocked = BeginAgentCardDock(theme, "##reviewAgent", agentCard, true);
				if (ImGui::BeginChild("##prBody", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
				{
					if (view == 0)
						DrawReview(theme, found->second);
					else if (view == 1)
					{
						std::string patch;
						for (const Json& file : ArrayOf(report, "files"))
							patch += file.value("patch", std::string());
						// The rail is about the file the diff was just sent to, else the chosen function's, else the first.
						const bool jumped = !diffJump.file.empty() && ImGui::GetTime() - diffJump.at < 2.5;
						std::string railFile = jumped ? diffJump.file : std::string();
						std::string railSymbol;
						int railLine = !jumped ? 0 : diffJump.line < 0 ? -diffJump.line : diffJump.line;
						int functionIndex = 0;
						for (const Json& file : ArrayOf(report, "files"))
						{
							if (railFile.empty() && functionIndex == 0)
								railFile = file.value("path", std::string());
							for (const Json& function : ArrayOf(file, "functions"))
								if (functionIndex++ == selectedFunction && !jumped)
								{
									railFile = file.value("path", std::string());
									railSymbol = function.value("name", std::string());
									railLine = function.value("start", 0);
								}
						}
						const ImVec2 room = ImGui::GetContentRegionAvail();
						const float railWidth = overlays != nullptr ? overlays->RailWidth(theme, room.x) : 0.0f;
						if (railWidth > 0.0f)
						{
							if (ImGui::BeginChild("##diffColumn", ImVec2(room.x - railWidth - ImGui::GetStyle().ItemSpacing.x, room.y), ImGuiChildFlags_None,
									ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
								DrawSideBySide(theme, patch, 0.0f);
							ImGui::EndChild();
							ImGui::SameLine();
							overlays->DrawRail(theme, GUI_RedSquirrelCodeOverlays::View::Diff, railFile, railSymbol, railLine, ImVec2(railWidth, room.y),
								[this, railFile](int to) { diffJump = { railFile, to, ImGui::GetTime() }; });
						}
						else
							DrawSideBySide(theme, patch, 0.0f);
					}
					else if (view == 2)
						DrawAgentPage(theme, found->second);
					else if (view == 3)
						adoViews.DrawMerge(theme, shown);   // Azure DevOps: checklist, reviewers, threads, stories
					else if (view == 4)
						adoViews.DrawBoard(theme);
					else if (view == 7)
						AgentBranchDraw(theme);   // a Task job's own branch and worktree, its commit cards, merge it yourself
					else if (view == 6)
					{
						// The packet for a model: the flows, Gather Context and the deliveries, for this pull request.
						reviewStudio.Draw(theme, shown, adoViews.PullRequestIdFor(shown));
					}
					else
						prChecks.Draw(theme, shown, report);   // the static checks on the lines this branch changed
				}
				ImGui::EndChild();
				if (agentDocked)
					EndAgentCardDock(theme);
			}
		}
		ImGui::EndChild();
		ImGui::End();
	}

	void GUI_RedSquirrelReviewPanel::DrawSide(const RedSquirrelTheme& theme)
	{
		const SlowScope slow("pr side");
		if (BeginSectionCard(theme, "##branches", "Branches", {}, icons::Branch))
		{
			const std::string picked = DrawBranchCard(theme, bridge.Git(), true);
			if (!picked.empty())
				OpenReview(picked);
		}
		EndSectionCard();
		ImGui::Spacing();
		// Mine and the team's pull requests from Azure DevOps (or the recorded demo): picking one opens its Merge page.
		const float before = ImGui::GetCursorPosY();
		adoViews.DrawPullRequestLanes(theme, adoPage == AdoPage::Merge ? adoBranch : std::string(), [this](const std::string& branch)
		{
			adoPage = AdoPage::Merge;
			adoBranch = branch;
		});
		if (ImGui::GetCursorPosY() == before)
		{   // no copy yet: say where they come from, and offer the recorded demo
			if (BeginSectionCard(theme, "##prLanesEmpty", "Pull requests", { HeaderChip{ "Not synced", ChipState::Neutral, icons::Sync } }, icons::PullRequest))
			{
				EmptyState(theme, icons::PullRequest, GUI_RedSquirrelAdoViews::DemoAvailable() ? "Azure DevOps pull requests show here after a Refresh. To see how it works:"
					: "Azure DevOps pull requests show here once Azure DevOps is connected and synced (Git › Overview › Connections).");
				if (GUI_RedSquirrelAdoViews::DemoAvailable() && SecondaryButton(theme, ICON_FA_CIRCLE_INFO "  Try with recorded data"))
					ShowAdoDemo(false);
				if (openGit && SecondaryButton(theme, ICON_FA_CODE_BRANCH "  Connections##prLanesConnections"))
					openGit(0);
			}
			EndSectionCard();
		}
		ImGui::Spacing();
		LeadIcon(theme, icons::Checks, Token::Accent);
		TextDisabledWrapped("Reviews");
		if (reviews.empty() && building.empty())
		{
			LeadIcon(theme, icons::Note, Token::TextMuted);
			TextDisabledWrapped("None yet this session.");
		}
		for (const auto& [branch, data] : reviews)
		{
			ImGui::PushID(branch.c_str());
			const int checks = static_cast<int>(ArrayOf(data.report, "checks").size());
			const bool hasPage = !AgentPageId(branch).empty();
			// A row of two lines: the branch, then its state; padded so the highlight holds both.
			const float pad = theme.metrics.Scaled(6.0f);
			const float lineHeight = ImGui::GetTextLineHeight();
			const ImVec2 rowMin = ImGui::GetCursorScreenPos();
			if (MotionSelectable("##review", branch == shown, ImGuiSelectableFlags_None, ImVec2(0.0f, lineHeight * 2.0f + pad * 3.0f)))
				OpenReview(branch);
			const std::string state = std::string(hasPage ? "Agent page" : "Offline") + " · " + std::to_string(checks) + " to look at · " + data.when;
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float rowRight = ImGui::GetItemRectMax().x - pad;
			DrawFittedText(drawList, ImVec2(rowMin.x + pad * 1.5f, rowMin.y + pad), ImVec2(rowRight, rowMin.y + pad + lineHeight), branch, ToU32(theme.Get(Token::Text)));
			DrawFittedText(drawList, ImVec2(rowMin.x + pad * 1.5f, rowMin.y + pad * 2.0f + lineHeight), ImVec2(rowRight, rowMin.y + pad * 2.0f + lineHeight * 2.0f), state,
				ToU32(theme.Get(hasPage ? Token::Info : Token::TextMuted)));
			ImGui::PopID();
		}
		if (!building.empty() && reviews.count(building) == 0)
			TextDisabledWrapped(ICON_FA_SPINNER "  %s", building.c_str());
	}

	void GUI_RedSquirrelReviewPanel::DrawReview(const RedSquirrelTheme& theme, const ReviewData& data)
	{
		const SlowScope slow("pr review");
		const Json& report = data.report;
		DrawPrWidgets(theme, report);
		const float total = ImGui::GetContentRegionAvail().x;
		const bool twoColumns = total > theme.metrics.Scaled(820.0f);
		const float leftWidth = twoColumns ? total * 0.48f : total;

		// The functions as one list, so a row can be selected for the right half.
		struct Changed
		{
			std::string name;
			std::string path;
			int start = 0;
			int end = 0;
			bool signature = false;
			const Json* callers = nullptr;
			const Json* file = nullptr;
		};
		std::vector<Changed> functions;
		std::set<std::string> changedPaths;
		static const Json none = Json::array();
		// References into the report itself: the rows below keep pointers to them.
		const Json& files = report.contains("files") ? report.at("files") : none;
		for (const Json& file : files)
		{
			changedPaths.insert(file.value("path", std::string()));
			for (const Json& function : file.contains("functions") ? file.at("functions") : none)
				functions.push_back({ function.value("name", std::string()), file.value("path", std::string()), function.value("start", 0),
					function.value("end", 0), function.value("signature_changed", false), function.contains("callers") ? &function.at("callers") : nullptr, &file });
		}
		selectedFunction = (std::min)(selectedFunction, (std::max)(0, static_cast<int>(functions.size()) - 1));

		// The chosen function's change first, as one wide card: before on the left, after on the right.
		if (!functions.empty())
		{
			const Changed& chosen = functions[static_cast<std::size_t>(selectedFunction)];
			if (followShown && chosen.path + "#" + chosen.name != followed)
			{
				followed = chosen.path + "#" + chosen.name;
				followShown(chosen.path, chosen.name);
			}
			if (BeginSectionCard(theme, "##wideDiff", "Change of the chosen function", {}, icons::Compare))
			{
				PushCodeFont(codeFont);
				ImGui::TextUnformatted(chosen.name.c_str());
				if (codeFont != nullptr)
					ImGui::PopFont();
				ImGui::SameLine(0.0f, theme.metrics.Space(3));
				TextDisabledWrapped("%s:%d%s", chosen.path.c_str(), chosen.start, chosen.signature ? "  ·  signature changed" : "");
				ImGui::SameLine(0.0f, theme.metrics.Space(3));
				if (Link(theme, "##openAtlasWide", "Open in Atlas") && openName)
					openName(chosen.name);
				if (functions.size() > 1)
				{
					// Step through the changed functions without leaving the diff.
					ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::GetFrameHeight() * 2.0f - ImGui::GetStyle().ItemSpacing.x);
					ImGui::BeginDisabled(selectedFunction == 0);
					if (IconOnlyButton(ICON_FA_CHEVRON_LEFT, ImVec2(ImGui::GetFrameHeight(), 0.0f)))
						--selectedFunction;
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("Previous changed function");
					ImGui::SameLine();
					ImGui::BeginDisabled(selectedFunction + 1 >= static_cast<int>(functions.size()));
					if (IconOnlyButton(ICON_FA_CHEVRON_RIGHT, ImVec2(ImGui::GetFrameHeight(), 0.0f)))
						++selectedFunction;
					ImGui::EndDisabled();
					if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
						ImGui::SetTooltip("Next changed function");
				}
				const Changed& shownFunction = functions[static_cast<std::size_t>(selectedFunction)];
				const std::string hunks = HunksFor(shownFunction.file->value("patch", std::string()), shownFunction.start, shownFunction.end);
				DrawSideBySide(theme, hunks.empty() ? shownFunction.file->value("patch", std::string()) : hunks, theme.metrics.Scaled(320.0f));
			}
			EndSectionCard();
			ImGui::Spacing();
		}

		// The change symbol by symbol (from the change set the review data carries), as cards above the two columns.
		static const Json noChangeSet = Json::object();
		const Json& changeSet = report.contains("changeSet") ? report.at("changeSet") : noChangeSet;
		DrawChangeCards(theme, changeSet, codeFont, openName);
		ImGui::Spacing();

		if (ImGui::BeginChild("##reviewLeft", ImVec2(leftWidth, twoColumns ? 0.0f : ImGui::GetContentRegionAvail().y * 0.55f), ImGuiChildFlags_None))
		{
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + leftWidth - theme.metrics.Space(4));
			const Json& checks = ArrayOf(report, "checks");
			if (BeginSectionCard(theme, "##checks", "To look at", { HeaderChip{ "found by checks, not by a model", ChipState::Neutral } }, icons::Checks))
			{
				if (checks.empty())
					EmptyState(theme, icons::Ok, "Nothing the checks know of. Open the Checks page to run the static checks on the changed lines.");
				for (const Json& check : checks)
				{
					const std::string tone = check.value("tone", std::string());
					const Token color = tone == "watch" ? Token::Warning : tone == "thread" ? Token::Info : Token::TextMuted;
					TextColoredWrapped(ToVec4(theme.Get(color)), "%s", tone == "watch" ? ICON_FA_TRIANGLE_EXCLAMATION : tone == "thread" ? ICON_FA_SHUFFLE : ICON_FA_CIRCLE_INFO);
					ImGui::SameLine();
					DrawMarkdown(theme, ParseMarkdown(check.value("text", std::string())), ImGui::GetContentRegionAvail().x, codeFont);
				}
				DrawChangeChecks(theme, changeSet, codeFont);
			}
			EndSectionCard();
			ImGui::Spacing();
			const Json& commits = ArrayOf(report, "commits");
			if (!commits.empty() && BeginSectionCard(theme, "##commits", "Commits", { HeaderChip{ std::to_string(commits.size()), ChipState::Info } }, icons::Commit))
			{
				for (const Json& subject : commits)
					TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", subject.get<std::string>().c_str());
			}
			if (!commits.empty())
				EndSectionCard();
			ImGui::Spacing();
			if (BeginSectionCard(theme, "##functions", "Changed functions", { HeaderChip{ std::to_string(functions.size()), ChipState::Info } }, icons::Parts))
			{
				if (functions.empty())
					EmptyState(theme, icons::Parts, "No indexed function is touched (other files only, or the index is behind). The Diff page still shows every changed line; Atlas > Rebuild brings the index up to date.");
				for (int index = 0; index < static_cast<int>(functions.size()); ++index)
				{
					const Changed& function = functions[static_cast<std::size_t>(index)];
					ImGui::PushID(index);
					PushCodeFont(codeFont);
					if (MotionSelectable(function.name.c_str(), index == selectedFunction))
						selectedFunction = index;
					if (codeFont != nullptr)
						ImGui::PopFont();
					const std::string detail = function.path + ":" + std::to_string(function.start) + (function.signature ? " · signature changed" : "");
					TextDisabledWrapped("%s", detail.c_str());
					ImGui::PopID();
				}
			}
			EndSectionCard();
			ImGui::Spacing();
			DrawNoteBox(theme, "Your notes on this review", shown, "What you saw, what to ask the author; it goes with Copy to agent and stays with the branch.");
			ImGui::PopTextWrapPos();
		}
		ImGui::EndChild();
		if (twoColumns)
			ImGui::SameLine();
		if (functions.empty())
			return;
		if (ImGui::BeginChild("##reviewRight", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None))
		{
			const Changed& function = functions[static_cast<std::size_t>(selectedFunction)];
			DrawTestsToRun(theme, changeSet, codeFont, openName);
			ImGui::Spacing();
			if (report.contains("windowsCheck"))   // only when RedSquirrel was built with TestBench
			{
				DrawWindowsCheck(theme, report.at("windowsCheck"));
				ImGui::Spacing();
			}
			if (BeginSectionCard(theme, "##reaches", "From the Atlas: who this reaches", {}, icons::Search))
			{
				if (function.callers == nullptr || function.callers->empty())
					EmptyState(theme, icons::Branch, "No callers outside the change in the index. Open in Atlas above shows the function's own page.");
				else
					for (const Json& caller : *function.callers)
					{
						ImGui::PushID(caller.value("name", std::string()).c_str());
						const std::string where = caller.value("path", std::string()) + ":" + std::to_string(caller.value("line", 0));
						if (Link(theme, "##caller", caller.value("name", std::string()).c_str(), codeFont) && openName)
							openName(caller.value("name", std::string()));
						ImGui::SameLine();
						const bool stale = function.signature && changedPaths.count(caller.value("path", std::string())) == 0;
						TextColoredWrapped(ToVec4(theme.Get(stale ? Token::Warning : Token::TextMuted)), "%s%s", where.c_str(),
							stale ? " · still the old signature?" : "");
						ImGui::PopID();
					}
				LeadIcon(theme, icons::Note, Token::TextMuted);
				TextDisabledWrapped("Callers from the index, outside the change.");
			}
			EndSectionCard();
			ImGui::Spacing();
			DrawNoteBox(theme, ("Your note on " + function.name.substr(function.name.rfind("::") == std::string::npos ? 0 : function.name.rfind("::") + 2)).c_str(),
				shown + "#" + function.name, "What to check or change in this function; it goes with Copy to agent.");
		}
		ImGui::EndChild();
		(void)data;
	}

	void GUI_RedSquirrelReviewPanel::DrawDiff(const RedSquirrelTheme& theme, const std::string& patch, float height)
	{
		if (ImGui::BeginChild("##diffText", ImVec2(0.0f, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
		{
			PushCodeFont(codeFont);
			const Rgba ground = theme.Get(Token::Surface1);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const std::vector<std::string> lines = Lines(patch);
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(lines.size()));
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const std::string& line = lines[static_cast<std::size_t>(index)];
					Token tone = Token::Text;
					bool band = false;
					if (line.rfind("+++", 0) == 0 || line.rfind("---", 0) == 0 || line.rfind("diff --git", 0) == 0 || line.rfind("index ", 0) == 0)
						tone = Token::TextMuted;
					else if (line.rfind("@@", 0) == 0)
						tone = Token::Info;
					else if (!line.empty() && line[0] == '+')
					{
						tone = Token::Success;
						band = true;
					}
					else if (!line.empty() && line[0] == '-')
					{
						tone = Token::Error;
						band = true;
					}
					if (band)
					{
						const ImVec2 start = ImGui::GetCursorScreenPos();
						drawList->AddRectFilled(start, ImVec2(start.x + ImGui::GetContentRegionAvail().x + ImGui::GetScrollMaxX() + 2000.0f, start.y + ImGui::GetTextLineHeight()),
							ToU32(Mix(ground, theme.Get(tone), 0.16f)));
					}
					TextColoredWrapped(ToVec4(theme.Get(tone)), "%s", line.empty() ? " " : line.c_str());
				}
			if (lines.empty())
				TextDisabledWrapped("No diff.");
			if (codeFont != nullptr)
				ImGui::PopFont();
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelReviewPanel::DrawAgentPage(const RedSquirrelTheme& theme, const ReviewData& data)
	{
		const SlowScope slow("pr agent page");
		const std::string id = AgentPageId(shown);
		if (id.empty())
		{
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
			ImGui::TextUnformatted("No agent page for this branch yet.");
			LeadIcon(theme, icons::Tip, Token::Info);
			TextDisabledWrapped("1. Copy to agent (with \"Ask for an Atlas page back\" on) and paste it into Copilot, Claude or any agent.");
			TextDisabledWrapped("2. Copy the page it answers with, then Import page. It is kept as a note and opens here and in the Atlas.");
			ImGui::Spacing();
			TextDisabledWrapped("Meanwhile, the review RedSquirrel built:");
			ImGui::Spacing();
			auto& blocks = parsed[shown + "#offline"];
			if (blocks.empty())
				blocks = ParseMarkdown(data.report.value("page", std::string()));
			DrawMarkdown(theme, blocks, (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1000.0f)), codeFont);
			return;
		}
		auto& blocks = parsed[shown];
		if (blocks.empty())
			blocks = ParseMarkdown(bridge.Notes(repoId).Read(id));
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(1000.0f));
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
		const ScopedInlineCodeAction names([this](const std::string& name) { if (openName) openName(name); });
		DrawMarkdown(theme, blocks, width, codeFont);
		ImGui::PopTextWrapPos();
	}

	void GUI_RedSquirrelReviewPanel::LoadNotes()
	{
		if (notesLoadedFor == repoId)
			return;
		notesLoadedFor = repoId;
		reviewNotes.clear();
		std::ifstream file(bridge.Notes(repoId).Folder() / "review-notes.json", std::ios::binary);
		std::stringstream text;
		text << file.rdbuf();
		const Json saved = Json::parse(text.str(), nullptr, false);
		if (saved.is_object())
			for (const auto& [key, value] : saved.items())
				if (value.is_string())
					reviewNotes[key] = value.get<std::string>();
	}

	void GUI_RedSquirrelReviewPanel::SaveNotes()
	{
		Json saved = Json::object();
		for (const auto& [key, value] : reviewNotes)
			if (!value.empty())
				saved[key] = value;
		const std::filesystem::path folder = bridge.Notes(repoId).Folder();
		std::error_code folderError;
		std::filesystem::create_directories(folder, folderError);
		std::ofstream(folder / "review-notes.json", std::ios::binary) << saved.dump(1);
	}

	std::string GUI_RedSquirrelReviewPanel::NotesMarkdown(const std::string& branch)
	{
		LoadNotes();
		std::string text;
		if (const auto general = reviewNotes.find(branch); general != reviewNotes.end() && !general->second.empty())
			text += general->second + "\n\n";
		for (const auto& [key, value] : reviewNotes)
			if (key.rfind(branch + "#", 0) == 0 && !value.empty())
				text += "- `" + key.substr(branch.size() + 1) + "`: " + value + "\n";
		return (text.empty() ? std::string() : "## The reviewer's notes\n\n" + text);
	}

	void GUI_RedSquirrelReviewPanel::DrawNoteBox(const RedSquirrelTheme& theme, const char* title, const std::string& key, const char* hint)
	{
		LoadNotes();
		if (BeginSectionCard(theme, ("##note" + key).c_str(), title, {}, icons::Note))
		{
			std::string& text = reviewNotes[key];
			char buffer[4096];
			std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
			ImGui::PushStyleColor(ImGuiCol_FrameBg, ToVec4(theme.Get(Token::Surface0)));
			if (ImGui::InputTextMultiline("##text", buffer, sizeof(buffer), ImVec2(-1.0f, theme.metrics.Scaled(90.0f))))
			{
				text = buffer;
				SaveNotes();
			}
			ImGui::PopStyleColor();
			if (text.empty())
			{
				LeadIcon(theme, icons::Tip, Token::Info);
				ImGui::PushTextWrapPos(0.0f);
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
				ImGui::TextWrapped("%s", hint);
				ImGui::PopStyleColor();
				ImGui::PopTextWrapPos();
			}
		}
		EndSectionCard();
	}

	void GUI_RedSquirrelReviewPanel::DrawSideBySide(const RedSquirrelTheme& theme, const std::string& patch, float height)
	{
		const SlowScope slow("pr diff side by side");
		// Built once per patch: the rows, paired so a changed line sits next to what replaced it, and each side's colours.
		auto cached = sideBySide.find(patch);
		if (cached == sideBySide.end())
		{
			SideBySide built;
			std::vector<std::string> gone;
			std::vector<std::string> came;
			int leftNumber = 0;
			int rightNumber = 0;
			// How alike two lines are: shared words over all words. A changed line pairs with its new self, not just
			// with whatever line happens to come first.
			const auto alike = [](const std::string& left, const std::string& right)
			{
				const auto words = [](const std::string& text)
				{
					std::vector<std::string> found;
					std::string word;
					for (const char ch : text + " ")
					{
						if (std::isalnum(static_cast<unsigned char>(ch)) || ch == '_')
							word += ch;
						else if (!word.empty())
						{
							found.push_back(word);
							word.clear();
						}
					}
					return found;
				};
				const std::vector<std::string> leftWords = words(left);
				std::vector<std::string> rightWords = words(right);
				if (leftWords.empty() || rightWords.empty())
					return 0.0f;
				std::size_t shared = 0;
				for (const std::string& word : leftWords)
					if (const auto at = std::find(rightWords.begin(), rightWords.end(), word); at != rightWords.end())
					{
						++shared;
						rightWords.erase(at);
					}
				return (2.0f * static_cast<float>(shared) / static_cast<float>(leftWords.size() + words(right).size()));
			};
			std::string currentFile;   // from "+++ b/<path>", for the rows that follow
			const auto flush = [&]
			{
				const auto addRow = [&](const std::string* left, const std::string* right)
				{
					SideRow row;
					row.leftKind = left != nullptr ? '-' : '\0';
					row.rightKind = right != nullptr ? '+' : '\0';
					if (left != nullptr)
					{
						row.left = *left;
						row.leftNumber = leftNumber++;
					}
					if (right != nullptr)
					{
						row.right = *right;
						row.rightNumber = rightNumber++;
					}
					row.file = currentFile;
					built.rows.push_back(std::move(row));
				};
				std::size_t next = 0;   // the first added line not placed yet
				for (const std::string& old : gone)
				{
					std::size_t match = came.size();
					for (std::size_t candidate = next; candidate < came.size(); ++candidate)
						if (alike(old, came[candidate]) >= 0.5f)
						{
							match = candidate;
							break;
						}
					if (match == came.size())
					{
						// No new self: beside the next added line when there is one, else alone.
						if (next < came.size() && alike(old, came[next]) > 0.0f)
							addRow(&old, &came[next++]);
						else
							addRow(&old, nullptr);
						continue;
					}
					for (; next < match; ++next)
						addRow(nullptr, &came[next]);   // lines that only came, above the pair
					addRow(&old, &came[next++]);
				}
				for (; next < came.size(); ++next)
					addRow(nullptr, &came[next]);
				gone.clear();
				came.clear();
			};
			for (const std::string& line : Lines(patch))
			{
				if (line.rfind("+++ ", 0) == 0)
				{
					flush();
					currentFile = line.substr(line.rfind("+++ b/", 0) == 0 ? 6 : 4);   // "+++ b/motion/Axis.cpp"
					continue;
				}
				if (line.rfind("diff --git", 0) == 0 || line.rfind("index ", 0) == 0 || line.rfind("---", 0) == 0)
					continue;
				if (line.rfind("@@", 0) == 0)
				{
					flush();
					// "@@ -217,7 +217,13 @@ struct x": the first line number on each side.
					const std::size_t minus = line.find('-');
					const std::size_t plus = line.find('+');
					leftNumber = minus == std::string::npos ? 0 : std::atoi(line.c_str() + minus + 1);
					rightNumber = plus == std::string::npos ? 0 : std::atoi(line.c_str() + plus + 1);
					SideRow row;
					row.header = line;
					row.file = currentFile;
					built.rows.push_back(std::move(row));
					continue;
				}
				if (!line.empty() && line[0] == '-')
				{
					if (!came.empty())
						flush();
					gone.push_back(line.substr(1));
					continue;
				}
				if (!line.empty() && line[0] == '+')
				{
					came.push_back(line.substr(1));
					continue;
				}
				flush();
				SideRow row;
				row.file = currentFile;
				row.left = row.right = line.empty() ? std::string() : line.substr(1);
				row.leftNumber = leftNumber++;
				row.rightNumber = rightNumber++;
				built.rows.push_back(std::move(row));
			}
			flush();
			std::string leftSource;
			std::string rightSource;
			for (const SideRow& row : built.rows)
			{
				leftSource += (row.header.empty() ? ExpandTabs(row.left) : std::string()) + "\n";
				rightSource += (row.header.empty() ? ExpandTabs(row.right) : std::string()) + "\n";
			}
			built.leftSpans = CppSyntaxSpans(leftSource);
			built.rightSpans = CppSyntaxSpans(rightSource);
			cached = sideBySide.emplace(patch, std::move(built)).first;
		}
		SideBySide& lanes = cached->second;

		// Two lanes in one rounded card: "before" on the left in a red tint, "after" on the right in a green one, a clear
		// gap between them, and a heading over each that stays while the lines scroll. Each lane is half the card; a line
		// longer than its lane moves sideways with Shift+wheel, both lanes together, the line numbers staying put.
		PushCodeFont(codeFont);
		if (lanes.widest < 0.0f)
		{
			lanes.widest = 0.0f;
			for (const SideRow& row : lanes.rows)
				if (row.header.empty())
					lanes.widest = (std::max)({ lanes.widest, ImGui::CalcTextSize(ExpandTabs(row.left).c_str()).x, ImGui::CalcTextSize(ExpandTabs(row.right).c_str()).x });
		}
		const float numberWidth = ImGui::CalcTextSize("0000").x;
		const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
		if (codeFont != nullptr)
			ImGui::PopFont();
		const float pad = theme.metrics.Scaled(10.0f);
		const float laneGap = theme.metrics.Scaled(14.0f);
		const float rounding = theme.metrics.Scaled(12.0f);
		const Rgba ground = theme.Get(Token::Surface1);
		const Rgba removedTone = theme.Get(Token::Error);
		const Rgba addedTone = theme.Get(Token::Success);

		ImGui::PushStyleColor(ImGuiCol_ChildBg, ToVec4(ground));
		ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
		const bool cardOpen = ImGui::BeginChild("##sideBySide", ImVec2(0.0f, height), ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleVar(2);
		ImGui::PopStyleColor();
		if (!cardOpen)
		{
			ImGui::EndChild();
			return;
		}
		const float cardWidth = ImGui::GetContentRegionAvail().x;
		const float laneWidth = (cardWidth - laneGap) * 0.5f;
		const float width = cardWidth;
		const float codeRoom = laneWidth - numberWidth - 30.0f;
		lanes.shift = (std::clamp)(lanes.shift, 0.0f, (std::max)(0.0f, lanes.widest - codeRoom));

		// The headings: a tinted capsule over each lane naming its side and branch.
		{
			ImDrawList* cardList = ImGui::GetWindowDrawList();
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const float headingHeight = ImGui::GetFrameHeight();
			const float visibleLane = laneWidth;
			const auto heading = [&](float x, const Rgba& tone, const char* icon, const char* side, const std::string& branch)
			{
				const ImVec2 min(x, at.y);
				const ImVec2 max(x + visibleLane, at.y + headingHeight);
				cardList->AddRectFilled(min, max, ToU32(Mix(ground, tone, 0.16f)), headingHeight * 0.5f);
				cardList->AddRect(min, max, ToU32(Mix(ground, tone, 0.45f)), headingHeight * 0.5f);
				const float textY = at.y + (headingHeight - ImGui::GetTextLineHeight()) * 0.5f;
				DrawLoggedText(cardList, ImVec2(min.x + pad, textY), ToU32(tone), icon);
				const float wordsX = min.x + pad + ImGui::CalcTextSize(icon).x + theme.metrics.Scaled(8.0f);
				DrawLoggedText(cardList, ImVec2(wordsX, textY), ToU32(theme.Get(Token::Text)), side);
				if (!branch.empty())
				{
					cardList->PushClipRect(min, ImVec2(max.x - pad, max.y), true);
					DrawLoggedText(cardList, ImVec2(wordsX + ImGui::CalcTextSize(side).x + theme.metrics.Scaled(8.0f), textY), ToU32(theme.Get(Token::TextMuted)), branch.c_str());
					cardList->PopClipRect();
				}
			};
			heading(at.x, removedTone, ICON_FA_MINUS, "Before", diffBase);
			heading(at.x + visibleLane + laneGap, addedTone, ICON_FA_PLUS, "After", diffHead);
			ImGui::Dummy(ImVec2(cardWidth, headingHeight));
			ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(4.0f)));
		}

		if (ImGui::BeginChild("##lanes", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground))
		{
			const ImGuiIO& io = ImGui::GetIO();
			if (ImGui::IsWindowHovered())
			{
				const float sideways = io.MouseWheelH != 0.0f ? -io.MouseWheelH : (io.KeyShift ? io.MouseWheel : 0.0f);
				lanes.shift = (std::clamp)(lanes.shift - sideways * rowHeight * 3.0f, 0.0f, (std::max)(0.0f, lanes.widest - codeRoom));
			}
			PushCodeFont(codeFont);
			const auto tone = [](const std::string& kind)
			{
				return (kind == "keyword" ? Token::SynKeyword : kind == "type" ? Token::SynType : kind == "string" ? Token::SynString
					: kind == "comment" ? Token::SynComment : kind == "number" ? Token::SynNumber : kind == "function" ? Token::SynFunction : Token::Text);
			};
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			// The lanes themselves first, rounded, so every row sits on its side's ground.
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float lanesHeight = rowHeight * static_cast<float>(lanes.rows.size()) + theme.metrics.Scaled(6.0f);
			const Rgba lane = theme.Get(Token::Surface0);
			drawList->AddRectFilled(origin, ImVec2(origin.x + laneWidth, origin.y + lanesHeight), ToU32(Mix(lane, removedTone, 0.035f)), rounding * 0.8f);
			drawList->AddRectFilled(ImVec2(origin.x + laneWidth + laneGap, origin.y), ImVec2(origin.x + width, origin.y + lanesHeight),
				ToU32(Mix(lane, addedTone, 0.035f)), rounding * 0.8f);

			// One side of a row: the wash, the line number, then the code in its colours, cut at the lane's edge.
			const auto drawSide = [&](ImVec2 at, const std::string& text, int number, char kind, const std::vector<SyntaxSpan>* spans)
			{
				const ImVec2 end(at.x + laneWidth, at.y + rowHeight);
				if (kind == '\0' && text.empty() && number == 0)
				{
					// Nothing on this side: a quiet hatch, so a gap reads as "not here", not as a blank line.
					drawList->PushClipRect(at, end, true);
					for (float x = at.x - rowHeight; x < end.x; x += 10.0f)
						drawList->AddLine(ImVec2(x, end.y), ImVec2(x + rowHeight, at.y), ToU32(Mix(lane, theme.Get(Token::Border), 0.5f)));
					drawList->PopClipRect();
					return;
				}
				if (kind == '-' || kind == '+')
				{
					const Rgba wash = kind == '-' ? removedTone : addedTone;
					drawList->AddRectFilled(at, end, ToU32(Mix(lane, wash, 0.20f)));
					drawList->AddRectFilled(at, ImVec2(at.x + 3.0f, end.y), ToU32(wash));   // a bar at the edge, so the change shows at a glance
				}
				const std::string numberText = std::to_string(number);
				DrawLoggedText(drawList, ImVec2(at.x + numberWidth - ImGui::CalcTextSize(numberText.c_str()).x + 8.0f, at.y), ToU32(theme.Get(Token::TextMuted)), numberText.c_str());
				const char* mark = kind == '-' ? "-" : kind == '+' ? "+" : " ";
				DrawLoggedText(drawList, ImVec2(at.x + numberWidth + 12.0f, at.y), ToU32(kind == '-' ? removedTone : addedTone), mark);
				const std::string line = ExpandTabs(text);
				drawList->PushClipRect(ImVec2(at.x + numberWidth + 22.0f, at.y), end, true);
				float x = at.x + numberWidth + 24.0f - lanes.shift;
				std::size_t from = 0;
				while (from < line.size())
				{
					Token colour = Token::Text;
					std::size_t to = line.size();
					if (spans != nullptr)
						for (const SyntaxSpan& span : *spans)
						{
							if (static_cast<std::size_t>(span.begin) <= from && from < static_cast<std::size_t>(span.end))
							{
								colour = tone(span.kind);
								to = (std::min)(to, static_cast<std::size_t>(span.end));
							}
							else if (static_cast<std::size_t>(span.begin) > from)
								to = (std::min)(to, static_cast<std::size_t>(span.begin));
						}
					to = (std::max)(to, from + 1);
					DrawLoggedText(drawList, ImVec2(x, at.y), ToU32(theme.Get(colour)), line.data() + from, line.data() + to);
					x += ImGui::CalcTextSize(line.data() + from, line.data() + to).x;
					from = to;
				}
				drawList->PopClipRect();
			};
			// The pull request's comment threads on the after side, from the stored Azure DevOps copy.
			const auto markers = adoViews.Markers(diffHead);
			if (diffJump.line > 0)
			{
				for (std::size_t index = 0; index < lanes.rows.size(); ++index)
					if (lanes.rows[index].file == diffJump.file && lanes.rows[index].rightNumber == diffJump.line)
					{
						ImGui::SetScrollY((std::max)(0.0f, rowHeight * static_cast<float>(index) - ImGui::GetWindowHeight() * 0.3f));
						break;
					}
				diffJump.line = -diffJump.line;   // scrolled once; the minus keeps the line for the outline
			}
			// Findings mark the after side only when it is the working copy (the review's branch is checked out): the
			// checks read the files there, so their line numbers are the after side's. Fetched once per file.
			const bool marksApply = overlays != nullptr && !lastBranch.empty() && shown == lastBranch;
			std::string marksFile;
			const std::map<int, Token>* marksOfFile = nullptr;
			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(lanes.rows.size()), rowHeight);
			while (clipper.Step())
				for (int index = clipper.DisplayStart; index < clipper.DisplayEnd; ++index)
				{
					const SideRow& row = lanes.rows[static_cast<std::size_t>(index)];
					const ImVec2 at = ImGui::GetCursorScreenPos();
					if (!row.header.empty())
					{
						// Where the hunk is, as one capsule across both lanes.
						const ImVec2 min(at.x + 4.0f, at.y + 2.0f);
						const ImVec2 max(at.x + width - 4.0f, at.y + rowHeight - 2.0f);
						drawList->AddRectFilled(min, max, ToU32(Mix(lane, theme.Get(Token::Info), 0.14f)), (max.y - min.y) * 0.5f);
						drawList->PushClipRect(min, max, true);
						DrawLoggedText(drawList, ImVec2(min.x + pad, at.y), ToU32(theme.Get(Token::Info)), row.header.c_str());
						drawList->PopClipRect();
					}
					else
					{
						const std::size_t line = static_cast<std::size_t>(index);
						drawSide(at, row.left, row.leftKind == '\0' && row.left.empty() && row.rightKind == '+' ? 0 : row.leftNumber,
							row.leftKind == '\0' && row.rightKind == '+' ? '\0' : (row.leftKind == '\0' ? ' ' : row.leftKind),
							line < lanes.leftSpans.size() ? &lanes.leftSpans[line] : nullptr);
						drawSide(ImVec2(at.x + laneWidth + laneGap, at.y), row.right, row.rightKind == '\0' && row.right.empty() && row.leftKind == '-' ? 0 : row.rightNumber,
							row.rightKind == '\0' && row.leftKind == '-' ? '\0' : (row.rightKind == '\0' ? ' ' : row.rightKind),
							line < lanes.rightSpans.size() ? &lanes.rightSpans[line] : nullptr);
						const ImVec2 right(at.x + laneWidth + laneGap, at.y);
						if (marksApply && row.rightNumber > 0)
						{
							// A finding on the after side's line: a dot in its gutter, as in the Code view.
							if (marksOfFile == nullptr || row.file != marksFile)
							{
								marksFile = row.file;
								marksOfFile = &overlays->GutterMarks(row.file);
							}
							if (const auto marked = marksOfFile->find(row.rightNumber); marked != marksOfFile->end())
								drawList->AddCircleFilled(ImVec2(right.x + 6.0f, at.y + rowHeight * 0.5f), rowHeight * 0.18f, ToU32(theme.Get(marked->second)));
						}
						if (diffJump.line < 0 && row.file == diffJump.file && row.rightNumber == -diffJump.line && ImGui::GetTime() - diffJump.at < 2.5)
							drawList->AddRect(right, ImVec2(right.x + laneWidth, right.y + rowHeight), ToU32(theme.Get(Token::Accent)), 3.0f, 0, 2.0f);
						if (const auto marked = markers.find({ row.file, row.rightNumber }); row.rightNumber > 0 && marked != markers.end())
						{
							// A speech bubble in the gutter, blue while a thread is active; a click opens it on the Merge page.
							const bool open = std::any_of(marked->second.begin(), marked->second.end(), [](const ado::ThreadMarker& marker) { return marker.open; });
							// At the lane's right edge on a small disc, so it never covers the line number or the code's start.
							const float bubbleSize = rowHeight;
							const ImVec2 bubble(right.x + laneWidth - bubbleSize - 4.0f, at.y);
							ImGui::SetCursorScreenPos(bubble);
							ImGui::PushID(index);
							if (ImGui::InvisibleButton("##thread", ImVec2(bubbleSize, rowHeight)))
							{
								adoViews.FocusThread(marked->second.front().threadId);
								view = 3;   // Merge
							}
							const bool hovered = ImGui::IsItemHovered();
							ImGui::PopID();
							const ImVec2 centre(bubble.x + bubbleSize * 0.5f, at.y + rowHeight * 0.5f);
							drawList->AddCircleFilled(centre, bubbleSize * 0.5f, ToU32(theme.Get(Token::Surface1)), 20);
							const ImVec2 iconSize = ImGui::CalcTextSize(ICON_FA_COMMENT);
							DrawLoggedText(drawList, ImVec2(centre.x - iconSize.x * 0.5f, centre.y - iconSize.y * 0.5f), ToU32(theme.Get(open ? Token::Info : Token::TextMuted)), ICON_FA_COMMENT);
							if (hovered)
							{
								int comments = 0;
								for (const ado::ThreadMarker& marker : marked->second)
									comments += marker.comments;
								ImGui::SetTooltip("%zu thread%s, %d comment%s here%s · open it", marked->second.size(), marked->second.size() == 1 ? "" : "s", comments,
									comments == 1 ? "" : "s", open ? " (active)" : " (resolved)");
							}
							ImGui::SetCursorScreenPos(at);
						}
					}
					ImGui::Dummy(ImVec2(width, rowHeight - ImGui::GetStyle().ItemSpacing.y));
				}
			if (lanes.rows.empty())
				TextDisabledWrapped("No diff.");
			if (codeFont != nullptr)
				ImGui::PopFont();
		}
		ImGui::EndChild();
		ImGui::EndChild();
	}
}
