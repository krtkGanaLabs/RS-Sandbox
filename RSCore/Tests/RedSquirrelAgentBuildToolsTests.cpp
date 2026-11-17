#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <thread>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentBuildTools.h"
#include "RedSquirrelBisectJob.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	AgentSandbox SandboxIn(const fs::path& root, const fs::path& person)
	{
		AgentSandbox sandbox;
		sandbox.root = root;
		sandbox.personRepo = person;
		sandbox.task = true;
		return sandbox;
	}

	struct TempFolder
	{
		TempFolder()
		{
			path = fs::temp_directory_path() / ("redsquirrel_buildtools_" + std::to_string(counter++) + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 100000));
			fs::remove_all(path);
			fs::create_directories(path / "wt");
			fs::create_directories(path / "person");
		}
		~TempFolder()
		{
			std::error_code ignored;
			fs::remove_all(path, ignored);
		}
		fs::path path;
		static inline int counter = 0;
	};

	AgentBuildSettings Configured(const std::string& command)
	{
		return AgentMakeBuildSettings("demo", command, 60, 60);
	}

	const char* kGtestOutput =
		"[==========] Running 4 tests from 2 test suites.\n"
		"[----------] Global test environment set-up.\n"
		"[ RUN      ] Axis.Home\n"
		"[       OK ] Axis.Home (0 ms)\n"
		"[ RUN      ] Axis.Move\n"
		"src/AxisTests.cpp:41: Failure\n"
		"Expected equality of these values:\n"
		"  position\n"
		"    Which is: 3\n"
		"  4\n"
		"[  FAILED  ] Axis.Move (1 ms)\n"
		"[ RUN      ] Motion.Skipme\n"
		"[  SKIPPED ] Motion.Skipme (0 ms)\n"
		"[ RUN      ] Motion.Start\n"
		"[       OK ] Motion.Start (0 ms)\n"
		"[==========] 4 tests from 2 test suites ran. (2 ms total)\n"
		"[  PASSED  ] 2 tests.\n"
		"[  SKIPPED ] 1 test, listed below:\n"
		"[  SKIPPED ] Motion.Skipme\n"
		"[  FAILED  ] 1 test, listed below:\n"
		"[  FAILED  ] Axis.Move\n"
		"\n 1 FAILED TEST\n";
}

TEST(AgentBuildTools, RefusesWithTheRepositoryNameWhenNoBuildCommandIsSet)
{
	TempFolder folder;
	AgentToolBackend backend;
	backend.build = std::make_shared<AgentBuildSettings>(AgentMakeBuildSettings("RedSquirrel", "", 0, 0));
	AgentToolSession session(SandboxIn(folder.path / "wt", folder.path / "person"), backend);
	const AgentToolResult build = session.Call("build", Json::object());
	EXPECT_TRUE(build.result.isError);
	EXPECT_EQ(build.result.content, "No build command for RedSquirrel: set it in Settings > Nightly");
	const AgentToolResult tests = session.Call("tests.run", { { "filter", "Axis.*" } });
	EXPECT_TRUE(tests.result.isError);
	EXPECT_EQ(tests.result.content, "No build command for RedSquirrel: set it in Settings > Nightly");
}

TEST(AgentBuildTools, StaysNotConnectedWhenTheBackendHasNoBuildSettings)
{
	TempFolder folder;
	AgentToolSession session(SandboxIn(folder.path / "wt", folder.path / "person"), AgentToolBackend());
	EXPECT_NE(session.Call("build", Json::object()).result.content.find("not connected here"), std::string::npos);
	EXPECT_NE(session.Call("tests.run", { { "filter", "A.b" } }).result.content.find("not connected here"), std::string::npos);
}

TEST(AgentBuildTools, NeverBuildsInThePersonsRepositoryFolder)
{
	TempFolder folder;
	const AgentBuildSettings settings = Configured("cmake --build out");
	const std::string refusal = AgentBuildRefusal(settings, SandboxIn(folder.path / "person", folder.path / "person"));
	EXPECT_NE(refusal.find("never runs in your repository folder"), std::string::npos) << refusal;
	EXPECT_EQ(AgentBuildRefusal(settings, SandboxIn(folder.path / "wt", folder.path / "person")), "");
}

TEST(AgentBuildTools, TheBuildFolderIsASiblingOfTheWorktreeAndNotThePersons)
{
	TempFolder folder;
	const AgentSandbox sandbox = SandboxIn(folder.path / "wt", folder.path / "person");
	const fs::path build = AgentBuildFolder(Configured("cmake --build out"), sandbox);
	EXPECT_EQ(build, folder.path / "wt-build");
	const std::vector<AgentBuildStep> steps = AgentPlanBuild(Configured("cmake --build out/build/x64 --config Release"), sandbox, "RSCoreTests");
	ASSERT_EQ(steps.size(), 2u);
	EXPECT_EQ(steps[0].label, "configure");
	EXPECT_EQ(steps[0].arguments[1], ToUtf8(sandbox.root));
	EXPECT_EQ(steps[0].arguments[3], ToUtf8(build));
	EXPECT_EQ(steps[1].label, "build");
	EXPECT_EQ(steps[1].arguments[0], "--build");
	EXPECT_EQ(steps[1].arguments[1], ToUtf8(build));
	EXPECT_EQ(steps[1].arguments[3], "Release");
	EXPECT_EQ(steps[1].arguments[4], "--target");
	EXPECT_EQ(steps[1].arguments[5], "RSCoreTests");
	for (const AgentBuildStep& step : steps)
		for (const std::string& argument : step.arguments)
			EXPECT_EQ(argument.find("out/build/x64"), std::string::npos) << argument;   // the person's build folder is not used
}

TEST(AgentBuildTools, ACommandThatIsNotCmakeRunsAsItIsInTheWorktree)
{
	TempFolder folder;
	const AgentSandbox sandbox = SandboxIn(folder.path / "wt", folder.path / "person");
	const std::vector<AgentBuildStep> steps = AgentPlanBuild(Configured("ninja -C \"my build\""), sandbox, "");
	ASSERT_EQ(steps.size(), 1u);
	EXPECT_EQ(steps[0].program, "ninja");
	EXPECT_EQ(steps[0].arguments, (std::vector<std::string>{ "-C", "my build" }));
	EXPECT_EQ(steps[0].folder, sandbox.root);
}

TEST(AgentBuildTools, ErrorLinesPutMsvcFirstThenGccAndDropRepeats)
{
	const std::string output =
		"[1/3] Building CXX object a.o\n"
		"/src/a.cpp:3:5: error: 'x' was not declared in this scope\n"
		"C:\\src\\b.cpp(9): error C2065: 'y': undeclared identifier\n"
		"C:\\src\\b.cpp(9): error C2065: 'y': undeclared identifier\n"
		"LINK : fatal error LNK1104: cannot open file 'z.lib'\n"
		"ninja: build stopped: subcommand failed.\n";
	const std::vector<std::string> lines = AgentBuildErrorLines(output);
	ASSERT_EQ(lines.size(), 3u);
	EXPECT_NE(lines[0].find("error C2065"), std::string::npos);
	EXPECT_NE(lines[1].find("LNK1104"), std::string::npos);
	EXPECT_NE(lines[2].find("error: 'x'"), std::string::npos);
	EXPECT_EQ(AgentBuildErrorLines(output, 2).size(), 2u);
}

TEST(AgentBuildTools, ErrorLinesFallBackToTheLastLines)
{
	std::string output;
	for (int number = 1; number <= 20; ++number)
		output += "line " + std::to_string(number) + "\n";
	const std::vector<std::string> lines = AgentBuildErrorLines(output, 3);
	ASSERT_EQ(lines.size(), 3u);
	EXPECT_EQ(lines.front(), "line 18");
	EXPECT_EQ(lines.back(), "line 20");
	EXPECT_TRUE(AgentBuildErrorLines("").empty());
}

TEST(AgentBuildTools, ParsesPassedFailedSkippedAndTheFailingAssertLines)
{
	const AgentGtestSummary summary = AgentParseGtestText(kGtestOutput);
	EXPECT_TRUE(summary.sawRun);
	EXPECT_EQ(summary.announced, 4);
	EXPECT_EQ(summary.passed, 2);
	EXPECT_EQ(summary.failed, 1);
	EXPECT_EQ(summary.skipped, 1);
	ASSERT_EQ(summary.failedTests.size(), 1u);
	EXPECT_EQ(summary.failedTests[0], "Axis.Move");
	ASSERT_GE(summary.failureLines.size(), 2u);
	EXPECT_EQ(summary.failureLines[0], "src/AxisTests.cpp:41: Failure");
	EXPECT_EQ(summary.failureLines[1], "Expected equality of these values:");
}

TEST(AgentBuildTools, ParsesAFilterThatMatchesNothing)
{
	const AgentGtestSummary summary = AgentParseGtestText("Note: Google Test filter = Nope.*\n[==========] Running 0 tests from 0 test suites.\n[==========] 0 tests from 0 test suites ran. (0 ms total)\n[  PASSED  ] 0 tests.\n");
	EXPECT_TRUE(summary.sawRun);
	EXPECT_EQ(summary.passed + summary.failed + summary.skipped, 0);
}

TEST(AgentBuildTools, ATimeoutIsReportedAndNotAPass)
{
	TempFolder folder;
	AgentBuildSettings settings = Configured("make");
	settings.runner = [](const std::string&, const std::vector<std::string>&, const fs::path&, std::chrono::seconds, const ProcessEnvironment&, const std::atomic<bool>&)
	{
		ProcessResult result;
		result.timedOut = true;
		return result;
	};
	const ToolResult result = AgentBuildTool(settings, SandboxIn(folder.path / "wt", folder.path / "person"), Json::object());
	EXPECT_TRUE(result.isError);
	EXPECT_NE(result.content.find("timed out after 60 s"), std::string::npos) << result.content;
}

TEST(AgentBuildTools, ACancelledJobKillsTheLongRunningChildAtOnce)
{
	TempFolder folder;
	AgentBuildSettings settings = Configured("make");
	const auto cancelNow = std::make_shared<std::atomic<bool>>(false);
	*settings.cancelled = [cancelNow]() { return cancelNow->load(); };
	settings.runner = [](const std::string&, const std::vector<std::string>&, const fs::path&, std::chrono::seconds, const ProcessEnvironment&, const std::atomic<bool>& cancel)
	{
		for (int waited = 0; waited < 200 && !cancel.load(); ++waited)   // a fake child that runs for 20 s unless it is stopped
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		ProcessResult result;
		result.exitCode = cancel.load() ? -1 : 0;
		return result;
	};
	std::thread canceller([cancelNow]()
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(300));
			cancelNow->store(true);
		});
	const auto started = std::chrono::steady_clock::now();
	const ToolResult result = AgentBuildTool(settings, SandboxIn(folder.path / "wt", folder.path / "person"), Json::object());
	canceller.join();
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5));
	EXPECT_TRUE(result.isError);
	EXPECT_EQ(result.content.rfind("stopped", 0), 0u) << result.content;
}

#ifndef _WIN32
TEST(AgentBuildTools, ARealChildProcessIsKilledOnCancelAndOnTimeout)
{
	TempFolder folder;
	AgentBuildSettings settings = Configured("sleep 30");
	const auto cancelNow = std::make_shared<std::atomic<bool>>(false);
	*settings.cancelled = [cancelNow]() { return cancelNow->load(); };
	std::thread canceller([cancelNow]()
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(400));
			cancelNow->store(true);
		});
	const auto started = std::chrono::steady_clock::now();
	const ToolResult stopped = AgentBuildTool(settings, SandboxIn(folder.path / "wt", folder.path / "person"), Json::object());
	canceller.join();
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(10));
	EXPECT_EQ(stopped.content.rfind("stopped", 0), 0u) << stopped.content;

	AgentBuildSettings quick = AgentMakeBuildSettings("demo", "sleep 30", 1, 1);
	const ToolResult late = AgentBuildTool(quick, SandboxIn(folder.path / "wt", folder.path / "person"), Json::object());
	EXPECT_TRUE(late.isError);
	EXPECT_NE(late.content.find("timed out"), std::string::npos) << late.content;
}
#endif

TEST(AgentBuildTools, TestsRunRefusesAnOptionAsFilterAndAnUnknownProgram)
{
	TempFolder folder;
	const AgentBuildSettings settings = Configured("cmake --build out");
	const AgentSandbox sandbox = SandboxIn(folder.path / "wt", folder.path / "person");
	EXPECT_TRUE(AgentTestsRunTool(settings, sandbox, { { "filter", "--gtest_repeat=9" } }).isError);
	EXPECT_TRUE(AgentTestsRunTool(settings, sandbox, Json::object()).isError);
	EXPECT_NE(AgentTestsRunTool(settings, sandbox, { { "filter", "A.b" }, { "program", "rm" } }).content.find("not a test program"), std::string::npos);
	const ToolResult none = AgentTestsRunTool(settings, sandbox, { { "filter", "A.b" } });
	EXPECT_TRUE(none.isError);
	EXPECT_NE(none.content.find("run build first"), std::string::npos) << none.content;
}

TEST(AgentBuildTools, TestsRunReadsAFakeGtestProgramFromTheBuildFolder)
{
	TempFolder folder;
	AgentBuildSettings settings = Configured("cmake --build out");
	settings.testPrograms = { "FakeTests" };
	const fs::path program = folder.path / "wt-build" / "FakeTests";
#ifdef _WIN32
	const fs::path file = program.string() + ".exe";
#else
	const fs::path file = program;
#endif
	fs::create_directories(file.parent_path());
	std::ofstream(file) << "x";
	settings.runner = [](const std::string&, const std::vector<std::string>& arguments, const fs::path&, std::chrono::seconds, const ProcessEnvironment&, const std::atomic<bool>&)
	{
		ProcessResult result;
		result.output = kGtestOutput;
		result.exitCode = 1;
		EXPECT_EQ(arguments[0], "--gtest_filter=Axis.*");
		return result;
	};
	const ToolResult result = AgentTestsRunTool(settings, SandboxIn(folder.path / "wt", folder.path / "person"), { { "filter", "Axis.*" } });
	EXPECT_FALSE(result.isError);
	EXPECT_EQ(result.content.rfind("failed 1 of 3 tests, 1 skipped", 0), 0u) << result.content;
	EXPECT_NE(result.content.find("FAILED Axis.Move"), std::string::npos);
	EXPECT_NE(result.content.find("src/AxisTests.cpp:41: Failure"), std::string::npos);
}

namespace
{
	// The gtest program built here must run all its tests: when this process is one shard of a sharded run, the shard variables
	// would be inherited by that program and it would run only its own quarter of them.
	struct ScopedNoShardVariables
	{
		ScopedNoShardVariables()
		{
			for (const char* name : { "GTEST_TOTAL_SHARDS", "GTEST_SHARD_INDEX" })
			{
				const char* value = std::getenv(name);
				saved.emplace_back(name, value != nullptr ? std::optional<std::string>(value) : std::nullopt);
				Set(name, nullptr);
			}
		}
		~ScopedNoShardVariables()
		{
			for (const auto& [name, value] : saved)
				Set(name.c_str(), value ? value->c_str() : nullptr);
		}
		static void Set(const char* name, const char* value)
		{
#ifdef _WIN32
			_putenv_s(name, value != nullptr ? value : "");
#else
			if (value != nullptr)
				setenv(name, value, 1);
			else
				unsetenv(name);
#endif
		}
		std::vector<std::pair<std::string, std::optional<std::string>>> saved;
	};

	// A tiny CMake project with a gtest program, in a temp folder; the googletest source is the repository's third_party copy.
	struct Fixture
	{
		ScopedNoShardVariables noShards;
		TempFolder folder;
		std::string skip;
		fs::path project;

		explicit Fixture(bool broken = false)
		{
			if (std::system("cmake --version > /dev/null 2>&1") != 0)
			{
				skip = "cmake is not available";
				return;
			}
			fs::path gtest = fs::path(__FILE__).parent_path().parent_path().parent_path() / "third_party" / "googletest";
			std::error_code error;
			if (!fs::exists(gtest / "CMakeLists.txt", error))
			{
				skip = "the googletest source is not at " + ToUtf8(gtest);
				return;
			}
			project = folder.path / "wt";
			std::ofstream(project / "CMakeLists.txt") <<
				"cmake_minimum_required(VERSION 3.16)\nproject(Fixture CXX)\nset(CMAKE_CXX_STANDARD 17)\n"
				"set(INSTALL_GTEST OFF CACHE BOOL \"\" FORCE)\nset(BUILD_GMOCK OFF CACHE BOOL \"\" FORCE)\n"
				"add_subdirectory(\"" + gtest.generic_string() + "\" gtest EXCLUDE_FROM_ALL)\n"
				"add_executable(FixtureTests tests.cpp)\ntarget_link_libraries(FixtureTests PRIVATE GTest::gtest_main)\n";
			std::ofstream(project / "tests.cpp") <<
				"#include <gtest/gtest.h>\n"
				"TEST(Pass, Ok) { EXPECT_EQ(2, 1 + 1); }\nTEST(Pass, Other) { EXPECT_TRUE(true); }\n"
				"TEST(Fail, Broken) { EXPECT_EQ(1, 2); }\n"
				+ std::string(broken ? "int Oops() { return missing_symbol; }\n" : "");
		}

		AgentBuildSettings Settings() const
		{
			AgentBuildSettings settings = AgentMakeBuildSettings("fixture", "cmake --build ignored --config Release", 900, 120);
			settings.testPrograms = { "FixtureTests" };
			return settings;
		}
		AgentSandbox Sandbox() const { return SandboxIn(project, folder.path / "person"); }
	};
}

TEST(AgentBuildTools, BuildsTheFixtureAndRunsPassingAndFailingFiltersThroughTheSession)
{
	Fixture fixture;
	if (!fixture.skip.empty())
		GTEST_SKIP() << fixture.skip;
	AgentToolBackend backend;
	backend.build = std::make_shared<AgentBuildSettings>(fixture.Settings());
	AgentToolSession session(fixture.Sandbox(), backend);
	std::vector<AgentToolRecord> journal;
	session.SetJournal([&journal](const AgentToolRecord& record) { journal.push_back(record); });

	const AgentToolResult built = session.Call("build", { { "target", "FixtureTests" } });
	ASSERT_FALSE(built.result.isError) << built.result.content;
	EXPECT_EQ(built.result.content.rfind("ok (", 0), 0u) << built.result.content;
	EXPECT_TRUE(fs::exists(fixture.folder.path / "wt-build" / "CMakeCache.txt"));
	EXPECT_FALSE(fs::exists(fixture.project / "CMakeCache.txt"));   // nothing was built inside the worktree or the person's folder
	EXPECT_TRUE(fs::is_empty(fixture.folder.path / "person"));

	const AgentToolResult passed = session.Call("tests.run", { { "filter", "Pass.*" } });
	EXPECT_FALSE(passed.result.isError) << passed.result.content;
	EXPECT_EQ(passed.result.content.rfind("passed 2 tests", 0), 0u) << passed.result.content;

	const AgentToolResult failed = session.Call("tests.run", { { "filter", "Fail.*" } });
	EXPECT_FALSE(failed.result.isError);
	EXPECT_EQ(failed.result.content.rfind("failed 1 of 1 tests", 0), 0u) << failed.result.content;
	EXPECT_NE(failed.result.content.find("FAILED Fail.Broken"), std::string::npos);
	EXPECT_NE(failed.result.content.find("Failure"), std::string::npos);

	const AgentToolResult nothing = session.Call("tests.run", { { "filter", "Nope.*" } });
	EXPECT_TRUE(nothing.result.isError);
	EXPECT_NE(nothing.result.content.find("no test matches"), std::string::npos) << nothing.result.content;

	ASSERT_EQ(journal.size(), 4u);   // journaled like every tool: inputs, result and time
	EXPECT_EQ(journal[0].tool, "build");
	EXPECT_NE(journal[0].inputs.find("FixtureTests"), std::string::npos);
	EXPECT_EQ(journal[1].tool, "tests.run");
	EXPECT_NE(journal[1].inputs.find("Pass.*"), std::string::npos);
	EXPECT_EQ(journal[1].outcome, "allowed");
	EXPECT_EQ(journal[1].result.rfind("passed", 0), 0u);
	EXPECT_GT(journal[0].durationMs, 0);
}

TEST(AgentBuildTools, ABrokenSourceFailsTheBuildWithTheErrorLinesFirst)
{
	Fixture fixture(true);
	if (!fixture.skip.empty())
		GTEST_SKIP() << fixture.skip;
	const ToolResult result = AgentBuildTool(fixture.Settings(), fixture.Sandbox(), { { "target", "FixtureTests" } });
	EXPECT_TRUE(result.isError);
	EXPECT_EQ(result.content.rfind("failed at build", 0), 0u) << result.content;
	EXPECT_NE(result.content.find("missing_symbol"), std::string::npos) << result.content;
}

TEST(AgentBuildTools, TheBisectJobNeedsYouWithTheNoBuildCommandText)
{
	TempFolder folder;
	const fs::path repo = folder.path / "repo";
	fs::create_directories(repo);
	if (!AgentGit(repo, { "init", "-q" }).ok)
		GTEST_SKIP() << "git is not available";
	std::ofstream(repo / "README.md") << "base\n";
	AgentGit(repo, { "add", "--", "README.md" });
	if (!AgentGit(repo, { "-c", "user.name=T", "-c", "user.email=t@example.com", "commit", "-q", "-m", "chore: base" }).ok)
		GTEST_SKIP() << "git could not commit";
	const BisectSeed seed = BisectSeedStubRange(folder.path / "data", repo, "HEAD", "stub/bisect-range", 6);
	ASSERT_EQ(seed.error, "");
	AgentToolBackend backend;
	backend.build = std::make_shared<AgentBuildSettings>(AgentMakeBuildSettings("RedSquirrel", "", 0, 0));
	BisectJobConfig config;
	config.dataFolder = folder.path / "data";
	config.repoRoot = repo;
	config.repositoryName = "RedSquirrel";
	config.good = seed.base;
	config.bad = "stub/bisect-range";
	config.test = "Axis.Retrigger";
	config.executor = BisectToolsExecutor(backend, repo);
	const BisectJobHandle handle = MakeBisectJob(config);
	ASSERT_EQ(handle.error, "");
	handle.run->Advance();
	ASSERT_NE(handle.Result(), nullptr);
	EXPECT_EQ(handle.Result()->end, BisectEnd::CannotRun);
	EXPECT_EQ(handle.Result()->problem, "No build command for RedSquirrel: set it in Settings > Nightly");
}
