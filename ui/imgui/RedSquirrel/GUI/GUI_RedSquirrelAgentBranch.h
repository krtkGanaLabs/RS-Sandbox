#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The agent branch in the app (Phase 3, step 1): a Task job's own branch and worktree, the step-by-step confirm card, the commit
	// review cards (Accept, Skip, Edit message), the merge-it-yourself buttons and Discard job. Every git call runs on the Background
	// lane of the task hub; a frame only reads what the last call left behind. Nothing is merged or pushed. Plan: docs/plans/agentbranch.md.

	// The repository the jobs belong to (its folder). Loads the job records of that repository once; cheap when called again with the same folder.
	void AgentBranchSetRepository(const std::filesystem::path& repoRoot);
	// A Task job's slot on the branch page (Phase 3 step 2 runs it from the Jobs place): the record, its scripted plan and the Send to events;
	// nothing is run and no branch exists until the first step. error is set when it cannot be made.
	struct AgentBranchTask
	{
		std::string error;
		std::string name;        // <slug>-<6 hex>, the job id
		std::string branch;      // agent/<name>
		std::string repoKey;     // AgentRepoKey of the repository
		std::string packetId;
		std::filesystem::path repoRoot;
	};
	// packetOverride: the Task's own packet (a Fix this has its finding in it); null: the scripted packet of the title.
	AgentBranchTask AgentBranchCreateTask(const std::string& repositoryName, const std::string& branch, const std::string& title, int commits, const AgentPacket* packetOverride = nullptr,
		const std::string& startFrom = std::string());
	// What the confirm card's buttons do for a job that the Jobs place drives, and whether the card is hidden because the job asks something else.
	struct AgentBranchDriver
	{
		std::function<void()> proceed;   // Continue
		std::function<void()> stop;      // Stop here
		std::function<void()> proceedAuto;   // Continue in auto mode (docs/plans/automode.md); empty: the card has no such button
		// The one source of truth for the card: the job's own state (AgentConfirmCardPhase). Running: "Running step k+1 of N"; Paused:
		// "Step k of N done" with Continue and Stop here; None: no confirm card. Without a driver the record's status decides.
		std::function<AgentConfirmPhase()> phase;
	};
	void AgentBranchSetDriver(const std::string& name, AgentBranchDriver driver);
	// The next step's commit now, on the calling thread (a Background lane task): the first call makes the branch and the worktree. Returns
	// "" or why not; summary gets the commit's subject. finishAtLast false: the job does not end by itself after the last step.
	std::string AgentBranchCommitStep(const std::string& name, bool finishAtLast, std::string& summary);
	// The job ended: Done, Stopped or Failed. The commits stay for review.
	void AgentBranchEndJob(const std::string& name, const std::string& status, const std::string& error);
	// Phase 3 step 3, a tools job (its own calls write files and commit, RedSquirrelAgentTools.h): the same slot, worktree and commit cards.
	struct AgentBranchToolsRoot
	{
		std::string error;               // set when the worktree could not be made (the job fails with it)
		std::filesystem::path worktree;  // the sandbox root
		std::filesystem::path repoRoot;  // the person's folder
		std::string baseCommit;
	};
	// Makes the branch and the worktree (checks first) and remembers the person's folder as it is now. Background lane.
	AgentBranchToolsRoot AgentBranchToolsPrepare(const std::string& name);
	// git.commit: stages exactly these paths of the worktree and commits them as the next card. Returns "" or why not; commitId gets the short sha.
	std::string AgentBranchToolsCommit(const std::string& name, const std::string& subject, const std::string& body, const std::vector<std::string>& paths, std::string& commitId,
		const std::string& testsRun = std::string(), const std::string& testsResult = std::string());
	void AgentBranchToolsStep(const std::string& name, int done);   // planned steps done, for "Step k of N"
	void AgentBranchSelectJob(const std::string& name);   // the job view shows that job
	int AgentBranchJobCommits(const std::string& name);   // -1 when there is no such job
	// What a tools job's commits look like now (the cards, no git call): commits kept (not skipped) and whether any of them holds a test file.
	struct AgentBranchJobDetail
	{
		bool found = false;
		int commits = 0;
		bool hasTestFile = false;
	};
	AgentBranchJobDetail AgentBranchDetailOf(const std::string& name);
	bool AgentBranchAnyBranch();   // an agent/ branch exists for a job of this repository
	// Records left Running or Waiting for you by a closed app are marked Stopped when loaded, unless the check says the job works in this process.
	void AgentBranchSetLiveCheck(std::function<bool(const std::string&)> isLive);
	void AgentBranchShowRefusal(const std::string& text);   // shown above the job view; empty clears it
	std::filesystem::path AgentBranchRepository();          // the folder the agent jobs belong to; empty when none is open
	void AgentBranchReload();                              // read the records of the repository again (a soft restart)
	bool AgentBranchHasJobs();
	// Unreviewed commits of jobs that are over, over all jobs of the repository (Home's "N commits waiting").
	int AgentBranchWaiting();
	std::string AgentBranchWaitingName();   // the branch of the first job with commits waiting; empty when none
	void AgentBranchSelectWaiting();        // the job view shows that job
	void AgentBranchSetOpenGit(std::function<void()> open);   // "Open in Git place"
	void AgentBranchOpenGit();                                // the same button, for another card (Needs you)
	// Phase 3 step 5b: the scripted plan of a slot replaced before its first step (agent.stub_conflict), and the folders a merge flow works in.
	void AgentBranchSetPlan(const std::string& name, std::vector<AgentTaskStep> steps);
	struct AgentBranchMergeTarget
	{
		bool found = false;               // the job exists and has its worktree
		std::filesystem::path worktree;
		std::filesystem::path repoRoot;
		std::string agentBranch;
		std::string job;                  // <slug>-<id>
	};
	AgentBranchMergeTarget AgentBranchMergeTargetOf(const std::string& name);
	// The job view: Agent branch, Worktree, the confirm card, the commit cards, merge and discard. UI thread.
	// showOthers false (inside a Jobs-place job): without the list of the repository's other jobs.
	void AgentBranchDraw(const RedSquirrelTheme& theme, bool showOthers = true);
	// agent_branch, agent_worktree_*, agent_job_*, agent_review_*, agent_branch_subject_<n>, agent_commits_waiting ... for ui_state.
	Json AgentBranchStateJson();
}
