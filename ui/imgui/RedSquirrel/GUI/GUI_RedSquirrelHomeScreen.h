#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <future>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "GUI_RedSquirrelFlowLibrary.h"
#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelTheme.h"
#include "RedSquirrelWorkState.h"

namespace redsquirrel
{
	// Home drew a card in the last frame that still waits for its data (grey bars): a script waits before it takes a golden picture.
	bool HomeCardsLoading();

	// What Offline means, said the same way on Home and by the header's Offline chip.
	inline constexpr const char* kOfflineMeaning = "Offline means no language model is connected.";
	inline constexpr const char* kOfflineExplained = "Offline means no language model is connected. Everything here comes from your local index and git. "
		"Git and Azure DevOps can still be connected (Git place \xE2\x80\xBA Overview \xE2\x80\xBA Connections, Settings \xE2\x80\xBA Connections and keys).";

	// What Home shows, gathered by the main window each frame from what the places already hold. Empty parts show an
	// empty state that says where the data comes from.
	struct HomeRepository
	{
		std::string id;
		std::string name;
		std::string detail;       // "1523 files · indexed 2026-11-11 09:30"
		std::string branch;       // the checked-out branch, known for the open repository only
		bool current = false;
		bool indexing = false;
		float progress = -1.0f;   // 0..1 while parsing; below 0 a step without a count
		std::string indexState;   // "Parsing 120 of 191 files", "Index ready", the error
		bool indexFailed = false;
	};

	struct HomeContinue
	{
		std::string sessionId;
		std::string sessionName;
		std::string sessionDetail;
		Rgba colour{};
		std::vector<std::string> tabs;     // the session's open pages, as page keys ("file:src/a.cpp", "symbol:Name")
		std::vector<RecentItem> recent;    // where the person was last, newest first
	};

	struct HomeChecks
	{
		bool run = false;           // a static run is known
		std::string started;
		std::string scope;
		std::size_t findings = 0;
		bool baseline = false;      // the checked-out branch has a baseline
		std::size_t added = 0;      // new against the baseline
		std::size_t fixed = 0;
	};

	// The Morning report card (Nightly flows): the newest report, until it is dismissed.
	struct HomeNightly
	{
		bool show = false;
		std::string overall;                    // Passed, Failed, Stopped by you
		std::string started;
		int failed = 0;
		int flaky = 0;
		std::vector<std::string> failedNames;   // up to three
		std::vector<std::string> flakyNames;
		bool caughtUp = false;
		bool running = false;                   // a newer run is on
	};

	// A Guide me route left half way in this repository.
	struct HomeGuideRoute
	{
		std::string id;
		std::string title;
		std::string progress;   // "3 of 5"
	};

	struct HomeData
	{
		std::vector<HomeRepository> repositories;
		std::string repositoryId;    // the open one; empty when none
		std::filesystem::path root;
		HomeContinue resume;
		int myPullRequests = 0;
		int reviews = 0;
		HomeChecks checks;
		HomeNightly nightly;
		std::vector<HomeGuideRoute> guide;   // routes to resume
		int agentWaiting = 0;        // commits of finished agent jobs not reviewed yet (the "Agent work" card; none: no card)
		std::string agentBranch;     // the branch of the first job with commits waiting
		bool agentHasJobs = false;   // a job exists: the card stays (without a count) so its job view is one click away
		std::vector<FlowCardInfo> recentFlows;
		std::vector<FlowCardInfo> suggestedFlows;
		// The repository's overview page from the Atlas, valid for this frame; null while it is read (cards show skeletons).
		const AtlasPage* overview = nullptr;
		std::string branchSha;       // short sha of the open branch's tip; empty when unknown
		std::string indexedAt;       // "2026-11-11 09:30"; empty when never
		int ownCommits = -1;         // commits on the open branch beyond its base; below 0 while unknown
	};

	struct HomeActions
	{
		std::function<void(const std::string&)> find;           // a class, function or file name: opens it in the Atlas
		std::function<void(const std::string&)> openRepository;  // by id
		std::function<void()> addRepository;                     // Open a folder
		std::function<void(const std::string&)> openKey;         // a page key or a recent item's key
		std::function<void(const std::string&)> resumeSession;   // by id: the session active, its tabs in Code
		std::function<bool(const RedSquirrelTheme&, const AtlasPage&)> drawLayers;   // the Atlas's dependency picture; true when a module opened
		std::function<void()> openAtlas;                         // the Atlas place
		std::function<void()> openAgentWork;                     // the agent branch's job view, commit review
		UiCall run;                                              // the rest go through the registered ui actions
	};

	// The commits that came to the base branch since the person was last here, and the modules they touched.
	struct HomeChanges
	{
		std::string base;            // "origin/main"
		std::string baseHash;
		bool firstVisit = false;     // nothing recorded yet: the next visit compares with now
		std::vector<PrCommit> commits;   // oldest first
		std::vector<std::pair<std::string, int>> modules;   // module -> files changed, most first
		std::string error;
	};
	// From git alone (a worker may call it): the base branch (origin/HEAD, origin/main, origin/master, main, master),
	// and when seenHash is a commit, seenHash..base.
	HomeChanges ReadHomeChanges(const std::filesystem::path& root, const std::string& seenHash);

	// The app's start page, shown on every launch and by the Home button: a static page, no chat. The repositories with
	// their branch and index, where the person left off, what changed on the base branch since the last visit, their
	// pull requests and reviews, the last static checks, the flows (recent runs and beta presets to try) and a row of
	// quick actions. The search stays as a jump bar. UI thread only.
	class GUI_RedSquirrelHomeScreen
	{
	public:
		void Draw(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, bool* open);
		// For the ui state: the base commits since the last visit, -1 while they are read or unknown.
		int ChangedCommits() const { return changes && changes->error.empty() && !changes->firstVisit ? static_cast<int>(changes->commits.size()) : -1; }

	private:
		void DrawHeader(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawGuide(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawAgentWork(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawStatTiles(const RedSquirrelTheme& theme, const HomeData& data, float width);
		void DrawLanguageMix(const RedSquirrelTheme& theme, const HomeData& data, float width);
		void DrawConnections(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawRecentAndHotspots(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawMainParts(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawRepositories(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawContinue(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawChanges(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawWork(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawChecks(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void DrawNightly(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions);
		void DrawFlows(const RedSquirrelTheme& theme, const HomeData& data, const HomeActions& actions, float width);
		void ReadChanges(const HomeData& data);

		std::array<char, 256> query{};
		bool focusFind = false;
		std::string quickNote;                       // why a quick action could not run
		std::string changesFor;                      // the repository the changes below were read for
		struct ChangesSlot
		{
			std::mutex mutex;
			std::optional<HomeChanges> result;   // set by the task, taken by ReadChanges
			std::uint64_t task = 0;              // the read on the task hub (its age and queue place; Retry cancels it)
		};
		std::shared_ptr<ChangesSlot> reading;     // non-null while a read is queued or running
		std::optional<HomeChanges> changes;
	};
}
