#pragma once

#include <string>

#include "RedSquirrelBridge.h"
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
	JobsStartResult JobsStartStubReview(const std::string& repositoryName, const std::string& branch, const std::string& name);
	// Phase 3 step 3, do "agent.stub_tools" / "agent.stub_tools_review": a scripted job whose planned steps make tool calls through the one registry and its sandbox
	// (RedSquirrelAgentTools.h): a Task in its own worktree, or a Review with read tools only. Deterministic, no model, nothing sent anywhere.
	JobsStartResult JobsStartStubTools(const std::string& repositoryName, const std::string& branch, const std::string& name, bool review);
	void JobsSetSlow(bool slow);   // do "agent.stub_speed": each scripted step takes about 1.5 s (slow) or 0.1 s
	// The job to show in front of the list: the job view of a job just started.
	void JobsOpen(const std::string& id);
	void JobsShowList();           // place.open place=jobs
	// do "app.restart_soft": the jobs are read from disk again, the ones that were running become "Stopped (app closed)".
	void JobsRestartSoft();
	// The place's page. UI thread.
	void JobsDraw(const RedSquirrelTheme& theme);
	// jobs_*, job_*, tools_*, tool_* for ui_state.
	Json JobsStateJson();
}
