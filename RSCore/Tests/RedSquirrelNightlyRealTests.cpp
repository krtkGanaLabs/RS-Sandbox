#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "RedSquirrelNightlyReal.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	struct TempFolder
	{
		fs::path path = fs::temp_directory_path() / "redsquirrel_nightly_real_tests";
		TempFolder() { fs::remove_all(path); fs::create_directories(path); }
		~TempFolder() { std::error_code ignored; fs::remove_all(path, ignored); }
	};

	void Write(const fs::path& file, const std::string& text)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	std::string Read(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	}

	const char* const kGtestJson = R"({
 "tests": 5, "failures": 1, "testsuites": [
  { "name": "Axis", "tests": 3, "testsuite": [
    { "name": "Moves", "status": "RUN", "result": "COMPLETED", "time": "0.012s", "classname": "Axis" },
    { "name": "Homes", "status": "RUN", "result": "COMPLETED", "time": "0.500s", "classname": "Axis",
      "failures": [ { "failure": "Expected equality", "type": "" } ] },
    { "name": "NeedsMachine", "status": "RUN", "result": "SKIPPED", "time": "0s", "classname": "Axis" } ] },
  { "name": "Disk", "tests": 2, "testsuite": [
    { "name": "DISABLED_Slow", "status": "NOTRUN", "result": "SUPPRESSED", "time": "0s", "classname": "Disk" },
    { "name": "Reads", "status": "RUN", "result": "COMPLETED", "time": "0.001s", "classname": "Disk" } ] } ] })";

	std::string JsonFor(const std::vector<std::pair<std::string, bool>>& tests)   // name "Suite.Test", passes
	{
		nlohmann::json suites = nlohmann::json::array();
		for (const auto& [name, passes] : tests)
		{
			nlohmann::json test = { { "name", name.substr(name.find('.') + 1) }, { "status", "RUN" }, { "result", "COMPLETED" }, { "time", "0.001s" } };
			if (!passes)
				test["failures"] = nlohmann::json::array({ { { "failure", "x" } } });
			suites.push_back({ { "name", name.substr(0, name.find('.')) }, { "testsuite", nlohmann::json::array({ test }) } });
		}
		return nlohmann::json({ { "testsuites", suites } }).dump();
	}

	// A fake child program: records every call and answers by what the call is.
	struct FakeRunner
	{
		std::mutex mutex;
		std::vector<std::vector<std::string>> calls;
		std::function<ProcessResult(const std::string&, const std::vector<std::string>&)> answer;

		NightlyProcessRunner Runner()
		{
			return [this](const std::string& program, const std::vector<std::string>& arguments, const fs::path&, std::chrono::seconds,
						   const ProcessEnvironment&, const std::atomic<bool>&)
			{
				std::vector<std::string> call = { program };
				call.insert(call.end(), arguments.begin(), arguments.end());
				{
					std::lock_guard<std::mutex> lock(mutex);
					calls.push_back(call);
				}
				return answer ? answer(program, arguments) : ProcessResult{ 0, "", "", false };
			};
		}
	};

	std::string OutputFileOf(const std::vector<std::string>& arguments)
	{
		for (const std::string& argument : arguments)
			if (argument.rfind("--gtest_output=json:", 0) == 0)
				return argument.substr(20);
		return {};
	}

	bool HasArgument(const std::vector<std::string>& arguments, const std::string& wanted)
	{
		return std::find(arguments.begin(), arguments.end(), wanted) != arguments.end();
	}

	std::string ExeNameFor(const std::string& name)
	{
#ifdef _WIN32
		return name + ".exe";
#else
		return name;
#endif
	}

	NightlyConfig ConfigIn(const TempFolder& folder)
	{
		NightlyConfig config;
		config.repoRoot = folder.path / "repo";
		config.outFolder = folder.path / "out";
		config.workFolder = folder.path / "work";
		config.buildFolder = folder.path / "build";
		config.appExe = folder.path / "build" / ExeNameFor("RedSquirrelApp");
		fs::create_directories(config.repoRoot);
		fs::create_directories(config.buildFolder);
		return config;
	}
}

// ---- Parsing ---------------------------------------------------------------------------------------------------------
TEST(NightlyRealParse, GtestJsonGivesPerTestResults)
{
	std::vector<NightlyTest> tests;
	ASSERT_TRUE(ParseGtestJson(kGtestJson, tests));
	ASSERT_EQ(tests.size(), 5u);
	EXPECT_EQ(tests[0].name, "Axis.Moves");
	EXPECT_EQ(tests[0].state, NightlyTestState::Passed);
	EXPECT_NEAR(tests[0].seconds, 0.012, 1e-9);
	EXPECT_EQ(tests[1].name, "Axis.Homes");
	EXPECT_EQ(tests[1].state, NightlyTestState::Failed);
	EXPECT_EQ(tests[2].state, NightlyTestState::Skipped);
	EXPECT_EQ(tests[3].state, NightlyTestState::Skipped);   // DISABLED_
	EXPECT_EQ(tests[4].name, "Disk.Reads");
	EXPECT_EQ(tests[4].state, NightlyTestState::Passed);
	std::vector<NightlyTest> none;
	EXPECT_FALSE(ParseGtestJson("not json", none));
	EXPECT_FALSE(ParseGtestJson("{}", none));
	EXPECT_EQ(GtestFilter({ "A.b", "C.d" }), "A.b:C.d");
}

TEST(NightlyRealParse, SuiteJsonTierSelectionIncludesTheLowerTiers)
{
	const std::string manifest = R"({ "scripts": [
	  { "name": "zeta", "maker": "world", "tier": "nightly", "limit": 900, "frozen": true },
	  { "name": "home", "maker": "llama", "tier": "fast", "limit": 60 },
	  { "name": "agit", "maker": "focus", "tier": "merge", "limit": 60 },
	  { "name": "actions", "maker": "llama", "tier": "full", "limit": 120 },
	  { "name": "odd", "maker": "llama", "tier": "weekly", "limit": 60 },
	  { "name": "alpha", "maker": "focus", "tier": "fast", "limit": 30 } ] })";
	std::vector<UiScript> all;
	std::string problem;
	ASSERT_TRUE(ParseUiManifest(manifest, all, problem));
	EXPECT_EQ(all.size(), 5u);   // the script with an unknown tier is left out
	const auto names = [&all](const std::string& tier)
	{
		std::string text;
		for (const UiScript& script : SelectUiScripts(all, tier))
			text += (text.empty() ? "" : ",") + script.name;
		return text;
	};
	EXPECT_EQ(names("fast"), "alpha,home");                           // by maker (focus, llama), then name
	EXPECT_EQ(names("merge"), "agit,alpha,home");
	EXPECT_EQ(names("full"), "agit,alpha,actions,home");
	EXPECT_EQ(names("nightly"), "agit,alpha,actions,home,zeta");     // nightly is everything
	EXPECT_EQ(names("bogus"), names("nightly"));                      // an unknown tier is the whole suite, never less
	EXPECT_EQ(SelectUiScripts(all, "nightly").back().limitSeconds, 900);
	EXPECT_FALSE(ParseUiManifest("[]", all, problem));
	EXPECT_FALSE(problem.empty());
}

TEST(NightlyRealParse, UiReportCountsFreezesAndPicturesAwaitingApproval)
{
	const std::string text = R"({ "script": "home.rsui", "passed": 7, "failed": 2,
	  "steps": [ { "line": 5, "step": "click \"Git\"", "passed": true, "detail": "" },
	             { "line": 9, "step": "expect text \"Clean\"", "passed": false, "detail": "not found" },
	             { "line": 12, "step": "expect screenshot \"start\"", "passed": false, "detail": "CHANGED: 3% differ" } ],
	  "freezes": [ { "at": 12.5, "milliseconds": 1400.0, "place": "Atlas", "wait": "", "wait_milliseconds": 0, "line": 9 } ],
	  "imgui_errors": [ { "window": "x", "message": "m", "line": 3, "count": 1 } ],
	  "screenshots_changed": [ { "name": "start", "status": "changed", "percent": 3.25, "detail": "", "files": [] },
	                           { "name": "fresh", "status": "new", "percent": 0, "detail": "", "files": [] } ] })";
	UiReport report;
	ASSERT_TRUE(ParseUiReport(text, report));
	EXPECT_EQ(report.passed, 7);
	EXPECT_EQ(report.failed, 2);
	ASSERT_EQ(report.failedSteps.size(), 2u);
	EXPECT_EQ(report.failedSteps[0].line, 9);
	ASSERT_EQ(report.freezes.size(), 1u);
	EXPECT_EQ(report.freezes[0].place, "Atlas");
	EXPECT_EQ(report.imguiErrors, 1);
	ASSERT_EQ(report.shots.size(), 2u);
	EXPECT_EQ(report.shots[0].status, "changed");
	EXPECT_EQ(report.shots[1].status, "new");
	UiReport broken;
	EXPECT_FALSE(ParseUiReport("# not json", broken));
}

TEST(NightlyRealParse, SettingsAndCommandText)
{
	EXPECT_EQ(FormatNightlySteps(ParseNightlySteps("Static, UI,bogus,unit")), "unit,ui,static");
	EXPECT_TRUE(ParseNightlySteps("").empty());
	const std::string absolute = ToUtf8(fs::temp_directory_path() / "my build" / "x64");
	const std::vector<std::string> command = SplitCommandLine("cmake --build \"" + absolute + "\" --config Release");
	ASSERT_EQ(command.size(), 5u);
	EXPECT_EQ(command[2], absolute);
	EXPECT_TRUE(SplitCommandLine("   ").empty());
	EXPECT_EQ(BuildFolderOfCommand(command, "base"), FromUtf8(absolute));
	EXPECT_EQ(BuildFolderOfCommand(SplitCommandLine("cmake --build out/build"), fs::path("base")), fs::path("base") / "out/build");
	EXPECT_TRUE(BuildFolderOfCommand(SplitCommandLine("make all"), "base").empty());
	const std::vector<TestBenchLine> lines = ParseTestBenchOutput(
		"UI smoke: failed \xC2\xB7 3 passed, 1 failed, 2 skipped \xC2\xB7 one test failed\n  /runs/a/report.md\n"
		"Draft suite: refused \xC2\xB7 0 passed, 0 failed, 0 skipped \xC2\xB7 the suite is a draft: a person approves it first (rstest approve)\n");
	ASSERT_EQ(lines.size(), 2u);
	EXPECT_EQ(lines[0].suite, "UI smoke");
	EXPECT_EQ(lines[0].status, "failed");
	EXPECT_EQ(lines[0].passed, 3);
	EXPECT_EQ(lines[0].failed, 1);
	EXPECT_EQ(lines[0].skipped, 2);
	EXPECT_EQ(lines[1].status, "refused");
	EXPECT_NE(lines[1].reason.find("approve"), std::string::npos);
}

// ---- Unit tests: rerun and flaky --------------------------------------------------------------------------------------
TEST(NightlyRealUnit, AFailedTestIsRerunOnceByNameAndFlakyWhenItPasses)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	FakeRunner fake;
	fake.answer = [](const std::string&, const std::vector<std::string>& arguments)
	{
		bool rerun = false;
		for (const std::string& argument : arguments)
			rerun = rerun || argument.rfind("--gtest_filter=", 0) == 0;
		Write(OutputFileOf(arguments), JsonFor(rerun ? std::vector<std::pair<std::string, bool>>{ { "Disk.Reads", true } }
												  : std::vector<std::pair<std::string, bool>>{ { "Axis.Moves", true }, { "Disk.Reads", false }, { "Axis.Homes", false } }));
		return ProcessResult{ rerun ? 0 : 1, "", "", false };
	};
	NightlyPlan plan;
	plan.suites.push_back(MakeGtestSuite(config, { "RSCoreTests", folder.path / "build" / "RSCoreTests" }, fake.Runner()));
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_EQ(report.suites[0].passed, 1);
	EXPECT_EQ(report.suites[0].flaky, 1);       // Disk.Reads failed, then passed
	EXPECT_EQ(report.suites[0].failed, 1);      // Axis.Homes is not in the rerun's answer, so it stays failed
	ASSERT_EQ(report.flaky.size(), 1u);
	EXPECT_EQ(report.flaky[0].name, "Disk.Reads");
	ASSERT_EQ(report.failed.size(), 1u);
	EXPECT_EQ(report.failed[0].name, "Axis.Homes");
	EXPECT_EQ(report.overall, kNightlyFailed);
	ASSERT_EQ(fake.calls.size(), 2u);           // one run, one rerun
	EXPECT_TRUE(HasArgument(fake.calls[1], "--gtest_filter=Axis.Homes:Disk.Reads") || HasArgument(fake.calls[1], "--gtest_filter=Disk.Reads:Axis.Homes"));
	EXPECT_EQ(report.suites[0].log, "logs/unit-RSCoreTests.log");
	EXPECT_TRUE(fs::exists(config.outFolder / "logs" / "unit-RSCoreTests.log"));
	ASSERT_EQ(report.steps[1].parts.size(), 1u);
	EXPECT_EQ(report.steps[1].parts[0].title, "Unit tests");
	EXPECT_EQ(report.steps[1].parts[0].state, "failed");
}

TEST(NightlyRealUnit, ACrashOrATimeoutIsAFailedTestNeverASilentPass)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	FakeRunner fake;
	int calls = 0;
	fake.answer = [&calls](const std::string&, const std::vector<std::string>&)
	{
		++calls;
		return ProcessResult{ -1073741819, "", "access violation", false };   // no JSON file was written
	};
	NightlyPlan plan;
	plan.suites.push_back(MakeGtestSuite(config, { "RedSquirrelTests", folder.path / "build" / "RedSquirrelTests" }, fake.Runner()));
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	ASSERT_EQ(report.failed.size(), 1u);
	EXPECT_EQ(report.failed[0].name, "RedSquirrelTests.crash");
	EXPECT_EQ(calls, 1);   // a crash is not rerun by name
	EXPECT_EQ(report.overall, kNightlyFailed);
}

TEST(NightlyRealUnit, FindsTheExecutablesThatExistInOrderAndPrefersRelease)
{
	TempFolder folder;
	Write(folder.path / "b" / "RSCore" / "Debug" / ExeNameFor("RSCoreTests"), "x");
	Write(folder.path / "b" / "RSCore" / "Release" / ExeNameFor("RSCoreTests"), "x");
	Write(folder.path / "b" / "ui" / ExeNameFor("RedSquirrelGearRecorderTests"), "x");
	Write(folder.path / "b" / "CMakeFiles" / "deep" / ExeNameFor("DreyTests"), "x");   // build bookkeeping is not searched
	const std::vector<NightlyExecutable> found = FindGtestExecutables({ folder.path / "b" }, 5);
	ASSERT_EQ(found.size(), 2u);
	EXPECT_EQ(found[0].name, "RSCoreTests");
	EXPECT_NE(found[0].path.string().find("Release"), std::string::npos);
	EXPECT_EQ(found[1].name, "RedSquirrelGearRecorderTests");
	EXPECT_FALSE(FindProgramFile("RedSquirrelTests", { folder.path / "b" }).has_value());
}

// ---- Skip reasons -----------------------------------------------------------------------------------------------------
TEST(NightlyRealSkip, AMakerThatCannotBePreparedSkipsTheScriptWithItsName)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "ui" };
	config.gitBash = folder.path / "no" / "bash";   // not there
	Write(config.repoRoot / "tests" / "ui" / "suite.json", R"({ "scripts": [
	  { "name": "agit", "maker": "focus", "tier": "merge", "limit": 60 },
	  { "name": "home", "maker": "llama", "tier": "fast", "limit": 60 } ] })");
	Write(config.repoRoot / "tests" / "ui" / "fixtures" / "focus_repo.sh", "#!/bin/bash\n");
	Write(config.repoRoot / "tests" / "ui" / "agit.rsui", "wait 1\n");
	Write(config.repoRoot / "tests" / "ui" / "home.rsui", "wait 1\n");
	Write(config.appExe, "app");
	FakeRunner fake;
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	const NightlyPlan plan = BuildRealNightlyPlan(config, parts);
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 2u);
	EXPECT_EQ(report.suites[0].name, "ui/agit");
	EXPECT_EQ(report.suites[0].skipReason.rfind("maker focus not available: git bash not found", 0), 0u);
	EXPECT_EQ(report.suites[0].skipped, 1);
	EXPECT_EQ(report.suites[1].skipReason, "maker llama not available: set the llama.cpp folder in the Nightly settings");
	EXPECT_TRUE(fake.calls.empty());            // nothing ran: not a silent pass, not a failure
	EXPECT_TRUE(report.failed.empty());
	EXPECT_EQ(report.overall, kNightlyPassed);
	ASSERT_EQ(report.steps[1].parts.size(), 1u);
	EXPECT_EQ(report.steps[1].parts[0].state, "skipped");
	EXPECT_NE(report.steps[1].parts[0].note.find("maker focus not available"), std::string::npos);
}

TEST(NightlyRealSkip, TestBenchWithoutAConfigIsSkippedWithTheReason)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "testbench" };
	NightlyPlan plan = BuildRealNightlyPlan(config);
	std::atomic<bool> cancel{ false };
	NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
#ifdef REDSQUIRREL_WITH_TESTBENCH
	EXPECT_EQ(report.suites[0].skipReason.rfind("TestBench not set up: no bench config", 0), 0u);
#else
	EXPECT_EQ(report.suites[0].skipReason, "TestBench is not in this build");
#endif
	EXPECT_EQ(report.steps[1].parts[0].title, "TestBench suites");
	EXPECT_EQ(report.steps[1].parts[0].state, "skipped");
	EXPECT_EQ(report.overall, kNightlyPassed);

	config.testBenchConfig = folder.path / "bench" / "bench.json";   // set, but there is no such file
#ifdef REDSQUIRREL_WITH_TESTBENCH
	EXPECT_NE(NightlyTestBenchSkipReason(config).find("not found"), std::string::npos);
	Write(config.testBenchConfig, "{}");
	EXPECT_NE(NightlyTestBenchSkipReason(config).find("rstest not found"), std::string::npos);
	Write(config.buildFolder / ExeNameFor("rstest"), "x");
	EXPECT_EQ(NightlyTestBenchSkipReason(config), "");
#else
	// Without TestBench the step is never run, even with a config and an rstest next to the build.
	Write(config.testBenchConfig, "{}");
	Write(config.buildFolder / ExeNameFor("rstest"), "x");
	EXPECT_EQ(NightlyTestBenchSkipReason(config), "TestBench is not in this build");
#endif
}

#ifdef REDSQUIRREL_WITH_TESTBENCH
TEST(NightlyRealSkip, ATestBenchSuiteThatIsADraftWaitsForApproval)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "testbench" };
	config.testBenchConfig = folder.path / "bench" / "bench.json";
	config.testBenchSuites = { "Draft suite" };
	Write(config.testBenchConfig, "{}");
	Write(config.buildFolder / ExeNameFor("rstest"), "x");
	FakeRunner fake;
	fake.answer = [](const std::string&, const std::vector<std::string>&)
	{
		return ProcessResult{ 2, "Draft suite: refused \xC2\xB7 0 passed, 0 failed, 0 skipped \xC2\xB7 the suite is a draft: a person approves it first (rstest approve)\n", "", false };
	};
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config, parts), nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_TRUE(report.suites[0].waiting);
	EXPECT_EQ(report.suites[0].skipReason.rfind("waiting for approval", 0), 0u);
	ASSERT_EQ(fake.calls.size(), 1u);
	EXPECT_TRUE(HasArgument(fake.calls[0], "Draft suite"));
	EXPECT_EQ(report.overall, kNightlyPassed);
}
#endif

TEST(NightlyRealSkip, TheScaleStepNamesWhatIsMissing)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	EXPECT_NE(NightlyScaleSkipReason(config).find("gen_scale_repo.py"), std::string::npos);
	Write(config.repoRoot / "tests" / "scale" / "gen_scale_repo.py", "#");
	EXPECT_NE(NightlyScaleSkipReason(config).find("RSScaleTests"), std::string::npos);
	config.steps = { "scale" };
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config), nullptr, cancel, {});
	EXPECT_EQ(report.steps[3].state, "skipped");
	EXPECT_NE(report.steps[3].note.find("RSScaleTests"), std::string::npos);
	EXPECT_EQ(report.overall, kNightlyPassed);
	// Off by default.
	EXPECT_FALSE(NightlyConfig().StepOn("scale"));
}

TEST(NightlyRealBuild, AFailedBuildSkipsTheSuitesWithItsReasonAndFailsTheNight)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.useInstalledBuild = false;
	config.buildCommand = "cmake --build \"" + ToUtf8(config.buildFolder) + "\" --config Release";
	config.steps = { "unit" };
	FakeRunner fake;
	fake.answer = [](const std::string& program, const std::vector<std::string>&)
	{
		return program == "cmake" ? ProcessResult{ 2, "compiling\n", "error C2065", false } : ProcessResult{ 0, "", "", false };
	};
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config, parts), nullptr, cancel, {});
	EXPECT_EQ(report.steps[0].state, "failed");
	EXPECT_EQ(report.steps[0].log, "logs/build.log");
	EXPECT_NE(Read(config.outFolder / "logs" / "build.log").find("error C2065"), std::string::npos);
	for (const NightlySuiteReport& suite : report.suites)
		EXPECT_EQ(suite.skipReason, "build failed") << suite.name;
	EXPECT_EQ(fake.calls.size(), 1u);   // nothing but the build ran
	EXPECT_EQ(report.overall, kNightlyFailed);
	EXPECT_EQ(report.steps.back().title, "Morning report");
	EXPECT_EQ(report.steps.back().state, "passed");
}

// ---- Click scripts as children ----------------------------------------------------------------------------------------
TEST(NightlyRealUi, AScriptRunsAsAChildOfTheAppAndItsReportDecides)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "ui" };
	config.llamaFolder = folder.path / "llama.cpp";
	fs::create_directories(config.llamaFolder);
	Write(config.repoRoot / "tests" / "ui" / "suite.json", R"({ "scripts": [ { "name": "home", "maker": "llama", "tier": "fast", "limit": 77 } ] })");
	Write(config.repoRoot / "tests" / "ui" / "home.rsui", "wait 1\n");
	Write(config.appExe, "app");
	FakeRunner fake;
	std::vector<std::string> seen;
	fake.answer = [&seen](const std::string&, const std::vector<std::string>& arguments)
	{
		seen = arguments;
		std::string shots;
		for (std::size_t index = 0; index + 1 < arguments.size(); ++index)
			if (arguments[index] == "--shots")
				shots = arguments[index + 1];
		Write(fs::path(shots) / "report.json", R"({ "passed": 4, "failed": 1,
		  "steps": [ { "line": 8, "step": "expect text \"x\"", "passed": false, "detail": "no" } ],
		  "freezes": [ { "at": 15.0, "milliseconds": 1200.0, "place": "Atlas", "line": 8 } ],
		  "screenshots_changed": [ { "name": "start", "status": "changed", "percent": 2.5 } ] })");
		return ProcessResult{ 1, "", "", false };
	};
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config, parts), nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_EQ(report.suites[0].passed, 4);
	EXPECT_EQ(report.suites[0].failed, 2);   // the failed step and the freeze
	EXPECT_TRUE(HasArgument(seen, "--script"));
	EXPECT_TRUE(HasArgument(seen, "--shots"));
	EXPECT_TRUE(HasArgument(seen, "--repo"));
	EXPECT_TRUE(HasArgument(seen, ToUtf8(config.llamaFolder)));
	EXPECT_EQ(fake.calls.size(), 2u);        // a failed click script is rerun once, whole, and failed again
	EXPECT_EQ(report.suites[0].rerunLog, "logs/ui-home-rerun.log");
	ASSERT_EQ(report.freezes.size(), 1u);
	EXPECT_NE(report.freezes[0].find("ui/home"), std::string::npos);
	ASSERT_EQ(report.screenshots.size(), 1u);
	EXPECT_NE(report.screenshots[0].find("start: changed"), std::string::npos);
	EXPECT_EQ(report.overall, kNightlyFailed);
}

TEST(NightlyRealUi, AClickScriptThatFailsThenPassesOnRerunIsFlakyWithBothLogs)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "ui" };
	config.llamaFolder = folder.path / "llama.cpp";
	fs::create_directories(config.llamaFolder);
	Write(config.repoRoot / "tests" / "ui" / "suite.json", R"({ "scripts": [ { "name": "home", "maker": "llama", "tier": "fast", "limit": 77 } ] })");
	Write(config.repoRoot / "tests" / "ui" / "home.rsui", "wait 1\n");
	Write(config.appExe, "app");
	FakeRunner fake;
	std::vector<std::string> shotsFolders;
	fake.answer = [&shotsFolders](const std::string&, const std::vector<std::string>& arguments)
	{
		std::string shots;
		for (std::size_t index = 0; index + 1 < arguments.size(); ++index)
			if (arguments[index] == "--shots")
				shots = arguments[index + 1];
		shotsFolders.push_back(shots);
		const bool first = shotsFolders.size() == 1;
		Write(fs::path(shots) / "report.json", first ? R"({ "passed": 4, "failed": 0, "freezes": [ { "at": 15.0, "milliseconds": 420.0, "place": "capture screenshot", "line": 8 } ] })"
													 : R"({ "passed": 5, "failed": 0 })");
		return ProcessResult{ 0, "", "", false };
	};
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config, parts), nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_EQ(fake.calls.size(), 2u);
	ASSERT_EQ(shotsFolders.size(), 2u);
	EXPECT_NE(shotsFolders[0], shotsFolders[1]);                       // the rerun has its own shots folder
	EXPECT_NE(shotsFolders[1].find("home-rerun"), std::string::npos);
	EXPECT_EQ(report.suites[0].failed, 0);
	EXPECT_EQ(report.suites[0].flaky, 1);
	ASSERT_EQ(report.flaky.size(), 1u);
	EXPECT_EQ(report.flaky[0].name, "freezes: 1");                      // the first failure's reason
	EXPECT_TRUE(report.failed.empty());
	EXPECT_EQ(report.suites[0].log, "logs/ui-home.log");
	EXPECT_EQ(report.suites[0].rerunLog, "logs/ui-home-rerun.log");
	EXPECT_TRUE(fs::exists(config.outFolder / "logs" / "ui-home.log"));
	EXPECT_TRUE(fs::exists(config.outFolder / "logs" / "ui-home-rerun.log"));
	EXPECT_NE(report.overall, kNightlyFailed);
}

TEST(NightlyRealUnit, AnExecutableWhoseFilterMatchesNoTestIsSkippedNotPassed)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.gtestFilter = "Nightly*";
	FakeRunner fake;
	fake.answer = [](const std::string&, const std::vector<std::string>& arguments)
	{
		Write(OutputFileOf(arguments), JsonFor({}));
		return ProcessResult{ 0, "", "", false };
	};
	NightlyPlan plan;
	plan.suites.push_back(MakeGtestSuite(config, { "RedSquirrelTests", folder.path / "build" / "RedSquirrelTests" }, fake.Runner()));
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_EQ(report.suites[0].skipReason, "no test matches the filter Nightly*");
	EXPECT_EQ(report.suites[0].skipped, 1);
	EXPECT_EQ(report.suites[0].passed, 0);
	EXPECT_EQ(report.suites[0].failed, 0);
	EXPECT_EQ(fake.calls.size(), 1u);
	// Without a filter an empty executable is not called a skip for a filter.
	config.gtestFilter.clear();
	NightlyPlan other;
	other.suites.push_back(MakeGtestSuite(config, { "RedSquirrelTests", folder.path / "build" / "RedSquirrelTests" }, fake.Runner()));
	const NightlyReport again = RunNightly(other, nullptr, cancel, {});
	EXPECT_TRUE(again.suites[0].skipReason.empty());
}

TEST(NightlyRealUi, ANonZeroExitWithoutAReportFailsTheScript)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.steps = { "ui" };
	config.llamaFolder = folder.path / "llama.cpp";
	fs::create_directories(config.llamaFolder);
	Write(config.repoRoot / "tests" / "ui" / "suite.json", R"({ "scripts": [ { "name": "home", "maker": "llama", "tier": "fast", "limit": 5 } ] })");
	Write(config.repoRoot / "tests" / "ui" / "home.rsui", "wait 1\n");
	Write(config.appExe, "app");
	FakeRunner fake;
	fake.answer = [](const std::string&, const std::vector<std::string>&) { return ProcessResult{ 3, "", "crash", false }; };
	NightlyRealParts parts;
	parts.runner = fake.Runner();
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(BuildRealNightlyPlan(config, parts), nullptr, cancel, {});
	ASSERT_EQ(report.failed.size(), 1u);
	EXPECT_NE(report.failed[0].name.find("no report"), std::string::npos);
}

// ---- Cancel kills the child -------------------------------------------------------------------------------------------
TEST(NightlyRealCancel, CancelKillsTheRunningChildAndTheMorningReportStillRuns)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	config.useInstalledBuild = false;
	config.buildCommand = "cmake -E sleep 60";
	config.steps = { "unit" };
	const NightlyPlan plan = BuildRealNightlyPlan(config);   // the real runner: a real child
	std::atomic<bool> cancel{ false };
	std::thread stopper([&cancel] { std::this_thread::sleep_for(std::chrono::milliseconds(700)); cancel = true; });
	const auto start = std::chrono::steady_clock::now();
	const NightlyReport report = RunNightly(plan, nullptr, cancel, {});
	stopper.join();
	const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	EXPECT_LT(seconds, 20.0) << "the 60 s child was not killed";
	EXPECT_EQ(report.overall, kNightlyStopped);
	EXPECT_EQ(report.steps[0].state, "stopped");
	EXPECT_EQ(report.steps.back().title, "Morning report");
	EXPECT_EQ(report.steps.back().state, "passed");
}

TEST(NightlyRealCancel, TheDefaultRunnerReturnsAtOnceWhenTheFlagIsSet)
{
	std::atomic<bool> cancel{ false };
	std::thread stopper([&cancel] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); cancel = true; });
	const auto start = std::chrono::steady_clock::now();
	const ProcessResult result = RunNightlyProcess("cmake", { "-E", "sleep", "60" }, {}, std::chrono::seconds(120), {}, cancel);
	stopper.join();
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 15.0);
	EXPECT_FALSE(result.Succeeded());
}

// ---- Files ------------------------------------------------------------------------------------------------------------
TEST(NightlyRealReport, PartsLogsAndSkipReasonsSurviveTheJsonFileAndTheLogsFolderBecomesTheReportFolder)
{
	TempFolder folder;
	NightlyReport report;
	report.started = "2026-11-16 02:30";
	report.overall = kNightlyPassed;
	NightlyStepReport step;
	step.id = "suites";
	step.title = "Run suites";
	step.state = "passed";
	NightlyStepReport part;
	part.id = "ui";
	part.title = "Click-through tests";
	part.state = "skipped";
	part.note = "maker world not available: git bash not found";
	step.parts.push_back(part);
	step.log = "logs/x.log";
	report.steps.push_back(step);
	NightlySuiteReport suite;
	suite.name = "ui/analysis";
	suite.part = "ui";
	suite.skipped = 1;
	suite.skipReason = "maker world not available: git bash not found";
	suite.log = "logs/ui-analysis.log";
	report.suites.push_back(suite);
	const NightlyStore store(folder.path / "nightly");
	Write(folder.path / "nightly" / "2026-11-16_0230" / "logs" / "build.log", "log");   // the run wrote its logs first
	ASSERT_FALSE(store.Save(report).empty());
	EXPECT_EQ(report.folder, "2026-11-16_0230");   // not 2026-11-16_0230-2
	EXPECT_TRUE(fs::exists(folder.path / "nightly" / "2026-11-16_0230" / "logs" / "build.log"));
	const std::vector<NightlyReport> loaded = store.Load();
	ASSERT_EQ(loaded.size(), 1u);
	ASSERT_EQ(loaded[0].steps[0].parts.size(), 1u);
	EXPECT_EQ(loaded[0].steps[0].parts[0].note, part.note);
	EXPECT_EQ(loaded[0].steps[0].log, "logs/x.log");
	EXPECT_EQ(loaded[0].suites[0].skipReason, suite.skipReason);
	EXPECT_EQ(loaded[0].suites[0].log, "logs/ui-analysis.log");
	const std::string markdown = NightlyReportToMarkdown(loaded[0]);
	EXPECT_NE(markdown.find("skipped: maker world not available"), std::string::npos);
	EXPECT_NE(markdown.find("logs/ui-analysis.log"), std::string::npos);
}

// ---- gtest filter and new static findings ---------------------------------------------------------------------------------
TEST(NightlyRealUnit, TheConfiguredFilterIsPassedToEveryRunAndEmptyPassesNone)
{
	TempFolder folder;
	NightlyConfig config = ConfigIn(folder);
	FakeRunner fake;
	fake.answer = [](const std::string&, const std::vector<std::string>& arguments)
	{
		Write(OutputFileOf(arguments), JsonFor({ { "Nightly.A", true } }));
		return ProcessResult{ 0, "", "", false };
	};
	std::atomic<bool> cancel{ false };
	const NightlyExecutable executable = { "RSCoreTests", folder.path / "build" / "RSCoreTests" };

	config.gtestFilter = "Nightly*";
	MakeGtestSuite(config, executable, fake.Runner()).run({}, cancel);
	ASSERT_EQ(fake.calls.size(), 1u);
	EXPECT_TRUE(HasArgument(fake.calls[0], "--gtest_filter=Nightly*"));

	config.gtestFilter.clear();
	MakeGtestSuite(config, executable, fake.Runner()).run({}, cancel);
	ASSERT_EQ(fake.calls.size(), 2u);
	for (const std::string& argument : fake.calls[1])
		EXPECT_NE(argument.rfind("--gtest_filter=", 0), 0u);
}

namespace
{
	NightlyFinding Finding(const std::string& file, int line, const std::string& message, const std::string& severity = "warning")
	{
		return { "rule-1", file, message, severity, line };
	}

	std::vector<std::string> KeysOf(const std::vector<NightlyFinding>& findings)
	{
		std::vector<std::string> keys;
		for (const NightlyFinding& finding : findings)
			keys.push_back(NightlyFindingKey(finding));
		return keys;
	}
}

TEST(NightlyRealStatic, TheFirstRunSetsTheBaselineAndPasses)
{
	const NightlyStaticVerdict verdict = JudgeStaticFindings({ Finding("a.cpp", 1, "x", "error"), Finding("b.cpp", 2, "y") }, std::nullopt);
	EXPECT_TRUE(verdict.baseline);
	EXPECT_EQ(verdict.newErrors, 0);
	EXPECT_EQ(StaticVerdictNote(verdict), "baseline set: 2 findings");
}

TEST(NightlyRealStatic, AMovedFindingIsNotNewButAChangedMessageIs)
{
	const std::vector<NightlyFinding> before = { Finding("a.cpp", 10, "unused variable"), Finding("b.cpp", 5, "long line") };
	const std::vector<std::string> keys = KeysOf(before);
	NightlyStaticVerdict moved = JudgeStaticFindings({ Finding("a.cpp", 40, "unused variable"), Finding("b.cpp", 6, "long line") }, keys);
	EXPECT_FALSE(moved.baseline);
	EXPECT_TRUE(moved.added.empty());
	EXPECT_EQ(StaticVerdictNote(moved), "0 new");

	const NightlyStaticVerdict changed = JudgeStaticFindings({ Finding("a.cpp", 10, "unused variable 'count'", "error"), Finding("b.cpp", 5, "long line") }, keys);
	ASSERT_EQ(changed.added.size(), 1u);
	EXPECT_EQ(changed.newErrors, 1);
	EXPECT_EQ(StaticVerdictNote(changed), "1 new");
	EXPECT_EQ(StaticVerdictDetails(changed)[0], "a.cpp:10 rule-1: unused variable 'count'");
}

TEST(NightlyRealStatic, ARepeatedFindingCountsAsManyTimesAsItWasThereAndTheListStopsAtTen)
{
	const std::vector<std::string> keys = KeysOf({ Finding("a.cpp", 1, "same") });
	const NightlyStaticVerdict twice = JudgeStaticFindings({ Finding("a.cpp", 1, "same"), Finding("a.cpp", 9, "same") }, keys);
	EXPECT_EQ(twice.added.size(), 1u);

	std::vector<NightlyFinding> many;
	for (int index = 0; index < 13; ++index)
		many.push_back(Finding("c.cpp", index + 1, "m" + std::to_string(index)));
	const NightlyStaticVerdict verdict = JudgeStaticFindings(many, std::vector<std::string>());
	const std::vector<std::string> lines = StaticVerdictDetails(verdict);
	ASSERT_EQ(lines.size(), 11u);
	EXPECT_NE(lines[10].find("3 more"), std::string::npos);
}

TEST(NightlyRealStatic, KeysSurviveTheFileAndThePreviousReportWithKeysIsFound)
{
	TempFolder folder;
	const std::vector<NightlyFinding> findings = { Finding("a.cpp", 1, "x"), Finding("b.cpp", 2, "y") };
	const fs::path file = folder.path / "store" / "2026-11-14_0230" / "logs" / "static-keys.json";
	ASSERT_TRUE(WriteStaticKeys(file, findings));
	const std::optional<std::vector<std::string>> read = ReadStaticKeys(file);
	ASSERT_TRUE(read.has_value());
	EXPECT_EQ(*read, KeysOf(findings));
	EXPECT_FALSE(ReadStaticKeys(folder.path / "missing.json").has_value());

	NightlyReport newer, older;
	newer.folder = "2026-11-15_0230";   // no static step in it
	older.folder = "2026-11-14_0230";
	EXPECT_EQ(PreviousStaticKeysFile(folder.path / "store", { newer, older }), file);
	EXPECT_TRUE(PreviousStaticKeysFile(folder.path / "store", { newer }).empty());
}
