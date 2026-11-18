#pragma once

// Bench (docs/plans/bench.md): one-click parallel build and test. Build in a build folder of its own, the gtest programs as N parallel
// shards (GTEST_TOTAL_SHARDS / GTEST_SHARD_INDEX, each with its own TEMP, TMP and LOCALAPPDATA outside any git repository), the
// serial-only tests alone, optional click scripts N at a time. The result is a Nightly-format report (kind "bench") with the tested
// commit, so Triage, Bisect and the Nightly summary read it unchanged.
//
// Read-only on the code: never edits sources, git or the working copy; writes only the bench build folder, temp folders and reports.
// Offline. Pure RSCore: no UI. RunBench blocks, so run it on the task hub's Background lane; every child program goes through
// settings.runner (default RunNightlyProcess), which kills the child and what it started when `cancel` is set. The UI reads
// BenchRun values (a Snapshot<BenchRun>); it never starts a process or reads a file for Bench.

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelNightly.h"
#include "RedSquirrelNightlyReal.h"

namespace redsquirrel
{
	// ---- Settings --------------------------------------------------------------------------------------------------------
	struct BenchSettings
	{
		std::filesystem::path repoRoot;          // the source tree: only read (commit, status), and the working folder of a non-cmake build line
		std::filesystem::path buildFolder;       // Bench's own build folder; never the person's
		std::filesystem::path reportFolder;      // logs/ and bench.json are made inside; the folder the Nightly store gives the report
		std::filesystem::path tempRoot;          // shard homes are made under it; empty: the system temp folder (must be outside any git repository)
		std::filesystem::path historyFile;       // per-test durations of past runs; empty: nothing is learned
		std::filesystem::path appExe;            // the app that click scripts run in
		std::string runId = "run";               // part of the temp folder names
		std::string started;                     // "2026-11-17 14:05", for the report
		std::string commit;                      // the revision tested; empty: read from repoRoot
		std::string buildCommand;                // empty: nothing to build, use what is in buildFolder
		std::vector<std::string> testPrograms = { "RSCoreTests", "RedSquirrelTests", "RedSquirrelGearRecorderTests", "DreyTests" };   // names or globs
		std::vector<NightlyExecutable> programs; // given: used as they are (tests, the stub); else searched for in buildFolder by testPrograms
		int shards = 0;                          // 0: DefaultBenchShards()
		std::string serialFilter = "SyncTest.*:LocalModelManager.*:TaskHub*";
		std::string onlyFilter;                  // a gtest filter from a My runs card: only these tests run, in the shards, with no serial lane
		std::string tier;                        // click scripts of tests/ui/suite.json up to this tier; empty and no scripts: none
		std::vector<std::string> scripts;        // names of click scripts to run
		bool scriptsOnly = false;                // a My runs click script: no unit test lanes, only the scripts lane
		int scriptParallel = 2;
		int buildTimeoutSeconds = 7200;
		int testTimeoutSeconds = 1800;
		int scriptTimeoutSeconds = 1800;
		NightlyProcessRunner runner;             // empty: RunNightlyProcess
		bool checkSource = true;                 // compare HEAD and `git status` before and after
	};

	// min(4, cores / 2), at least 1.
	int DefaultBenchShards(unsigned cores);
	// "SyncTest.*:LocalModelManager.*" -> the shard filter "-SyncTest.*:LocalModelManager.*"; empty serial filter -> "*".
	std::string BenchShardFilter(const std::string& serialFilter);
	std::string BenchSerialFilter(const std::string& serialFilter);   // trimmed, a leading '-' dropped; empty stays empty
	// What the shards run: onlyFilter when set (trimmed), else the shard filter of the serial filter. The serial lane is the serial filter, or empty when onlyFilter is set.
	std::string BenchShardFilterFor(const std::string& onlyFilter, const std::string& serialFilter);
	std::string BenchSerialFilterFor(const std::string& onlyFilter, const std::string& serialFilter);
	// Names or globs ("*Tests", "RSCore*") of the gtest programs; the files of the folder (down to `depth`), one per name, a Release folder first.
	std::vector<NightlyExecutable> BenchFindPrograms(const std::filesystem::path& folder, const std::vector<std::string>& patterns, int depth = 5);
	bool BenchGlobMatches(const std::string& pattern, const std::string& text);   // '*' and '?', case sensitive

	// ---- Where children run ------------------------------------------------------------------------------------------------
	bool BenchInsideGitRepository(const std::filesystem::path& path);   // path or an ancestor holds .git
	// The first candidate that is not inside a git repository; empty when all are.
	std::filesystem::path BenchChooseTempRoot(const std::vector<std::filesystem::path>& candidates);
	// The folders and variables of one lane: <tempRoot>/<runId>/<lane>/{tmp,appdata} are made; TEMP, TMP, TMPDIR, LOCALAPPDATA, GIT_CEILING_DIRECTORIES
	// (the run folder), and with shards > 1 GTEST_TOTAL_SHARDS and GTEST_SHARD_INDEX.
	struct BenchLaneHome
	{
		std::filesystem::path home;
		ProcessEnvironment environment;
	};
	BenchLaneHome BenchMakeLaneHome(const std::filesystem::path& tempRoot, const std::string& runId, const std::string& lane, int shards, int shardIndex);

	// ---- gtest output --------------------------------------------------------------------------------------------------------
	// Per-test results of a --gtest_output=xml file: Suite.Test; a <failure> fails it, <skipped> or status="notrun" skips it. False for text that is not it.
	bool ParseGtestXml(const std::string& text, std::vector<NightlyTest>& tests);

	// ---- The run model -------------------------------------------------------------------------------------------------------
	enum class BenchLaneState { Waiting, Running, Passed, Failed, Stopped, Skipped };
	const char* BenchLaneStateName(BenchLaneState state);   // Waiting, Running, Passed, Failed, Stopped, Skipped

	struct BenchLane
	{
		std::string id;                  // build, shard1, shard2, serial, scripts
		std::string title;               // Build, Shard 1, Serial, Scripts
		BenchLaneState state = BenchLaneState::Waiting;
		int done = 0;                    // programs (or scripts) finished
		int total = 0;
		double startOffset = 0.0;        // seconds after the run began that the lane started (a running lane is shown as now - began - startOffset)
		double seconds = 0.0;            // elapsed; final once the lane ended
		std::string note;
		std::string log;                 // relative to the report folder
	};
	struct BenchTest
	{
		std::string name;                // Suite.Test
		std::string program;             // the suite of the report: RSCoreTests
		std::string lane;                // the lane id
		NightlyTestState state = NightlyTestState::Passed;
		double seconds = 0.0;
	};
	struct BenchSuggestion
	{
		int shards = 0;                  // 0: nothing learned yet
		double testSeconds = 0.0;
		double longestSeconds = 0.0;
		std::vector<BenchTest> slow;     // seconds are the average of the past runs
		std::string text;                // "6 shards would balance 312 s of tests (longest test 9.1 s)", or empty
	};
	struct BenchRun
	{
		std::string state = "Idle";      // Idle, Running, Done, Failed, Stopped by you
		std::string message;
		std::vector<BenchLane> lanes;
		int shards = 0;
		int passed = 0;
		int failed = 0;
		int skipped = 0;
		double wallSeconds = 0.0;
		double testSeconds = 0.0;        // the sum of the test times: what one lane would take
		std::vector<BenchTest> failedTests;
		std::vector<BenchTest> slowest;  // at most 10, slowest first
		std::chrono::steady_clock::time_point began;   // set when the run starts
		std::string commit;
		bool sourceChanged = false;      // HEAD or git status differs after the run: must never be true
		int reportSeq = 0;
		std::string reportFolder;
		BenchSuggestion suggestion;
		int TestCount() const { return (passed + failed + skipped); }
	};
	// Totals, failed tests and the `limit` slowest tests of the tests; lanes and times are left alone.
	void BenchSummarize(const std::vector<BenchTest>& tests, BenchRun& run, std::size_t limit = 10);

	// ---- Learning ----------------------------------------------------------------------------------------------------------
	struct BenchHistory
	{
		std::map<std::string, std::vector<double>> samples;   // test name -> the last durations, oldest first
		static constexpr std::size_t kKeep = 8;
		void Add(const std::vector<BenchTest>& tests);
		double Average(const std::string& name) const;
	};
	std::optional<BenchHistory> BenchLoadHistory(const std::filesystem::path& file);
	bool BenchSaveHistory(const std::filesystem::path& file, const BenchHistory& history);
	BenchSuggestion BenchSuggest(const BenchHistory& history, unsigned cores);

	// ---- Running -----------------------------------------------------------------------------------------------------------
	// Called (from any lane thread, one at a time) whenever a lane or the totals change.
	using BenchPublish = std::function<void(const BenchRun&)>;
	struct BenchOutcome
	{
		BenchRun run;
		std::vector<BenchTest> tests;
		NightlyReport report;            // built, not yet saved
	};
	// Blocks. previous: the baseline report (for "new failures"), or null.
	BenchOutcome RunBench(const BenchSettings& settings, const NightlyReport* previous, const std::atomic<bool>& cancel, const BenchPublish& publish);

	// The report of a run (kind "bench", commit, steps Build / Run suites / Morning report, one suite per test program).
	NightlyReport BenchMakeReport(const BenchSettings& settings, const BenchRun& run, const std::vector<BenchTest>& tests, const NightlyReport* previous);
	// Saves it in the store, writes bench.json next to it and adds a Bench section to report.md. The folder written, or empty.
	std::filesystem::path BenchSaveReport(const NightlyStore& store, NightlyReport& report, const BenchRun& run);
	nlohmann::json BenchRunToJson(const BenchRun& run);

	// ---- Settings and the stub ---------------------------------------------------------------------------------------------
	// The Bench settings (Settings > Bench): bench_build_command (empty: nightly_build_command), bench_build_folder, bench_test_programs, bench_shards,
	// bench_serial_filter, bench_scripts (a tier, or script names), bench_script_parallel, bench_build_timeout_minutes, bench_test_timeout_minutes,
	// bench_script_timeout_minutes. `setting` answers a key (empty when unset). dataFolder: where <repo-key>/build and history.json live.
	// repoKey: a short folder name for the repository, e.g. "focus-demo-1a2b3c4d".
	std::string BenchRepoKey(const std::filesystem::path& repoRoot);
	BenchSettings ReadBenchSettings(const std::function<std::string(const char*)>& setting, const std::filesystem::path& repoRoot, const std::filesystem::path& dataFolder);

	// The scripted executor of do "bench.stub": a fake build, then 3 shards with fixed test times (12 tests, Axis.RetriggerKeepsTarget fails in shard 2,
	// Watcher.FullRescan takes 4.8 s in shard 3), no serial lane, no scripts. Git calls go to the real runner (the read-only check stays real). Each
	// phase waits `phaseSeconds` (looking at the cancel flag), so a click script can see a lane running.
	NightlyProcessRunner BenchStubRunner(double phaseSeconds);
	BenchSettings BenchStubSettings(const BenchSettings& base, const std::filesystem::path& scratchFolder, double phaseSeconds);
}
