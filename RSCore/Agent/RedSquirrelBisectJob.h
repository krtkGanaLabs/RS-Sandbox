#pragma once

// The regression bisect job (Phase 3, step 6b; docs/plans/bisect.md): a Review-kind job on the Background lane that finds the first commit at which one test
// fails. It makes its own detached worktree under the app data folder (never `git bisect` in your repository; your branch, index and folder are not touched),
// checks the commits of `good..bad` out there one by one, builds, runs the one test, and halves the range itself (RedSquirrelBisect.h). Read-only: no commit,
// no push, no Azure DevOps. No model (rules; 0 tokens). Its steps are fixed, so every run has the same journal:
//   1 Read the range (git.log)   2 Check the ends (bisect.check x2)   3 Bisect (bisect.check per tried commit)   4 Summarize (bisect.summary)
// and the "Collect findings" row the runner adds. Every tool row has the class read. The result is saved in the job's folder as bisect.json.
// Build and test come in through an executor seam: the tools executor calls the read tools `build` and `tests.run` of the tool registry (limited to the worktree);
// the scripted executor (do "agent.stub_bisect") fakes only those two, from the number of the commit in src/BisectStub.cpp, so the walk is fast and deterministic.

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelBisect.h"

namespace redsquirrel
{
	struct BisectBuildResult
	{
		bool ok = false;
		bool unavailable = false;   // the build tool is not connected here: nothing can be tried
		std::string note;
	};
	enum class BisectTestOutcome { Passed, Failed, NotRun };
	struct BisectTestResult
	{
		BisectTestOutcome outcome = BisectTestOutcome::NotRun;
		bool unavailable = false;
		std::string note;
	};
	// Called on the job's thread, with the detached worktree already at `sha`.
	struct BisectExecutor
	{
		std::string name;   // "tools", "scripted"
		std::function<BisectBuildResult(const std::filesystem::path& worktree, const std::string& sha)> build;
		std::function<BisectTestResult(const std::filesystem::path& worktree, const std::string& sha, const std::string& filter)> runTest;
		// Optional: the tools executor shares this with its build settings; MakeBisectJob sets it to "the job was stopped or cancelled", so a build
		// or a test run in progress is killed at once.
		std::shared_ptr<std::function<bool()>> stopCheck;
	};

	// build and tests.run through an AgentToolSession whose sandbox root is the worktree. `tests.run` answers "passed ..." or "failed ..." as its first word; a
	// refused or "not connected here" answer means unavailable. The backend's bodies are what the app connects (none yet: the job then stops with Needs you).
	BisectExecutor BisectToolsExecutor(AgentToolBackend backend, const std::filesystem::path& personRepo);

	// The scripted oracle: commit number k is read from src/BisectStub.cpp in the worktree (0: the file is not there). The test fails from badFrom on; noBuild does not build.
	struct BisectScript
	{
		int badFrom = 7;     // 1-based commit number; 0: the test never fails
		int noBuild = 5;     // 1-based commit number; 0: all build
	};
	BisectExecutor BisectScriptedExecutor(const BisectScript& script);
	int BisectStubNumber(const std::filesystem::path& worktree);   // the k in `return k;` of src/BisectStub.cpp, 0 when absent
	std::string BisectStubSubject(int number);                      // "feat(stub): bisect change k"

	// do "agent.stub_bisect": `count` commits on a new branch, on top of baseRef, made in a temporary detached worktree (your checkout is not touched).
	// An existing branch of that name is moved (refused when you have it checked out).
	struct BisectSeed
	{
		std::string error;
		std::string branch;
		std::string base;                 // full sha of baseRef
		std::vector<std::string> shas;    // oldest first
	};
	BisectSeed BisectSeedStubRange(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot, const std::string& baseRef, const std::string& branch, int count);

	struct BisectJobConfig
	{
		std::filesystem::path dataFolder;     // the app data folder: the job's files go to <data>/jobs/<id>/, its worktree to <data>/agent/<repo-key>/bisect-<id>/
		std::filesystem::path repoRoot;       // the person's repository: only read from
		std::string repositoryName;
		std::string good;                     // sha or ref
		std::string bad;
		std::string test;                     // gtest filter
		BisectExecutor executor;
		std::function<int()> stepMillisNow;
		std::function<void(const AgentJobMeta&)> onEnd;
	};

	struct BisectJobState;

	struct BisectJobHandle
	{
		std::string error;                    // set: no job was made
		std::string id;
		std::shared_ptr<AgentJobRun> run;
		std::shared_ptr<BisectJobState> state;
		// After the "Collect findings" row: the result, else null. A cheap pointer copy, safe on the UI thread.
		std::shared_ptr<const BisectResult> Result() const;
		// After the job: your branch, HEAD and the status of your folder are what they were at the start / the worktree is gone.
		bool UserStateUnchanged() const;
		bool WorktreeRemoved() const;
	};

	inline constexpr const char* kBisectPreset = "agent-bisect-regression";
	std::vector<std::string> BisectStepTitles();
	std::string BisectJobTitle(const std::string& test);   // "Bisect Axis.RetriggerKeepsTarget"
	// "" or why a job cannot be made with these inputs (empty test, a bad filter, no repository).
	std::string BisectInputProblem(const std::filesystem::path& repoRoot, const std::string& good, const std::string& bad, const std::string& test);

	// The job, ready to Advance on the Background lane. Nothing runs until the first step.
	BisectJobHandle MakeBisectJob(const BisectJobConfig& config);

	// <data>/jobs/<id>/bisect.json
	bool BisectJobSaveResult(const std::filesystem::path& dataFolder, const std::string& id, const BisectResult& result);
	std::shared_ptr<const BisectResult> BisectJobLoadResult(const std::filesystem::path& dataFolder, const std::string& id);
}
