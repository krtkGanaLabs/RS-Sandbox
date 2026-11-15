#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The agent branch in the app (Phase 3, step 1): a Task job's own branch and worktree, the step-by-step confirm card, the commit
	// review cards (Accept, Skip, Edit message), the merge-it-yourself buttons and Discard job. Every git call runs on the Background
	// lane of the task hub; a frame only reads what the last call left behind. Nothing is merged or pushed. Plan: docs/plans/agentbranch.md.

	// The repository the jobs belong to (its folder). Loads the job records of that repository once; cheap when called again with the same folder.
	void AgentBranchSetRepository(const std::filesystem::path& repoRoot);
	// do "agent.stub_task": the scripted Task executor on the branch page's packet. Empty when started, else why not.
	std::string AgentBranchStartStubTask(const std::string& repositoryName, const std::string& branch, int commits);
	bool AgentBranchHasJobs();
	// Unreviewed commits of jobs that are over, over all jobs of the repository (Home's "N commits waiting").
	int AgentBranchWaiting();
	std::string AgentBranchWaitingName();   // the branch of the first job with commits waiting; empty when none
	void AgentBranchSelectWaiting();        // the job view shows that job
	void AgentBranchSetOpenGit(std::function<void()> open);   // "Open in Git place"
	// The job view: Agent branch, Worktree, the confirm card, the commit cards, merge and discard. UI thread.
	void AgentBranchDraw(const RedSquirrelTheme& theme);
	// agent_branch, agent_worktree_*, agent_job_*, agent_review_*, agent_branch_subject_<n>, agent_commits_waiting ... for ui_state.
	Json AgentBranchStateJson();
}
