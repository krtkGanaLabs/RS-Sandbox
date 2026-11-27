#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>

#include "GUI_RedSquirrelUiCall.h"
#include "imgui.h"
#include <vector>

#include "GUI_RedSquirrelAdoViews.h"
#include "GUI_RedSquirrelPrChecks.h"
#include "GUI_RedSquirrelPrStudio.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelSyntaxSpans.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	class GUI_RedSquirrelCodeOverlays;
	// The PR panel: branches on the left with the reviews made so far; the chosen review on the right as
	// Review (checks, commits, changed functions next to their diff and who they reach), Diff, and the
	// agent's page once it is imported. Everything here is built without a model.
	class GUI_RedSquirrelReviewPanel
	{
	public:
		explicit GUI_RedSquirrelReviewPanel(RedSquirrelBridge& bridge);
		void SetRepository(const std::string& repoId);
		// The repository's folder: the Checks read the changed files from the working copy there.
		void SetRepositoryRoot(const std::filesystem::path& folder);
		const std::string& BuildingBranch() const { return building; }   // the branch whose review is being built, else empty
		void Draw(const RedSquirrelTheme& theme, bool* open);
		// Connected, the PR panel covers the chat and the reader together (the reader alone is too narrow for the diff);
		// offline it is a page of the reader's place.
		void SetOverlay(ImVec2 position, ImVec2 size) { overlayPosition = position; overlaySize = size; overlay = true; }
		void ClearOverlay() { overlay = false; }
		void OnEvent(const Event& event);
		void Review(const std::string& branch);                   // builds it, or shows it when built
		void SetOpenName(std::function<void(const std::string&)> open) { openName = std::move(open); }
		// Where My PRs › Export packet writes (the Tests place's Reports folder of this repository).
		void SetReportsFolder(std::function<std::filesystem::path()> folder)
		{
			reportsFolder = folder;
			prChecks.SetReportsFolder(std::move(folder));   // the checks find the baselines there
		}
		// A flow preset picked in a packet that is not a packet flow opens in Flows through this.
		void SetOpenPreset(std::function<void(const std::string&)> open)
		{
			mineStudio.SetOpenPreset(open);
			reviewStudio.SetOpenPreset(std::move(open));
		}
		void SetOpenFile(std::function<void(const std::string&, int)> open)
		{
			openFile = open;
			prChecks.SetOpenFile(open);
			adoViews.SetOpenFile(std::move(open));
		}
		// The tour: the Merge and Board pages on recorded demo replies, then back to the person's own.
		void ShowAdoDemo(bool board, int story = 0);   // story: open that work item's page
		void EndAdoDemo();
		void ScrollMergeToStoryCheck() { adoViews.ScrollToStoryCheck(); }
		std::vector<SessionSeed> SessionSeeds() { return adoViews.SessionSeeds(); }
		// The files a branch's built review changes, relative to the repository; empty until it is built.
		std::vector<std::string> ChangedFiles(const std::string& branch) const;
		void OpenDemoDraft() { prDraft.Open(demoDraft); }
		void CloseDraft() { prDraft.Close(); }
		// The function on show changed: the other panels follow it (its file in the side bar, its page in the Atlas).
		void SetFollow(std::function<void(const std::string& relPath, const std::string& name)> follow) { followShown = std::move(follow); }
		void SetCodeFont(ImFont* font)
		{
			codeFont = font;
			mineStudio.SetCodeFont(font);
			reviewStudio.SetCodeFont(font);
			adoViews.SetCodeFont(font);
		}
		bool Building() const { return !building.empty(); }
		// ui actions: the three views, My PRs' Packet or Checks, a review's views, and the panels that follow.
		int PrView() const { return prView; }
		void SetPrView(int which) { prView = which; }
		// Page history of the PR place: every list -> page open pushes where you were; Back pops it.
		bool CanGoBack() const { return !pageHistory.empty(); }
		void GoBack();
		void SetUiCall(UiCall call) { uiCall = std::move(call); }
		int MyPrPage() const { return myPrPage; }
		void SetMyPrPage(int which)
		{
			myPrPage = which;
			if (openMine.empty())
				openMine = lastBranch;   // a script asking for a tab of My PRs means the checked-out branch's page
		}
		int ReviewViewIndex() const { return view; }
		void SetReviewViewIndex(int which)
		{
			view = which;
			if (reviews.count(shown) != 0)
				reviewOpen = true;
		}
		// The agent branch page (Phase 3): the job view of the Reviews place; the extra segment only exists once a job has been started.
		void ShowAgentBranch()
		{
			prView = 2;
			SetReviewViewIndex(7);
		}
		const std::string& ShownBranch() const { return shown; }
		const std::string& CheckedOutBranch() const { return lastBranch; }
		bool ReviewBuilt(const std::string& branch) const { return reviews.count(branch) != 0; }
		bool ChecksVisible() const { return ((prView == 1 && myPrPage == 1 && reviews.count(openMine) != 0) || (prView == 2 && view == 5 && reviews.count(shown) != 0)); }
		// For a script's `expect state pr_loaded=yes`: the branch rows are read and, with a branch open, its focus is in.
		bool PageLoaded() const;
		bool PacketVisible() const { return ((prView == 1 && myPrPage == 0 && reviews.count(openMine) != 0) || (prView == 2 && view == 6 && reviews.count(shown) != 0)); }
		std::string ChecksBranch() const { return (prView == 2 ? shown : openMine); }
		GUI_RedSquirrelPrChecks& Checks() { return prChecks; }
		// The Git place at one of its pages (PR Home's Update branch on your own branch).
		void SetOpenGit(std::function<void(int page)> open) { openGit = std::move(open); }
		GUI_RedSquirrelPrStudio& StudioInView() { return (prView == 2 ? reviewStudio : mineStudio); }
		// What the review on show changes, for the Atlas's badges: its branch, files and functions.
		struct Marks
		{
			std::string branch;
			std::set<std::string> files;
			std::set<std::string> functions;
		};
		Marks CurrentMarks() const;
		Marks MarksFor(const std::string& branch) const;   // any built review's; empty until it is built
		// The story criterion a file or symbol of a branch serves, from its story check ("text · seen"); empty when none.
		std::string CriterionFor(const std::string& branch, const std::string& relPath, const std::string& symbol);
		// The Reviews page's Diff of a branch, scrolled to a file's line (the rail's "Open in diff").
		void ShowInDiff(const std::string& branch, const std::string& relPath, int line);
		// The rail beside the Diff: findings, callers and the way back to the code (shared with the Code view).
		void SetOverlays(GUI_RedSquirrelCodeOverlays* shared) { overlays = shared; }

	private:
		UiCall uiCall;   // buttons run the registered actions through it
		struct ReviewData
		{
			Json report;
			std::string when;
		};
		void DrawPanel(const RedSquirrelTheme& theme, bool* open);
		void CheckFresh(const std::string& branch);
		void ReviewDone(const std::string& branch);
		// The PR place's three pages: Home (what waits for you, the branches), My PRs (a packet about your own
		// change, with prompts to copy into Copilot or Claude) and Reviews (the review session: lanes and Merge).
		// GUI_RedSquirrelPrPages.cpp.
		void DrawHome(const RedSquirrelTheme& theme, const GitSnapshot& snapshot);
		void DrawForMe(const RedSquirrelTheme& theme, const GitSnapshot& snapshot);
		int prView = 0;        // 0 Home, 1 My PRs, 2 Reviews
		// List -> page: My PRs and Reviews are lists; opening an entry opens its page (breadcrumb, focus) and pushes the history.
		struct PageState
		{
			int view = 0;
			int myPage = 0;
			std::string mine;       // My PRs: the branch whose page is open, empty on the list
			bool reviewOpen = false;
			std::string shown;
			int reviewView = 0;
		};
		std::vector<PageState> pageHistory;
		std::string openMine;
		bool reviewOpen = false;
		bool mineAutoOpened = false;
		std::chrono::steady_clock::time_point mineListShownSince;   // when the My PRs list first showed its rows (UI thread)
		PageState CurrentPage() const { return PageState{ prView, myPrPage, openMine, reviewOpen, shown, view }; }
		void OpenMine(const std::string& branch, int pullRequest = 0);   // pullRequest > 0: the focus is that PR ("pr:<id>")
		std::string openDiffFile;   // the PR page's file card whose side-by-side diff is open
		// The local branches with commits of their own against the base (counted on a worker, newest first); false until the first count is in.
		bool PollOwnCommits(const GitSnapshot& snapshot, std::vector<std::pair<std::string, int>>& rows);
		// While the first count is not in: the waiting block (what, since when, the reason after 20 s, the ready parts) and Retry, which
		// stops the stuck read and starts a new one.
		void DrawOwnCommitsWait(const RedSquirrelTheme& theme, int lines, const std::vector<std::string>& ready);
		void OpenReview(const std::string& branch);
		void DrawFocusBlock(const RedSquirrelTheme& theme, const char* list, const std::string& branch);
		void DrawMineList(const RedSquirrelTheme& theme, const GitSnapshot& snapshot);
		struct OwnCommits;
		std::shared_ptr<OwnCommits> ownCommits;
		std::filesystem::path repoRootFolder;
		std::filesystem::path focusRootRequested;
		int myPrPage = 0;      // My PRs: 0 Packet, 1 Checks
		std::function<void(int)> openGit;
		GUI_RedSquirrelPrChecks prChecks;   // the static checks on a branch's changed lines (My PRs and a review's Checks)
		std::string packetHeader;   // the checks' copy is wrapped in these; the packet flows keep their own
		std::string packetFooter;
		std::function<std::filesystem::path()> reportsFolder;
		std::string exportNotice;   // the last packet export
		struct ExportState
		{
			std::mutex mutex;
			std::string notice;   // written by the export task
			bool fresh = false;
		};
		std::shared_ptr<ExportState> exportState = std::make_shared<ExportState>();   // the packet export runs on a task and leaves its notice here
		void ExportPacket(const std::string& branch, const std::string& base, bool asJson);
		void DrawPrWidgets(const RedSquirrelTheme& theme, const Json& report);   // flow files in the change, the TestBench run for the commit
		void DrawSide(const RedSquirrelTheme& theme);
		void DrawReview(const RedSquirrelTheme& theme, const ReviewData& data);
		void DrawDiff(const RedSquirrelTheme& theme, const std::string& patch, float height);
		// Before on the left, after on the right, each coloured as code, with a red wash on what went and a green wash on
		// what came; unchanged lines side by side, gaps where one side has no line.
		void DrawSideBySide(const RedSquirrelTheme& theme, const std::string& patch, float height);
		void DrawAgentPage(const RedSquirrelTheme& theme, const ReviewData& data);
		void ImportPage(const std::string& branch);
		std::string AgentPageId(const std::string& branch) const;
		// The reviewer's own notes, per branch and per function ("branch#function"), kept next to the notes.
		void LoadNotes();
		void SaveNotes();
		std::string NotesMarkdown(const std::string& branch);
		void DrawNoteBox(const RedSquirrelTheme& theme, const char* title, const std::string& key, const char* hint);
		std::map<std::string, std::string> reviewNotes;
		std::string notesLoadedFor;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelPrStudio mineStudio{ bridge };     // My PRs: the packet of the checked-out branch
		GUI_RedSquirrelPrStudio reviewStudio{ bridge };   // Reviews: the packet of the pull request on show
		GUI_RedSquirrelAdoViews adoViews;
		// An Azure DevOps page over the whole right side, from the first view (the board) or a story's PR (merge).
		enum class AdoPage { None, Merge, Board };
		AdoPage adoPage = AdoPage::None;
		std::string adoBranch;                       // the Merge page's branch
		std::string repoId;
		std::map<std::string, ReviewData> reviews;   // by branch
		std::string shown;                           // the branch on the right
		std::string building;                        // the branch being built
		std::string checking;                        // the branch whose built review is being compared with the branch and base tips now
		std::chrono::steady_clock::time_point lastFreshCheck{};
		std::string error;
		std::string lastBranch;                      // the checked-out branch last frame, to review on switch
		int view = 0;                                // review, diff, agent page, merge, board, checks
		int selectedFunction = 0;
		std::string followed;   // the function the other panels were last told about
		std::function<void(const std::string&, const std::string&)> followShown;
		std::map<std::string, std::string> agentPages;   // branch -> note id of the imported page
		std::map<std::string, std::vector<MarkdownBlock>> parsed;
		std::shared_ptr<const Json> briefReport;   // the shown review's report, copied once per build for the Copy buttons (not every frame)
		std::string briefReportKey;
		std::function<void(const std::string&)> openName;
		std::function<void(const std::string&, int)> openFile;
		ImFont* codeFont = nullptr;
		// The branch against its story (story_check), asked once per branch; the PR description draft (pr_draft).
		const Json* StoryCheckFor(const std::string& branch);
		void DraftPullRequest(const std::string& branch);
		std::map<std::string, Json> storyChecks;   // by branch; an "error" object when it failed
		std::set<std::string> storyAsked;
		GUI_RedSquirrelPullRequestDraft prDraft;
		Json demoDraft;   // the tour's draft, built from the demo story the same way
		struct SideRow
		{
			std::string left, right;
			int leftNumber = 0, rightNumber = 0;
			char leftKind = ' ', rightKind = ' ';   // ' ' same, '-' gone, '+' came, '\0' no line on this side
			std::string header;                     // a hunk's "@@ ... @@ where", spanning both sides
			std::string file;                       // the changed file the row belongs to (repository-relative)
		};
		struct SideBySide
		{
			std::vector<SideRow> rows;
			std::vector<std::vector<SyntaxSpan>> leftSpans, rightSpans;
			float widest = -1.0f;   // the longest line's width in the code font, measured on first draw
			float shift = 0.0f;     // how far both lanes' code is moved left (Shift+wheel), the numbers stay
		};
		std::map<std::string, SideBySide> sideBySide;   // by patch text
		bool overlay = false;
		ImVec2 overlayPosition{};
		ImVec2 overlaySize{};
		struct DiffJump
		{
			std::string file;
			int line = 0;
			double at = 0.0;   // when it was asked, for the short highlight
		};
		DiffJump diffJump;
		GUI_RedSquirrelCodeOverlays* overlays = nullptr;   // a thread's "in the diff": scroll the diff to this line once, then outline it a moment
		std::string diffBase;   // the diff's sides are named after the branches: Before · master, After · feature/x
		std::string diffHead;
	};
}
