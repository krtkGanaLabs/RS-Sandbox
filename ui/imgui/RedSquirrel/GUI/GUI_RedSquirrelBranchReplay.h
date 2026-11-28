#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "GUI_RedSquirrelBlocks.h"
#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelRequestQueue.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelTheme.h"
#include "nlohmann/json.hpp"

struct ImFont;

namespace redsquirrel
{
	// My PRs › Update branch: replays the checked-out branch onto the latest main branch, one step at a time. Each step shows
	// its state (done, waiting for you, problem), the exact git command and what git said, both to copy. The two judgment
	// points are forms: which commits to skip (with the reasons the engine found) and, per conflicted file, which side to
	// keep. Every step that writes waits for its Confirm button; every step runs on the task hub, so Activity lists it.
	// Nothing is ever pushed: the last step shows the push command to copy.
	class GUI_RedSquirrelBranchReplay
	{
	public:
		GUI_RedSquirrelBranchReplay() = default;
		~GUI_RedSquirrelBranchReplay();
		GUI_RedSquirrelBranchReplay(const GUI_RedSquirrelBranchReplay&) = delete;
		GUI_RedSquirrelBranchReplay& operator=(const GUI_RedSquirrelBranchReplay&) = delete;

		void SetRoot(const std::filesystem::path& folder);
		void SetCodeFont(ImFont* font) { codeFont = font; }
		void SetReportsFolder(std::function<std::filesystem::path()> folder) { reportsFolder = std::move(folder); }
		// Verify's ways into the Tests place: the static checks on the branch's changes, or the integration suites.
		void SetLaunchTests(std::function<void(bool suites)> launch) { launchTests = std::move(launch); }
		// Where a connected model may propose the skips and the conflict sides; the person still confirms each. Offline none.
		struct Proposal
		{
			std::vector<std::string> skip;                 // commit hashes
			std::map<std::string, std::string> takes;      // path -> "master", "mine" or "both"
			std::string note;
		};
		void SetProposer(std::function<Proposal(const std::vector<ReplayCommit>&, const std::vector<ConflictFile>&)> propose) { proposer = std::move(propose); }

		void Draw(const RedSquirrelTheme& theme, const std::string& branch);

		// ui actions, done at the next Draw: refresh, fetch, backup [name], skip <hash>=on|off, start [branch], pick, pick_all,
		// resolve <path>=master|mine|both, mark <path>, continue, abort, verify, build, test, copy_steps, copy_steps_setup.
		void Ask(const std::string& operation, const std::string& argument = {}) { pending.push_back({ operation, argument }); }
		bool Busy() const;
		nlohmann::json StateJson() const;   // for the screen state
		std::string LastOutcome() const;
		std::size_t WaitingSteps() const;                 // steps queued behind the running one
		bool PickInProgress() const;                      // a cherry-pick stopped for a conflict
		const std::string& CurrentBranch() const;         // the branch the replay runs on

	private:
		// What the page shows; written by the hub's jobs, read by the UI, always under the mutex.
		struct View
		{
			bool loaded = false;
			std::string busy;    // the step running, empty when none
			int busyStep = -1;   // its ReplayStep, -1 for none
			ReplaySetup setup;
			std::string setupProblem;
			ReplayState state;
			bool pickInProgress = false;
			std::string currentBranch;
			std::map<int, ReplayResult> results;   // the last result per step (ReplayStep as int)
			std::vector<ReplayCommit> commits;
			std::uint64_t commitsRevision = 0;
			std::vector<ConflictFile> conflicts;
			std::string push;
			bool hasBuildResult = false;
			bool hasTestResult = false;
			ReplayResult build;
			ReplayResult tests;
			std::string outcome;   // the last thing done, for the banner
			bool outcomeOk = true;
			bool aborted = false;
			std::map<std::string, ReplayResult> fileResults;   // the last resolve or mark per conflicted path
			Proposal proposal;                                  // what a connected model proposed, applied once by the UI
			std::uint64_t proposalRevision = 0;
			std::uint64_t revision = 0;
		};
		// Runs of single command lines from a card's Run button (read-only ones and confirmed writes), by line.
		struct AdhocState
		{
			std::map<std::string, std::string> output;
			std::map<std::string, int> runs;
			std::set<std::string> running;
			std::set<std::string> wrote;
		};
		struct ConfirmChoice
		{
			const char* label = nullptr;   // null: the step has no Confirm now
			const char* operation = "";
			std::string argument;
		};
		using Work = std::function<void(BranchReplay& replay, View& view)>;
		struct Job
		{
			ReplayStep step = ReplayStep::Check;
			Work work;
		};
		struct Shared
		{
			mutable std::mutex mutex;
			View view;
			AdhocState adhoc;
			TaskId task = 0;
			RequestQueue<Job> queue;   // steps asked while one runs: started in order by StartNext, never dropped
		};
		enum class StepState { Pending, Running, Done, Waiting, Problem };

		// A step asked while another runs waits for it (a read of one kind coalesces, a write keeps its place);
		// when it cannot wait, the reason is shown on the page.
		void Launch(const std::string& title, ReplayStep step, Work work, bool write = true);
		void StartNext();
		void Start(RequestQueue<Job>::Request request);
		std::string refusal;
		double refusalAt = 0.0;
		void Do(const std::string& operation, const std::string& argument);
		void ProcessPending();
		View Snapshot() const;
		StepState StateOf(const View& view, ReplayStep step) const;
		void DrawStep(const RedSquirrelTheme& theme, const View& view, ReplayStep step);
		void DrawStepBody(const RedSquirrelTheme& theme, const View& view, ReplayStep step);
		// The fixed-height row on top of a step's card: chevron, kind icon, one-line preview, Confirm and Copy. True when the row (outside the buttons) was clicked.
		bool DrawCardHeader(const RedSquirrelTheme& theme, const View& view, ReplayStep step, bool open, const std::string& command,
			const std::string& title, const char* icon, const std::vector<HeaderChip>& chips);
		std::string ShownCommand(const View& view, ReplayStep step) const;   // what the card shows: what ran, or what will
		ConfirmChoice ConfirmOf(const View& view, ReplayStep step) const;   // the Confirm the step's header offers now
		void RequestRun(int stepIndex, const std::string& line);            // a click on a command's Run button
		void RunAdhoc(const std::string& line, bool write);                  // git for that line on the hub, output under "Output"
		void DrawCommandBlock(const RedSquirrelTheme& theme, const char* id, const std::string& commands, const std::string& output);
		void DrawCommits(const RedSquirrelTheme& theme, const View& view);
		void DrawConflicts(const RedSquirrelTheme& theme, const View& view);
		void DrawVerify(const RedSquirrelTheme& theme, const View& view);
		void DrawAbort(const RedSquirrelTheme& theme, const View& view);
		std::string Preview(const View& view, ReplayStep step) const;   // the command a step will run, before it ran
		std::string StepsMarkdown(bool withSetup) const;
		void SaveSteps(bool withSetup);

		std::shared_ptr<Shared> shared = std::make_shared<Shared>();
		std::filesystem::path root;
		std::string branchShown;
		std::vector<ReplayCommit> choice;   // the skip form, the person's copy of the commits
		std::uint64_t choiceFrom = 0;
		std::map<std::string, int> sides;   // conflicted path -> 0 master, 1 mine, 2 both
		char backupName[160] = {};
		char newBranchName[160] = {};
		std::string namesFor;   // the branch the two names were filled for
		bool confirmAbort = false;
		std::string confirmAnyway;   // the conflicted file whose Mark resolved anyway waits for its confirm
		std::map<std::filesystem::path, std::shared_ptr<Shared>> sharedByRoot;
		std::uint64_t scrolledAt = 0;   // the view's revision the page last scrolled for; after each step it shows the one that waits
		int scrollFrames = 0;           // frames left to check that the waiting step's end is in view (cards settle their size)
		std::map<int, bool> foldByPerson;   // step index -> the person's own fold choice; absent: the default (open when it needs action)
		std::map<int, bool> shownOpen;      // step index -> whether its body was drawn this frame
		int currentStep = -1;   // this frame's first step that waits, runs or has a problem
		std::string notice;     // copy and save
		int blockStep = -1;     // the step whose card is being drawn (-1: none)
		std::string askedKey;   // "<step>|<line>" of the write that waits for Run or Cancel
		std::map<std::string, int> adhocSeen;   // runs per line the page has shown
		std::vector<std::pair<std::string, std::string>> pending;
		std::vector<TaskId> launched;
		ImFont* codeFont = nullptr;
		std::function<std::filesystem::path()> reportsFolder;
		std::function<void(bool)> launchTests;
		std::function<Proposal(const std::vector<ReplayCommit>&, const std::vector<ConflictFile>&)> proposer;
		std::uint64_t proposalFrom = 0;
	};
}
