#pragma once

// The Nightly summary job (Phase 3, step 6d; docs/plans/nightlysummary.md): a Review-kind job on the Background lane that turns a Nightly report and the ones before
// it into one summary card. It reads the report folders and runs `git log`; it never writes (no worktree, no commit, no Azure DevOps post) and no model is used (the
// journal's model column says rules, 0 tokens). Its steps are fixed, so every run has the same journal:
//   1 Read the reports (nightly.report)   2 Group failures (triage.group)   3 Compare the nights (nightly.history)
//   4 Check timings (nightly.timings)     5 Count commits (git.log)          6 Write the summary (summary.write)
// and the "Collect findings" row the runner adds. Every tool row has the class read. The result is saved in the job's folder as nightlysummary.json.

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelNightlySummary.h"

namespace redsquirrel
{
	struct NightlySummaryJobConfig
	{
		std::filesystem::path dataFolder;     // <data>/jobs
		std::filesystem::path storeRoot;      // the Nightly reports (<data>/nightly)
		std::filesystem::path repoRoot;       // git log runs here; empty: the commits are not known
		std::string repositoryName;
		int reportSeq = 0;                    // 0: the newest report
		std::optional<NightlyReport> report;  // the report when the caller has it in memory; else it is read from storeRoot
		std::function<int()> stepMillisNow;   // about how long each step takes (the walk's speed); empty: no pause
		std::function<void(const AgentJobMeta&)> onEnd;
	};

	struct NightlySummaryJobState;

	struct NightlySummaryJobHandle
	{
		std::string error;                    // set: no job was made
		std::string id;
		std::shared_ptr<AgentJobRun> run;
		std::shared_ptr<NightlySummaryJobState> state;
		// After the "Collect findings" row: the result, else null. A cheap pointer copy, safe on the UI thread.
		std::shared_ptr<const NightlySummary> Result() const;
	};

	std::vector<std::string> NightlySummaryStepTitles();
	std::string NightlySummaryJobTitle(const std::string& reportStarted);   // "Nightly summary 2026-11-16 02:30"
	inline constexpr const char* kNightlySummaryPreset = "agent-nightly-summary";

	// "" when the report with this seq (0: the newest) exists, else a message. Any report can be summarized, passed or failed.
	std::string NightlySummaryReportProblem(const std::filesystem::path& storeRoot, int reportSeq, NightlyReport* report = nullptr);

	// The job, ready to Advance on the Background lane. Nothing runs until the first step.
	NightlySummaryJobHandle MakeNightlySummaryJob(const NightlySummaryJobConfig& config);

	// <data>/jobs/<id>/nightlysummary.json
	bool NightlySummaryJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const NightlySummary& result);
	std::shared_ptr<const NightlySummary> NightlySummaryJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id);
}
