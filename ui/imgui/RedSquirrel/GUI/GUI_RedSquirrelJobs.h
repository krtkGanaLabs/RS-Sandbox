#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelBridge.h"
#include "RedSquirrelNightly.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The Jobs place (Phase 3, step 2): the agent jobs of this app, Running and Past, and one job's view with its budget bars, journal,
	// replay, escalation card, findings and commit cards. A job is a flow preset run on the Background lane (RedSquirrelAgentJobRun.h); the
	// place only reads job state on the UI thread. Nothing is pushed, merged or written to Azure DevOps. Plan: docs/plans/agentjobs.md.

	// do "agent.stub_task": options of the scripted Task job.
	struct JobsStubTask
	{
		std::string name;       // the job's title; empty: "Stub task <branch>"
		int commits = 3;
		int maxSteps = 0;       // 0: the default step budget of a Task
		int failStep = 0;       // the check of this step fails failTimes times in a row
		int failTimes = 0;
		int maxRetries = 2;
		std::string mode;       // "auto" or "step" (docs/plans/automode.md); empty: the mode switch of the Jobs place decides (it starts at the setting agent_task_mode_default)
		// Phase 3 step 5b: the flow ends with the Run flow node "Merge agent branch" (scripted build and tests, the Confirm card moves your branch).
		bool merge = false;
		bool conflict = false;   // do "agent.stub_conflict": one step on src/StubConflict.cpp and a person-side commit on the same lines (focus fixture only)
	};

	struct JobsStartResult
	{
		bool started = false;
		std::string problem;    // it could not be made at all (no repository ...)
		std::string refusal;    // refused with a reason; no job record was made
		std::string id;
	};

	// The scripted jobs, on the repository the agent branch page works on. Both run on the Background lane.
	JobsStartResult JobsStartStubTask(const std::string& repositoryName, const std::string& branch, const JobsStubTask& options);
	// do "agent.stub_dirty": appends a line to a tracked file (make) or restores it (clean) in the person's repository, so the working copy has a tracked change (untracked files do not block Confirm move). Focus fixture only; returns "" or why not.
	std::string JobsStubDirty(bool make);
	JobsStartResult JobsStartStubReview(const std::string& repositoryName, const std::string& branch, const std::string& name);
	// Phase 3 step 3, do "agent.stub_tools" / "agent.stub_tools_review": a scripted job whose planned steps make tool calls through the one registry and its sandbox
	// (RedSquirrelAgentTools.h): a Task in its own worktree, or a Review with read tools only. Deterministic, no model, nothing sent anywhere.
	JobsStartResult JobsStartStubTools(const std::string& repositoryName, const std::string& branch, const std::string& name, bool review);
	// Phase 3 step 4, the PR review job (RedSquirrelReviewJob.h): the Review job of a branch on the Background lane, read tools only, with the findings
	// card. The model slot is the review_source setting (rules: no model, 0 tokens). Nothing is changed, pushed or sent; "Fix this" on a finding starts
	// a Task job (scripted, step by step) with the finding in its packet.
	JobsStartResult JobsStartReview(const std::string& repositoryName, const std::string& branch);
	std::string JobsReviewRunningReason(const std::string& branch);   // "" or why a new review of this branch cannot start now
	// Phase 3 step 6a, the failure triage job (RedSquirrelTriageJob.h, docs/plans/triage.md): a Review-kind job on the Background lane that reads a failed
	// Nightly report and shows one card per distinct failure. Reads only; nothing is pushed, merged or sent to Azure DevOps. The window gives the Jobs place
	// what it cannot see itself: the Nightly reports, and how to open a test file and a commit.
	struct JobsTriageHooks
	{
		std::function<std::filesystem::path()> storeRoot;                       // the Nightly reports
		std::function<std::optional<NightlyReport>(int seq)> report;            // a kept report from memory (0: the newest)
		std::function<std::string()> reason;                                    // "" or why Triage failures cannot start now
		std::function<void(const std::string& path, int line)> openTest;        // the assert file in Code at its line
		std::function<std::string(const std::string& sha)> openCommit;          // the commit in the Git history; "" or why not
		std::function<bool(int seq)> openReport;                                // the Morning report page of a kept report (0: the newest); false when there is none
		std::function<std::string()> summaryReason;                             // "" or why Summarize cannot start now
	};
	void JobsSetTriageHooks(JobsTriageHooks hooks);
	JobsStartResult JobsStartTriage(const std::string& repositoryName, int reportSeq);   // 0: the newest report
	// Phase 3 step 6d, the Nightly summary job (RedSquirrelNightlySummaryJob.h, docs/plans/nightlysummary.md): a Review-kind job on the Background lane that reads a Nightly report
	// and the ones before it and shows one summary card. Reads only; nothing leaves the PC. The caller opens the job (JobsOpen). Hooks: the ones of the triage.
	JobsStartResult JobsStartNightlySummary(const std::string& repositoryName, int reportSeq);   // 0: the newest report
	// Phase 3 step 6b, the regression bisect job (RedSquirrelBisectJob.h, docs/plans/bisect.md): a Review-kind job on the Background lane that finds the first commit after
	// `good` up to `bad` (shas or refs) at which the gtest filter `test` fails, in its own detached worktree. Read only. The caller opens the job (JobsOpen).
	JobsStartResult JobsStartBisect(const std::string& repositoryName, const std::string& good, const std::string& bad, const std::string& test);
	// do "agent.stub_bisect": seeds the branch stub/bisect-range (count commits on origin/master, your checkout untouched) and arms the scripted oracle (the test fails from commit
	// badFrom on, commit noBuild does not build). Focus fixture only. The checks are made now: a problem is returned ("" when it started). The
	// commits are made on the background queue (about 40 git calls); `finished` then runs on the UI thread with the problem or "" and the new
	// commits, oldest first, once the oracle is armed.
	std::string JobsStubBisect(int count, int badFrom, int noBuild, std::function<void(const std::string& problem, const std::vector<std::string>& shas)> finished);
	void JobsSetSlow(bool slow);   // do "agent.stub_speed": each scripted step takes about 1.5 s (slow) or 0.1 s
	// The job to show in front of the list: the job view of a job just started.
	void JobsOpen(const std::string& id);
	// do "agent.stub_mcp_pending": seeds an MCP job that waits on the Confirm card of an approve-class tool and opens it.
	void JobsStubMcpPending(const std::string& tool);
	void JobsShowList();           // place.open place=jobs
	// do "app.restart_soft": the jobs are read from disk again, the ones that were running become "Stopped (app closed)".
	void JobsRestartSoft();
	// The place's page. UI thread.
	void JobsDraw(const RedSquirrelTheme& theme);
	// jobs_*, job_*, tools_*, tool_* for ui_state.
	Json JobsStateJson();
}
