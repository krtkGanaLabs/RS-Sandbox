#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelTestCommands.h"

using namespace redsquirrel;

namespace
{
	const char* const kSuite = R"json({
  "format": "rs-testsuite/1",
  "name": "quick-notes",
  "session": "Samples",
  "description": "Two tests without programs or APACE: a note and a variable.",
  "tests": [
    { "name": "says hello", "tags": ["sample"], "steps": [ { "do": "note", "text": "hello" } ] },
    { "name": "keeps a value", "steps": [ { "do": "set", "name": "x", "text": "1" }, { "do": "note", "text": "x is ${x}" } ] }
  ]
})json";

	struct TestCommandsTest : ::testing::Test
	{
		std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_test_commands";
		std::unique_ptr<CommandRegistry> registry;
		const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };

		void SetUp() override
		{
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo");
			registry = std::make_unique<CommandRegistry>(CommandScope{ "repo", folder / "repo" }, nullptr);
			AddTestCommands(*registry, { folder / "repo", folder / "data" / "TestBench" }, false);
		}
		void TearDown() override { std::filesystem::remove_all(folder); }
	};
}

TEST_F(TestCommandsTest, AnImportedSuiteIsADraftUntilAPersonApprovesItThenItRuns)
{
	const CommandCaller agent{ "mcp", CommandTier::Change, {}, {} };
	EXPECT_NE(registry->Run("test_import", { { "name", "../bench" }, { "suite", kSuite } }, agent).error, "") << "names stay in the suites folder";
	EXPECT_NE(registry->Run("test_import", { { "name", "bench" }, { "suite", kSuite } }, agent).error, "") << "bench.json is never a suite";
	EXPECT_NE(registry->Run("test_import", { { "name", "broken" }, { "suite", "{ \"format\": \"rs-testsuite/1\" }" } }, agent).error, "");
	EXPECT_EQ(registry->Run("test_import", { { "name", "quick-notes" }, { "suite", kSuite } }, agent).error, "");

	const CommandResult listed = registry->Run("test_list", Json::object(), agent);
	ASSERT_EQ(listed.data.size(), 1u);
	EXPECT_EQ(listed.data[0]["trust"], "draft");
	EXPECT_EQ(listed.data[0]["tests"].size(), 2u);

	EXPECT_NE(registry->Run("test_approve", { { "suite", "quick-notes" } }, agent).error, "") << "an agent never approves";
	EXPECT_NE(registry->Run("test_run", { { "suite", "quick-notes" } }, agent).error, "") << "an agent never runs";
	const CommandResult refused = registry->Run("test_run", { { "suite", "quick-notes" } }, person);
	EXPECT_EQ(refused.data.value("status", ""), "refused") << "a draft does not run";

	EXPECT_EQ(registry->Run("test_approve", { { "suite", "quick-notes" } }, person).error, "");
	EXPECT_EQ(registry->Run("test_list", Json::object(), agent).data[0]["trust"], "approved");
	const CommandResult ran = registry->Run("test_run", { { "suite", "quick-notes" } }, person);
	ASSERT_EQ(ran.error, "");
	EXPECT_EQ(ran.data.value("status", ""), "passed");

	const CommandResult history = registry->Run("test_history", Json::object(), person);
	EXPECT_EQ(history.data.size(), 2u) << "the refused run and the passed one";
	const CommandResult stats = registry->Run("test_stats", { { "suite", "quick-notes" } }, agent);
	ASSERT_FALSE(stats.data.empty());
	EXPECT_NE(stats.text.find("says hello"), std::string::npos);

	// A changed file is a draft again.
	std::string changed = kSuite;
	changed.replace(changed.find("hello\" }"), 5, "hello again");
	EXPECT_EQ(registry->Run("test_import", { { "name", "quick-notes" }, { "suite", changed } }, agent).error, "");
	EXPECT_EQ(registry->Run("test_list", Json::object(), agent).data[0]["trust"], "changed");
}

TEST_F(TestCommandsTest, HostsSeeOnlyListStatisticsAndImport)
{
	CommandRegistry hosts(CommandScope{ "repo", folder / "repo" }, nullptr);
	AddTestCommands(hosts, { folder / "repo", folder / "data" / "TestBench" }, true);
	std::vector<std::string> names;
	for (const Command* command : hosts.List("test"))
		names.push_back(command->name);
	std::sort(names.begin(), names.end());
	EXPECT_EQ(names, (std::vector<std::string>{ "test_import", "test_list", "test_stats" }));
}

TEST_F(TestCommandsTest, TheLatestRunForACommitIsFoundEitherWayRound)
{
	const std::filesystem::path data = folder / "data" / "TestBench";
	std::filesystem::create_directories(data);
	std::ofstream(data / "history.jsonl") << R"({"suite":"windows-check","commit":"abc1234def","status":"failed","tests":[]})" << "\n"
	                                      << R"({"suite":"windows-check","commit":"abc1234def","status":"passed","tests":[]})" << "\n"
	                                      << R"({"suite":"other","commit":"abc1234def","status":"failed","tests":[]})" << "\n";
	EXPECT_EQ(LatestTestRun(data, "windows-check", "abc1234").value("status", ""), "passed");
	EXPECT_EQ(LatestTestRun(data, "windows-check", "abc1234def99").value("status", ""), "passed");
	EXPECT_TRUE(LatestTestRun(data, "windows-check", "fff0000").is_null());
}
