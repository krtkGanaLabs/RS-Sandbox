#pragma once

// The failure triage job (Phase 3, step 6a; docs/plans/triage.md): a Review-kind job on the Background lane that turns a failed Nightly report into one card
// per distinct failure. It reads the report folder and runs `git log`; it never writes (no worktree, no commit, no Azure DevOps post) and no model is used (the
// journal's model column says rules, 0 tokens). Its steps are fixed, so every run has the same journal:
//   1 Read the report (nightly.report)   2 Collect evidence (nightly.log)   3 Group failures (triage.group)
//   4 Check known flaky (nightly.history) 5 Suspect commits (git.log)         6 Draft bug reports (triage.draft)
// and the "Collect findings" row the runner adds. Every tool row has the class read. The result is saved in the job's folder as triage.json.

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelTriage.h"

namespace redsquirrel
{
	struct TriageJobConfig
	{
		std::filesystem::path dataFolder;     // <data>/jobs
		std::filesystem::path storeRoot;      // the Nightly reports (<data>/nightly)
		std::filesystem::path repoRoot;       // git log runs here; empty: no suspects
		std::string repositoryName;
		int reportSeq = 0;                    // 0: the newest report
		std::optional<NightlyReport> report;  // the report to triage when the caller has it in memory (no disk read at the start); else it is read from storeRoot
		std::function<int()> stepMillisNow;   // about how long each step takes (the walk's speed); empty: no pause
		std::function<void(const AgentJobMeta&)> onEnd;
	};

	struct TriageJobState;

	struct TriageJobHandle
	{
		std::string error;                    // set: no job was made
		std::string id;
		std::shared_ptr<AgentJobRun> run;
		std::shared_ptr<TriageJobState> state;
		// After the "Collect findings" row: the result, else null. A cheap pointer copy, safe on the UI thread.
		std::shared_ptr<const TriageResult> Result() const;
	};

	std::vector<std::string> TriageStepTitles();
	std::string TriageJobTitle(const std::string& reportStarted);   // "Triage Nightly 2026-11-16 02:30"
	inline constexpr const char* kTriagePreset = "agent-triage-failures";

	// The newest report that failed, or a message: "" when the report with this seq (0: the newest) failed and can be triaged.
	std::string TriageReportProblem(const std::filesystem::path& storeRoot, int reportSeq, NightlyReport* report = nullptr);

	// The job, ready to Advance on the Background lane. Nothing runs until the first step.
	TriageJobHandle MakeTriageJob(const TriageJobConfig& config);

	// <data>/jobs/<id>/triage.json
	bool TriageJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const TriageResult& result);
	std::shared_ptr<const TriageResult> TriageJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id);
}
