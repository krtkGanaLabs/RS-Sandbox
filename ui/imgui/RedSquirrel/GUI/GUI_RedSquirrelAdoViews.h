#pragma once
#include "GUI_RedSquirrelSessions.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoView.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelTheme.h"
#include "GUI_RedSquirrelStoryCards.h"

struct ImFont;

namespace redsquirrel
{
	class RedSquirrelCoreSession;

	// The PR panel's Azure DevOps pages, drawn from the last sync's copy: Merge (one pull request's checklist,
	// reviewers, comment threads and stories) and Board (the team's stories by column). Nothing here reaches the
	// network; the header only asks the sync (Refresh, a mode) and shows how old the copy is.
	class GUI_RedSquirrelAdoViews
	{
	public:
		explicit GUI_RedSquirrelAdoViews(RedSquirrelCoreSession& session) : session(session) {}

		void SetOpenFile(std::function<void(const std::string& relPath, int line)> open) { openFile = std::move(open); }
		void SetOpenPullRequest(std::function<void(const std::string& branch)> open) { openPullRequest = std::move(open); }
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// A thread's "in the diff" link: the review panel switches to the diff and scrolls to the line.
		void SetShowInDiff(std::function<void(const std::string& relPath, int line)> show) { showInDiff = std::move(show); }
		// The diff's markers: the people's threads on each (file, line) of the branch's pull request.
		std::map<std::pair<std::string, int>, std::vector<ado::ThreadMarker>> Markers(const std::string& branch);
		// The branch checked against its story (story_check's JSON, null while it runs) and the draft button's action.
		void SetStoryCheck(std::function<const Json*(const std::string& branch)> check) { storyCheck = std::move(check); }
		void SetDraftPullRequest(std::function<void(const std::string& branch)> draft) { draftPullRequest = std::move(draft); }
		void SetOpenSymbol(std::function<void(const std::string& name)> open) { openSymbol = std::move(open); }
		// "#1145 · Motion profile - ..." for a branch: its pull request's story, else the number in its name; empty for none.
		std::string StoryLabel(const std::string& branch, std::size_t maxTitle = 48);
		void FocusThread(int threadId);
		void ScrollToStoryCheck() { scrollToStoryCheck = true; }
		void OpenStory(int workItemId) { openedItem = workItemId; }   // a story page, as from the board   // from a diff marker: the Merge page scrolls to it and outlines it
		void UseDemo(bool on);   // recorded demo replies instead of the sync: the tour, and trying it without a network
		const std::string& DemoBranch() const;
		// Whether this build has the recorded demo (CMake option REDSQUIRREL_DEMO_DATA); without it no "Try" button shows.
		static constexpr bool DemoAvailable()
		{
#ifdef REDSQUIRREL_DEMO_DATA
			return true;
#else
			return false;
#endif
		}

		void DrawMerge(const RedSquirrelTheme& theme, const std::string& branch);
		// The PR side bar's lanes from the sync's copy: Yours (pull requests you opened) and Team (the others, with
		// "you review" on the ones that name you), then the recently completed. Each is one node row; picking one
		// gives its source branch. Nothing when there is no copy. selectedBranch: the row drawn as picked.
		void DrawPullRequestLanes(const RedSquirrelTheme& theme, const std::string& selectedBranch,
			const std::function<void(const std::string& branch)>& pick);
		void DrawBoard(const RedSquirrelTheme& theme);
		// The active pull requests that are yours or name you as a reviewer, for the sessions; empty without a copy.
		std::vector<SessionSeed> SessionSeeds();
		// The number of the active pull request from this branch in the copy (or the demo); 0 when there is none.
		int PullRequestIdFor(const std::string& branch);
		// The active pull request from this branch as the PR hygiene rules read it (description, work items); known false
		// when the copy has none.
		PrData PrDataFor(const std::string& branch);

		// Where the pull requests on show come from: the recorded demo, the sync's copy (and when it was read), or none.
		enum class Source { None, Demo, Sync };
		Source PullRequestSource(std::int64_t* fetchedAt = nullptr, std::string* error = nullptr);

	private:
		std::shared_ptr<const ado::AdoSnapshot> Current();
		bool DrawHeader(const RedSquirrelTheme& theme, const ado::AdoSnapshot& snapshot);   // false: nothing to show beneath
		void DrawStory(const RedSquirrelTheme& theme, const ado::AdoSnapshot& snapshot, const ado::WorkItem& workItem);
		const std::vector<MarkdownBlock>& Parsed(const std::string& markdown);

		RedSquirrelCoreSession& session;
		std::function<void(const std::string&, int)> openFile;
		std::function<void(const std::string&)> openPullRequest;
		ImFont* codeFont = nullptr;
		std::shared_ptr<const ado::AdoSnapshot> demo;
		bool mineOnly = false;
		bool showResolved = false;
		int openedItem = 0;   // a story opened from the board or from a pull request's work items
		int focusedThread = 0;
		bool scrollToFocus = false;
		bool scrollToStoryCheck = false;
		float storyCheckTop = 0.0f;   // where the story check card began, last frame
		std::function<void(const std::string&, int)> showInDiff;
		std::function<const Json*(const std::string&)> storyCheck;
		std::function<void(const std::string&)> draftPullRequest;
		std::function<void(const std::string&)> openSymbol;
		std::map<std::string, std::vector<MarkdownBlock>> parsed;
	};
}
