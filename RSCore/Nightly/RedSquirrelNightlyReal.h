#pragma once

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "RedSquirrelNightly.h"
#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	// The real Nightly check (docs/plans/nightly.md): the plan RunNightly runs when it is not the demo. Every child program runs through
	// one function (NightlyProcessRunner); the whole run is on the task hub's Background lane, and every child is killed when Cancel
	// sets the flag. Nothing here uses the network, pushes, or talks to Azure DevOps.
	//   Build            the installed build (nothing to do) or the configured build command, output in logs/build.log
	//   Run suites       Unit tests (gtest executables next to the build, per-test JSON, one rerun of what failed),
	//                    Click-through tests (tests/ui/suite.json by tier, each script as a child of the app), TestBench suites (rstest)
	//   Static analysis  RedSquirrelNightlyStatic.h (needs the Review module)
	//   Scale benchmark  RSScaleTests on a generated repository, off by default

	// ---- Settings ------------------------------------------------------------------------------------------------------
	struct NightlyConfig
	{
		std::string tier = "nightly";                  // the chosen tier runs its own scripts and those of the lower tiers
		bool useInstalledBuild = true;                 // false: run buildCommand first
		std::string buildCommand;                      // e.g. cmake --build build --config Release
		std::set<std::string> steps = { "unit", "ui", "testbench", "static" };   // unit, ui, testbench, static, scale
		std::filesystem::path appExe;                  // the running app: the installed build, and the program click scripts run in
		std::filesystem::path repoRoot;                // the source tree of the branch: tests/ui, tests/scale, the static analysis
		std::filesystem::path buildFolder;             // where the test executables are searched (installed: the exe's folder)
		std::filesystem::path outFolder;               // the report folder: logs/ and ui/ are made inside
		std::filesystem::path workFolder;              // fixtures of the click scripts
		std::filesystem::path testBenchConfig;         // bench.json; its folder is TestBench's data folder
		std::vector<std::string> testBenchSuites;      // empty: the suites of the session "Nightly"
		std::filesystem::path llamaFolder;             // the llama.cpp source the llama and world makers need
		std::filesystem::path gitBash;                 // empty: look for it
		std::string gtestFilter;                       // --gtest_filter of every unit test executable; empty: all tests
		std::filesystem::path previousStaticKeys;      // logs/static-keys.json of the previous report; empty or missing: no baseline yet
		int unitTimeoutSeconds = 1800;
		int buildTimeoutSeconds = 7200;
		int testBenchTimeoutSeconds = 1800;
		int scaleTimeoutSeconds = 5400;

		bool StepOn(const std::string& id) const { return steps.count(id) != 0; }
	};

	// The running program (the installed build); empty when the system does not say.
	std::filesystem::path NightlyRunningExecutable();

	// The settings text: "unit,ui,testbench" and "a, b, c".
	std::set<std::string> ParseNightlySteps(const std::string& text);
	std::string FormatNightlySteps(const std::set<std::string>& steps);
	std::vector<std::string> SplitNightlyList(const std::string& text);
	// A command line as program and arguments; "double quotes" keep a path with spaces together. Empty for an empty line.
	std::vector<std::string> SplitCommandLine(const std::string& line);
	// The folder a `cmake --build <dir> ...` line builds, or empty.
	std::filesystem::path BuildFolderOfCommand(const std::vector<std::string>& command, const std::filesystem::path& base);

	// ---- Child programs ------------------------------------------------------------------------------------------------
	using NightlyProcessRunner = std::function<ProcessResult(const std::string& program, const std::vector<std::string>& arguments,
		const std::filesystem::path& folder, std::chrono::seconds timeout, const ProcessEnvironment& environment, const std::atomic<bool>& cancel)>;
	// The default runner: RunProcess with the cancel flag (the child and what it started are killed together).
	ProcessResult RunNightlyProcess(const std::string& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder,
		std::chrono::seconds timeout, const ProcessEnvironment& environment, const std::atomic<bool>& cancel);

	// ---- Unit tests (gtest) --------------------------------------------------------------------------------------------
	// Per-test results from a gtest --gtest_output=json file: name is Suite.Test; failures fail it; SKIPPED and SUPPRESSED
	// (DISABLED_) are skipped. False for text that is not gtest JSON.
	bool ParseGtestJson(const std::string& text, std::vector<NightlyTest>& tests);
	std::string GtestFilter(const std::vector<std::string>& names);   // "A.b:C.d"
	struct NightlyExecutable
	{
		std::string name;
		std::filesystem::path path;
	};
	// The gtest executables RSCoreTests, RedSquirrelTests, RedSquirrelGearRecorderTests and DreyTests that exist, in that order (the
	// first of each name found in the folders, a Release folder first; searched down to `depth` folders).
	std::vector<NightlyExecutable> FindGtestExecutables(const std::vector<std::filesystem::path>& folders, int depth = 5);
	std::optional<std::filesystem::path> FindProgramFile(const std::string& name, const std::vector<std::filesystem::path>& folders, int depth = 5);
	// A suite for one gtest executable. run({}) runs everything; run(names) reruns just those with --gtest_filter. A crash, a timeout
	// or a missing result file is one failed test (name.crash, name.timeout), never a silent pass.
	NightlySuite MakeGtestSuite(const NightlyConfig& config, const NightlyExecutable& executable, NightlyProcessRunner runner);

	// ---- Static findings: new against the previous report -----------------------------------------------------------------
	// The step passes or fails on the findings that are new, not on the whole repository's. A finding is the same as one of the previous
	// report when rule, file and message are (the line is not part of it, so moved code is not new).
	struct NightlyFinding
	{
		std::string rule;
		std::string file;
		std::string message;
		std::string severity;     // error, warning, note
		int line = 0;
	};
	std::string NightlyFindingKey(const NightlyFinding& finding);
	struct NightlyStaticVerdict
	{
		bool baseline = false;                // no previous report with findings: this run sets the baseline
		int total = 0;
		int newErrors = 0;
		std::vector<NightlyFinding> added;    // the new findings, in the order found
	};
	// previous: the keys of the previous report (a repeated key counts that many times); nothing: no previous report.
	NightlyStaticVerdict JudgeStaticFindings(const std::vector<NightlyFinding>& current, const std::optional<std::vector<std::string>>& previous);
	// "baseline set: 12 findings" or "3 new".
	std::string StaticVerdictNote(const NightlyStaticVerdict& verdict);
	// Up to `limit` lines "file:line rule: message" of the new findings, then "... and N more" when there are more.
	std::vector<std::string> StaticVerdictDetails(const NightlyStaticVerdict& verdict, std::size_t limit = 10);
	bool WriteStaticKeys(const std::filesystem::path& file, const std::vector<NightlyFinding>& findings);
	std::optional<std::vector<std::string>> ReadStaticKeys(const std::filesystem::path& file);
	// The static-keys.json of the newest kept report that has one (reports newest first, under the store root); empty when none.
	std::filesystem::path PreviousStaticKeysFile(const std::filesystem::path& storeRoot, const std::vector<NightlyReport>& newestFirst);

	// ---- Click-through tests (tests/ui/suite.json) ---------------------------------------------------------------------
	struct UiScript
	{
		std::string name;
		std::string maker;
		std::string tier;
		int limitSeconds = 60;
		bool frozen = false;
	};
	// The scripts of the manifest; false (and why) when the text is not one. Scripts with an unknown tier are left out.
	bool ParseUiManifest(const std::string& text, std::vector<UiScript>& scripts, std::string& problem);
	// The tier and the tiers below it, in the queue's order: by maker (focus, replay, git, guidelines, llama, world), then by name.
	std::vector<UiScript> SelectUiScripts(const std::vector<UiScript>& all, const std::string& tier);
	int NightlyTierRank(const std::string& tier);   // 0 fast ... 3 nightly, -1 unknown

	struct UiShot
	{
		std::string name;
		std::string status;     // changed, new or error
		double percent = 0.0;
	};
	struct UiFailedStep
	{
		int line = 0;
		std::string step;
		std::string detail;
	};
	struct UiFreeze
	{
		double at = 0.0;
		double milliseconds = 0.0;
		std::string place;
		int line = 0;
	};
	// What the app's report.json says about one script.
	struct UiReport
	{
		int passed = 0;
		int failed = 0;
		std::vector<UiFailedStep> failedSteps;
		std::vector<UiFreeze> freezes;
		std::vector<UiShot> shots;     // golden pictures that changed or are new: these wait for approval
		int imguiErrors = 0;
	};
	bool ParseUiReport(const std::string& text, UiReport& report);

	// Fixtures. A maker is a git bash script of tests/ui (see tools/queue/suite_requests.py and docs/testing/windows-suite.md):
	//   focus        fixtures/focus_repo.sh <folder>       repository <folder>/focus-demo
	//   replay, git  fixtures/replay_repo.sh <folder>      repository <folder>/replay-demo
	//   guidelines   guidelines_repo.sh <folder>           repository <folder>
	//   world        fixtures/world_repo.sh <folder> <llama.cpp folder>    repository <folder>/world-demo
	//   llama        the llama.cpp folder itself (setting), nothing to build
	struct MakerResult
	{
		bool available = false;
		std::string reason;                    // when not available: the text after "maker <name> not available: "
		std::filesystem::path repository;
	};
	MakerResult PrepareMaker(const NightlyConfig& config, const std::string& maker, const std::string& script, const NightlyProcessRunner& runner,
		const std::atomic<bool>& cancel);
	// git bash: the setting, else Program Files\Git\bin\bash.exe on Windows, else bash on the PATH. Empty when not found.
	std::filesystem::path FindGitBash(const NightlyConfig& config);

	// ---- TestBench (beta/TestBench, rstest) ----------------------------------------------------------------------------
	struct TestBenchLine
	{
		std::string suite;
		std::string status;     // passed, failed, refused, aborted ...
		int passed = 0;
		int failed = 0;
		int skipped = 0;
		std::string reason;
	};
	// The "Name: failed · 3 passed, 1 failed, 0 skipped · reason" lines of `rstest run`.
	std::vector<TestBenchLine> ParseTestBenchOutput(const std::string& output);
	std::string NightlyTestBenchSkipReason(const NightlyConfig& config);
	std::string NightlyScaleSkipReason(const NightlyConfig& config);

	// ---- The plan ------------------------------------------------------------------------------------------------------
	// The static analysis needs the Review module; it comes in from outside so this file stays light.
	struct NightlyRealParts
	{
		NightlyStepRun staticAnalysis;     // empty: the step is off
		NightlyProcessRunner runner;       // empty: RunNightlyProcess
	};
	NightlyPlan BuildRealNightlyPlan(const NightlyConfig& config, const NightlyRealParts& parts = {});
}
