#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <mutex>
#include <thread>

#include "RedSquirrelBench.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	struct TempFolder
	{
		fs::path path = fs::temp_directory_path() / "redsquirrel_bench_tests";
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

	std::string EnvOf(const ProcessEnvironment& environment, const std::string& key)
	{
		for (const auto& item : environment)
			if (item.first == key)
				return item.second;
		return "-";
	}

	struct FakeTest
	{
		const char* suite;
		const char* name;
		double seconds;
		bool fails;
	};

	std::string XmlOf(const std::vector<FakeTest>& tests)
	{
		std::string xml = "<?xml version=\"1.0\"?>\n<testsuites tests=\"" + std::to_string(tests.size()) + "\" name=\"AllTests\">\n";
		for (const FakeTest& test : tests)
		{
			xml += std::string("<testcase name=\"") + test.name + "\" status=\"run\" result=\"completed\" time=\"" + std::to_string(test.seconds) + "\" classname=\"" + test.suite + "\"";
			xml += test.fails ? "><failure message=\"x\" type=\"\"><![CDATA[boom]]></failure></testcase>\n" : " />\n";
		}
		return xml + "</testsuites>\n";
	}

	struct Call
	{
		std::string program;
		std::vector<std::string> arguments;
		ProcessEnvironment environment;
	};

	// A scripted set of child programs: records every call; a "test program" writes the XML its shard would.
	struct FakeWorld
	{
		std::mutex mutex;
		std::vector<Call> calls;
		bool buildFails = false;
		std::string headAfterTests;          // when set, `git rev-parse HEAD` answers this once any test program has run
		std::atomic<int> testRuns{ 0 };

		NightlyProcessRunner Runner()
		{
			return [this](const std::string& program, const std::vector<std::string>& arguments, const fs::path&, std::chrono::seconds, const ProcessEnvironment& environment,
				const std::atomic<bool>&)
			{
				{
					std::lock_guard<std::mutex> lock(mutex);
					calls.push_back({ program, arguments, environment });
				}
				ProcessResult result;
				result.exitCode = 0;
				if (program == "git")
				{
					result.output = (arguments.size() > 1 && arguments[0] == "rev-parse") ? (!headAfterTests.empty() && testRuns.load() > 0 ? headAfterTests : std::string("abc123\n")) : "";
					return result;
				}
				if (program == "cmake" || program == "build-tool")
				{
					if (buildFails && !(arguments.size() > 0 && arguments[0] == "-S"))
					{
						result.exitCode = 2;
						result.output = "src/Axis.cpp(7): error C2065: 'x': undeclared identifier\n";
					}
					return result;
				}
				// A test program: the xml it is asked to write.
				std::string filter, xmlFile;
				for (const std::string& argument : arguments)
				{
					if (argument.rfind("--gtest_filter=", 0) == 0)
						filter = argument.substr(15);
					if (argument.rfind("--gtest_output=xml:", 0) == 0)
						xmlFile = argument.substr(19);
				}
				++testRuns;
				std::vector<FakeTest> tests;
				const std::string index = EnvOf(environment, "GTEST_SHARD_INDEX");
				if (filter.rfind("-", 0) != 0 && filter != "*")
					tests = { { "SyncTest", "Timing", 1.5, false } };
				else if (index == "0")
					tests = { { "Axis", "Homes", 0.1, false }, { "Axis", "Moves", 0.2, false } };
				else if (index == "1")
					tests = { { "Watcher", "FullRescan", 4.8, false }, { "Axis", "RetriggerKeepsTarget", 0.3, true } };
				else
					tests = { { "Io", "Reads", 0.05, false } };
				Write(xmlFile, XmlOf(tests));
				result.output = "[==========] fake gtest output, shard " + index + "\n";
				return result;
			};
		}
	};

	BenchSettings SettingsIn(const TempFolder& folder, FakeWorld& world)
	{
		BenchSettings settings;
		settings.repoRoot = folder.path / "repo";
		settings.buildFolder = folder.path / "bench-build";
		settings.reportFolder = folder.path / "reports" / "2026-11-17_1405";
		settings.tempRoot = folder.path / "scratch";
		settings.runId = "t1";
		settings.started = "2026-11-17 14:05";
		settings.programs = { { "RSCoreTests", folder.path / "bench-build" / "RSCoreTests" } };
		settings.shards = 3;
		settings.runner = world.Runner();
		fs::create_directories(settings.repoRoot);
		return settings;
	}
}

TEST(BenchSetup, DefaultShardsAreMinOfFourAndHalfTheCores)
{
	EXPECT_EQ(DefaultBenchShards(1), 1);
	EXPECT_EQ(DefaultBenchShards(2), 1);
	EXPECT_EQ(DefaultBenchShards(6), 3);
	EXPECT_EQ(DefaultBenchShards(8), 4);
	EXPECT_EQ(DefaultBenchShards(64), 4);
}

TEST(BenchSetup, SerialFilterSplitsTheTests)
{
	EXPECT_EQ(BenchShardFilter("SyncTest.*:TaskHub*"), "-SyncTest.*:TaskHub*");
	EXPECT_EQ(BenchSerialFilter("  -SyncTest.*  "), "SyncTest.*");
	EXPECT_EQ(BenchShardFilter(""), "*");
	// A My runs card's own filter: only those tests run, with no serial lane.
	EXPECT_EQ(BenchShardFilterFor(" Axis.*:Watcher.Full* ", "SyncTest.*"), "Axis.*:Watcher.Full*");
	EXPECT_EQ(BenchSerialFilterFor("Axis.*", "SyncTest.*"), "");
	EXPECT_EQ(BenchShardFilterFor("", "SyncTest.*"), "-SyncTest.*");
	EXPECT_EQ(BenchSerialFilterFor("  ", "SyncTest.*"), "SyncTest.*");
	EXPECT_EQ(BenchSerialFilter(""), "");
}

TEST(BenchSetup, GlobsAndProgramSearch)
{
	EXPECT_TRUE(BenchGlobMatches("*Tests", "RSCoreTests"));
	EXPECT_TRUE(BenchGlobMatches("RS?oreTests", "RSCoreTests"));
	EXPECT_FALSE(BenchGlobMatches("RS*Tests", "DreyTests"));
	TempFolder folder;
	for (const char* name : { "RSCoreTests", "DreyTests", "RedSquirrelApp" })
	{
#ifdef _WIN32
		Write(folder.path / (std::string(name) + ".exe"), "x");
#else
		Write(folder.path / "sub" / name, "x");
		fs::permissions(folder.path / "sub" / name, fs::perms::owner_all);
#endif
	}
	const std::vector<NightlyExecutable> found = BenchFindPrograms(folder.path, { "*Tests" });
	ASSERT_EQ(found.size(), 2u);
	EXPECT_EQ(found[0].name, "DreyTests");
	EXPECT_EQ(found[1].name, "RSCoreTests");
	EXPECT_TRUE(BenchFindPrograms(folder.path, { "Nope*" }).empty());
}

TEST(BenchSetup, LaneHomeIsOutsideTheRepositoryAndSetsTheShardVariables)
{
	TempFolder folder;
	fs::create_directories(folder.path / "repo" / ".git");
	EXPECT_TRUE(BenchInsideGitRepository(folder.path / "repo" / "inner"));
	EXPECT_FALSE(BenchInsideGitRepository(folder.path / "scratch"));
	EXPECT_EQ(BenchChooseTempRoot({ folder.path / "repo" / "tmp", folder.path / "scratch" }), folder.path / "scratch");
	EXPECT_TRUE(BenchChooseTempRoot({ folder.path / "repo" / "tmp" }).empty());

	const BenchLaneHome home = BenchMakeLaneHome(folder.path / "scratch", "r1", "shard2", 4, 1);
	EXPECT_TRUE(fs::is_directory(home.home / "tmp"));
	EXPECT_TRUE(fs::is_directory(home.home / "appdata"));
	EXPECT_FALSE(BenchInsideGitRepository(home.home));
	EXPECT_EQ(EnvOf(home.environment, "TEMP"), ToUtf8(home.home / "tmp"));
	EXPECT_EQ(EnvOf(home.environment, "TMP"), ToUtf8(home.home / "tmp"));
	EXPECT_EQ(EnvOf(home.environment, "LOCALAPPDATA"), ToUtf8(home.home / "appdata"));
	EXPECT_EQ(EnvOf(home.environment, "GIT_CEILING_DIRECTORIES"), ToUtf8(folder.path / "scratch" / "r1"));
	EXPECT_EQ(EnvOf(home.environment, "GTEST_TOTAL_SHARDS"), "4");
	EXPECT_EQ(EnvOf(home.environment, "GTEST_SHARD_INDEX"), "1");
	const BenchLaneHome alone = BenchMakeLaneHome(folder.path / "scratch", "r1", "serial", 1, 0);
	EXPECT_EQ(EnvOf(alone.environment, "GTEST_TOTAL_SHARDS"), "-");
}

TEST(BenchSummary, XmlGivesPerTestResults)
{
	std::vector<NightlyTest> tests;
	ASSERT_TRUE(ParseGtestXml(XmlOf({ { "Axis", "Homes", 0.1, false }, { "Axis", "Fails", 0.25, true } }) +
		"<testsuites><testcase name=\"Off\" status=\"notrun\" result=\"suppressed\" time=\"0\" classname=\"Axis\" /></testsuites>", tests));
	ASSERT_EQ(tests.size(), 3u);
	EXPECT_EQ(tests[0].name, "Axis.Homes");
	EXPECT_EQ(tests[0].state, NightlyTestState::Passed);
	EXPECT_NEAR(tests[1].seconds, 0.25, 1e-6);
	EXPECT_EQ(tests[1].state, NightlyTestState::Failed);
	EXPECT_EQ(tests[2].state, NightlyTestState::Skipped);
	std::vector<NightlyTest> none;
	EXPECT_FALSE(ParseGtestXml("not xml", none));
	EXPECT_FALSE(ParseGtestXml("", none));
}

TEST(BenchSummary, TotalsFailedAndTenSlowest)
{
	std::vector<BenchTest> tests;
	for (int index = 0; index < 14; ++index)
	{
		BenchTest test;
		test.name = "S.T" + std::to_string(index);
		test.seconds = index * 0.5;
		test.state = index == 3 ? NightlyTestState::Failed : index == 4 ? NightlyTestState::Skipped : NightlyTestState::Passed;
		tests.push_back(test);
	}
	BenchRun run;
	BenchSummarize(tests, run);
	EXPECT_EQ(run.passed, 12);
	EXPECT_EQ(run.failed, 1);
	EXPECT_EQ(run.skipped, 1);
	ASSERT_EQ(run.failedTests.size(), 1u);
	EXPECT_EQ(run.failedTests[0].name, "S.T3");
	ASSERT_EQ(run.slowest.size(), 10u);
	EXPECT_EQ(run.slowest[0].name, "S.T13");
	EXPECT_GE(run.slowest[0].seconds, run.slowest[9].seconds);
}

TEST(BenchLearning, HistoryKeepsEightSamplesAndSuggestsShards)
{
	TempFolder folder;
	BenchHistory history;
	for (int round = 0; round < 12; ++round)
		history.Add({ { "A.fast", "P", "shard1", NightlyTestState::Passed, 0.1 }, { "A.slow", "P", "shard1", NightlyTestState::Passed, 20.0 + round } });
	EXPECT_EQ(history.samples["A.slow"].size(), BenchHistory::kKeep);
	EXPECT_NEAR(history.Average("A.slow"), 20.0 + 7.5, 1e-9);
	for (int more = 0; more < 6; ++more)
		history.Add({ { "B.many" + std::to_string(more), "P", "shard1", NightlyTestState::Passed, 1.0 } });
	ASSERT_TRUE(BenchSaveHistory(folder.path / "h" / "history.json", history));
	const std::optional<BenchHistory> loaded = BenchLoadHistory(folder.path / "h" / "history.json");
	ASSERT_TRUE(loaded.has_value());
	EXPECT_NEAR(loaded->Average("A.slow"), history.Average("A.slow"), 1e-9);
	EXPECT_FALSE(BenchLoadHistory(folder.path / "missing.json").has_value());
	const BenchSuggestion suggestion = BenchSuggest(*loaded, 8);
	EXPECT_EQ(suggestion.shards, 2);   // 33.6 s of tests over the longest test (27.5 s) rounds up to 2
	ASSERT_FALSE(suggestion.slow.empty());
	EXPECT_EQ(suggestion.slow[0].name, "A.slow");
	EXPECT_EQ(BenchSuggest(BenchHistory(), 8).shards, 0);
}

TEST(BenchRunTest, ShardsRunInParallelHomesWithTheirOwnVariablesThenSerialAlone)
{
	TempFolder folder;
	FakeWorld world;
	BenchSettings settings = SettingsIn(folder, world);
	settings.buildCommand = "build-tool --go";
	const std::atomic<bool> cancel{ false };
	std::vector<std::string> published;
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, [&published](const BenchRun& run) { published.push_back(run.state); });

	ASSERT_EQ(outcome.run.lanes.size(), 5u);   // build, 3 shards, serial
	EXPECT_EQ(outcome.run.lanes[0].title, "Build");
	EXPECT_EQ(outcome.run.lanes[0].state, BenchLaneState::Passed);
	EXPECT_EQ(outcome.run.lanes[4].title, "Serial");
	EXPECT_EQ(outcome.run.passed, 5);          // shards 2 + 1 + 1, serial 1; one test failed
	EXPECT_EQ(outcome.run.failed, 1);
	EXPECT_EQ(outcome.run.state, "Failed");
	EXPECT_FALSE(published.empty());

	std::set<std::string> temps, indexes;
	int serialRuns = 0, shardRuns = 0;
	for (const Call& call : world.calls)
	{
		if (call.program == "git" || call.program == "build-tool" || call.program == "cmake")
			continue;
		std::string filter;
		for (const std::string& argument : call.arguments)
			if (argument.rfind("--gtest_filter=", 0) == 0)
				filter = argument.substr(15);
		if (filter == "-SyncTest.*:LocalModelManager.*:TaskHub*")
		{
			++shardRuns;
			temps.insert(EnvOf(call.environment, "TEMP"));
			indexes.insert(EnvOf(call.environment, "GTEST_SHARD_INDEX"));
			EXPECT_EQ(EnvOf(call.environment, "GTEST_TOTAL_SHARDS"), "3");
			EXPECT_FALSE(BenchInsideGitRepository(EnvOf(call.environment, "TEMP")));
			EXPECT_NE(EnvOf(call.environment, "GIT_CEILING_DIRECTORIES"), "-");
		}
		else
		{
			++serialRuns;
			EXPECT_EQ(filter, "SyncTest.*:LocalModelManager.*:TaskHub*");
			EXPECT_EQ(EnvOf(call.environment, "GTEST_TOTAL_SHARDS"), "-");
		}
	}
	EXPECT_EQ(shardRuns, 3);
	EXPECT_EQ(serialRuns, 1);
	EXPECT_EQ(temps.size(), 3u);               // one temp folder per shard
	EXPECT_EQ(indexes, (std::set<std::string>{ "0", "1", "2" }));
	EXPECT_FALSE(fs::exists(settings.tempRoot / "t1"));   // the shard homes are removed

	ASSERT_EQ(outcome.run.failedTests.size(), 1u);
	EXPECT_EQ(outcome.run.failedTests[0].name, "Axis.RetriggerKeepsTarget");
	EXPECT_EQ(outcome.run.slowest[0].name, "Watcher.FullRescan");
	EXPECT_EQ(outcome.run.commit, "abc123");
	EXPECT_FALSE(outcome.run.sourceChanged);
	EXPECT_NE(Read(settings.reportFolder / "logs/unit-RSCoreTests.log").find("shard 2 of 3"), std::string::npos);
}

TEST(BenchRunTest, ReportIsWrittenInTheNightlyFormatWithKindAndCommit)
{
	TempFolder folder;
	FakeWorld world;
	BenchSettings settings = SettingsIn(folder, world);
	const NightlyStore store(folder.path / "reports");
	settings.reportFolder = store.FolderFor(settings.started);
	const std::atomic<bool> cancel{ false };
	BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	const fs::path written = BenchSaveReport(store, outcome.report, outcome.run);
	ASSERT_FALSE(written.empty());
	EXPECT_EQ(written, settings.reportFolder);
	EXPECT_TRUE(fs::exists(written / "report.json"));
	EXPECT_TRUE(fs::exists(written / "bench.json"));
	EXPECT_NE(Read(written / "report.md").find("## Bench"), std::string::npos);

	const std::vector<NightlyReport> loaded = store.Load();
	ASSERT_EQ(loaded.size(), 1u);
	EXPECT_EQ(loaded[0].kind, "bench");
	EXPECT_EQ(loaded[0].commit, "abc123");
	EXPECT_EQ(loaded[0].overall, kNightlyFailed);
	ASSERT_EQ(loaded[0].suites.size(), 1u);
	EXPECT_EQ(loaded[0].suites[0].name, "RSCoreTests");
	EXPECT_EQ(loaded[0].suites[0].log, "logs/unit-RSCoreTests.log");
	ASSERT_EQ(loaded[0].suites[0].failedNames.size(), 1u);
	EXPECT_EQ(loaded[0].suites[0].failedNames[0], "Axis.RetriggerKeepsTarget");
	ASSERT_EQ(loaded[0].failed.size(), 1u);
	ASSERT_EQ(loaded[0].newFailures.size(), 1u);
	EXPECT_EQ(loaded[0].steps.size(), 5u);
	EXPECT_EQ(loaded[0].steps[1].title, "Run suites");
	EXPECT_EQ(loaded[0].steps[1].state, "failed");
	EXPECT_EQ(nlohmann::json::parse(Read(written / "bench.json"))["failed"], 1);

	// A second report that fails the same test is not new against the first.
	NightlyReport again = BenchMakeReport(settings, outcome.run, outcome.tests, &loaded[0]);
	EXPECT_TRUE(again.newFailures.empty());
	EXPECT_EQ(again.failed.size(), 1u);
}

TEST(BenchRunTest, BuildFailureSkipsTheTestLanesAndSaysWhy)
{
	TempFolder folder;
	FakeWorld world;
	world.buildFails = true;
	BenchSettings settings = SettingsIn(folder, world);
	settings.buildCommand = "build-tool --go";
	const std::atomic<bool> cancel{ false };
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	EXPECT_EQ(outcome.run.lanes[0].state, BenchLaneState::Failed);
	EXPECT_NE(outcome.run.lanes[0].note.find("error C2065"), std::string::npos);
	for (std::size_t index = 1; index < outcome.run.lanes.size(); ++index)
		EXPECT_EQ(outcome.run.lanes[index].state, BenchLaneState::Skipped);
	EXPECT_EQ(outcome.run.state, "Failed");
	EXPECT_EQ(world.testRuns.load(), 0);
	EXPECT_EQ(outcome.report.steps[0].state, "failed");
}

TEST(BenchRunTest, CancelStopsEveryLane)
{
	TempFolder folder;
	FakeWorld world;
	BenchSettings settings = SettingsIn(folder, world);
	std::atomic<int> started{ 0 };
	// Test programs block until the cancel flag is set, as a killed process tree would end.
	settings.runner = [&started, inner = world.Runner()](const std::string& program, const std::vector<std::string>& arguments, const fs::path& folderIn, std::chrono::seconds timeout,
		const ProcessEnvironment& environment, const std::atomic<bool>& cancel)
	{
		if (program == "git")
			return inner(program, arguments, folderIn, timeout, environment, cancel);
		++started;
		while (!cancel.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		ProcessResult result;
		result.exitCode = -1;
		return result;
	};
	std::atomic<bool> cancel{ false };
	const auto began = std::chrono::steady_clock::now();
	std::thread stopper([&]
		{
			while (started.load() < 3)
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			cancel = true;
		});
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	stopper.join();
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), 20.0);
	EXPECT_EQ(outcome.run.state, kNightlyStopped);
	for (std::size_t index = 1; index < outcome.run.lanes.size(); ++index)
		EXPECT_EQ(outcome.run.lanes[index].state, BenchLaneState::Stopped) << outcome.run.lanes[index].title;
	EXPECT_EQ(outcome.report.overall, kNightlyStopped);
	EXPECT_FALSE(fs::exists(settings.tempRoot / "t1"));
}

TEST(BenchRunTest, CancelKillsARealChildProcessTree)
{
#ifdef _WIN32
	GTEST_SKIP() << "uses the sleep program";
#else
	std::atomic<bool> cancel{ false };
	const auto began = std::chrono::steady_clock::now();
	std::thread stopper([&cancel] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); cancel = true; });
	const ProcessResult result = RunNightlyProcess("sleep", { "30" }, fs::temp_directory_path(), std::chrono::seconds(60), {}, cancel);
	stopper.join();
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(), 10.0);
	EXPECT_FALSE(result.Succeeded());
#endif
}

TEST(BenchRunTest, ASourceThatChangedDuringTheRunIsReported)
{
	TempFolder folder;
	FakeWorld world;
	world.headAfterTests = "def456\n";
	BenchSettings settings = SettingsIn(folder, world);
	const std::atomic<bool> cancel{ false };
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	EXPECT_TRUE(outcome.run.sourceChanged);
	BenchSettings quiet = SettingsIn(folder, world);
	world.headAfterTests.clear();
	EXPECT_FALSE(RunBench(quiet, nullptr, cancel, {}).run.sourceChanged);
}

TEST(BenchRunTest, ItNeverWritesInTheRepositoryAndLearnsFromTheRun)
{
	TempFolder folder;
	FakeWorld world;
	BenchSettings settings = SettingsIn(folder, world);
	settings.historyFile = folder.path / "bench" / "history.json";
	settings.serialFilter.clear();
	const std::atomic<bool> cancel{ false };
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	EXPECT_EQ(outcome.run.lanes.size(), 4u);   // no serial lane without a serial filter
	EXPECT_TRUE(fs::is_empty(settings.repoRoot));
	const std::optional<BenchHistory> history = BenchLoadHistory(settings.historyFile);
	ASSERT_TRUE(history.has_value());
	EXPECT_NEAR(history->Average("Watcher.FullRescan"), 4.8, 1e-6);
	EXPECT_GE(outcome.run.suggestion.shards, 1);
}

TEST(BenchRunTest, RealRunOnATinyCMakeFixture)
{
	if (RunNightlyProcess("cmake", { "--version" }, fs::temp_directory_path(), std::chrono::seconds(20), {}, std::atomic<bool>(false)).exitCode != 0)
		GTEST_SKIP() << "cmake is not installed";
	TempFolder folder;
	const fs::path source = folder.path / "fixture";
	Write(source / "CMakeLists.txt", "cmake_minimum_required(VERSION 3.16)\nproject(BenchFixture CXX)\nadd_executable(BenchFixtureTests main.cpp)\n");
	// Stands in for a gtest program: writes the xml of its shard, so the run is real (cmake, a compiler, processes) without the network.
	Write(source / "main.cpp", R"(#include <cstdlib>
#include <fstream>
#include <string>
int main(int argc, char** argv)
{
	std::string out;
	for (int i = 1; i < argc; ++i)
	{
		const std::string a = argv[i];
		if (a.rfind("--gtest_output=xml:", 0) == 0)
			out = a.substr(19);
	}
	const char* index = std::getenv("GTEST_SHARD_INDEX");
	const bool second = index != nullptr && std::string(index) == "1";
	std::ofstream x(out);
	x << "<testsuites>";
	x << (second ? "<testcase name=\"Bad\" status=\"run\" time=\"0.5\" classname=\"Fix\"><failure message=\"m\"/></testcase>" : "<testcase name=\"Good\" status=\"run\" time=\"0.1\" classname=\"Fix\" />");
	x << "</testsuites>";
	return second ? 1 : 0;
}
)");
	BenchSettings settings;
	settings.repoRoot = source;
	settings.buildFolder = folder.path / "own-build";
	settings.reportFolder = folder.path / "reports" / "one";
	settings.tempRoot = folder.path / "scratch";
	settings.runId = "real";
	settings.buildCommand = "cmake --build " + ToUtf8(folder.path / "own-build") + " --config Release";
	settings.testPrograms = { "BenchFixtureTests" };
	settings.shards = 2;
	settings.serialFilter.clear();
	settings.buildTimeoutSeconds = 280;
	const std::atomic<bool> cancel{ false };
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	if (outcome.run.lanes[0].state != BenchLaneState::Passed)
		GTEST_SKIP() << "the fixture did not build here: " << outcome.run.lanes[0].note;
	EXPECT_EQ(outcome.run.passed, 1);
	EXPECT_EQ(outcome.run.failed, 1);
	EXPECT_EQ(outcome.run.failedTests[0].name, "Fix.Bad");
	EXPECT_TRUE(fs::exists(settings.buildFolder / "CMakeCache.txt"));
	EXPECT_FALSE(fs::exists(source / "CMakeCache.txt"));   // the sources folder stays clean
}

TEST(BenchSetup, SettingsFallBackToTheNightlyBuildCommandAndOwnFolders)
{
	std::map<std::string, std::string> values = { { "nightly_build_command", "cmake --build out --config Release" }, { "bench_shards", "6" }, { "bench_scripts", "merge" },
		{ "bench_test_programs", "RSCoreTests, DreyTests" } };
	const auto setting = [&values](const char* key) { return values[key]; };
	const fs::path repo = fs::path("/work") / "focus-demo";
	const BenchSettings settings = ReadBenchSettings(setting, repo, fs::path("/appdata"));
	EXPECT_EQ(settings.buildCommand, "cmake --build out --config Release");
	EXPECT_EQ(settings.shards, 6);
	EXPECT_EQ(settings.tier, "merge");
	EXPECT_TRUE(settings.scripts.empty());
	EXPECT_EQ(settings.testPrograms, (std::vector<std::string>{ "RSCoreTests", "DreyTests" }));
	EXPECT_EQ(settings.serialFilter, "SyncTest.*:LocalModelManager.*:TaskHub*");
	EXPECT_EQ(settings.scriptParallel, 2);
	EXPECT_EQ(settings.buildFolder.parent_path().parent_path().filename(), "bench");   // <appdata>/bench/<repo-key>/build
	EXPECT_EQ(ToUtf8(settings.buildFolder.parent_path().filename()).rfind("focus-demo-", 0), 0u);
	EXPECT_NE(settings.buildFolder, repo / "out");
	values["bench_scripts"] = "bench, nightly";
	values["bench_serial_filter"] = "-";
	const BenchSettings other = ReadBenchSettings(setting, repo, fs::path("/appdata"));
	EXPECT_EQ(other.scripts.size(), 2u);
	EXPECT_TRUE(other.serialFilter.empty());
}

TEST(BenchRunTest, TheStubFakesABuildAndThreeShardsWithOneFailureAndOneSlowTest)
{
	TempFolder folder;
	BenchSettings base;
	base.repoRoot = folder.path / "repo";
	base.reportFolder = folder.path / "report";
	base.checkSource = false;
	base.runId = "stub";
	fs::create_directories(base.repoRoot);
	const BenchSettings settings = BenchStubSettings(base, folder.path / "stub", 0.05);
	const std::atomic<bool> cancel{ false };
	const BenchOutcome outcome = RunBench(settings, nullptr, cancel, {});
	EXPECT_EQ(outcome.run.lanes.size(), 4u);
	EXPECT_EQ(outcome.run.TestCount(), 12);
	EXPECT_EQ(outcome.run.passed, 11);
	EXPECT_EQ(outcome.run.failed, 1);
	EXPECT_EQ(outcome.run.lanes[2].state, BenchLaneState::Failed);   // Shard 2
	EXPECT_EQ(outcome.run.lanes[1].state, BenchLaneState::Passed);
	EXPECT_EQ(outcome.run.slowest[0].name, "Watcher.FullRescan");
	EXPECT_EQ(outcome.run.state, "Failed");
	EXPECT_NE(Read(base.reportFolder / "logs/unit-RSCoreTests.log").find("[  FAILED  ] Axis.RetriggerKeepsTarget"), std::string::npos);
}
