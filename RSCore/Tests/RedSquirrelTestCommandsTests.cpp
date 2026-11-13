#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <set>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelModelNodes.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelTestCommands.h"
#include "TestBench/TestSuite.h"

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

TEST_F(TestCommandsTest, ImportRefusesScriptPathsThatLeaveTheRepositoryBeforeAnyApproval)
{
	const CommandCaller agent{ "mcp", CommandTier::Change, {}, {} };
	const auto suiteWith = [](const std::string& step)
	{
		return std::string("{ \"format\": \"rs-testsuite/1\", \"name\": \"s\", \"tests\": [ { \"name\": \"t\", \"steps\": [ ") + step + " ] } ] }";
	};
	for (const char* bad : { "../../outside.ps1", "..\\\\outside.ps1", "a/../../b.ps1", "/etc/x.ps1", "C:/x/y.ps1", "\\\\\\\\server\\\\share\\\\x.ps1" })
	{
		const CommandResult refused = registry->Run("test_import", { { "name", "escape" }, { "suite", suiteWith(std::string("{ \"do\": \"script\", \"path\": \"") + bad + "\" }") } }, agent);
		EXPECT_NE(refused.error.find("leaves the repository"), std::string::npos) << bad << ": " << refused.error;
	}
	EXPECT_NE(registry->Run("test_import", { { "name", "escape" }, { "suite", suiteWith("{ \"do\": \"app\", \"path\": \"../x.rsui\" }") } }, agent).error, "");
	EXPECT_TRUE(registry->Run("test_list", Json::object(), agent).data.empty()) << "nothing was saved";
	EXPECT_EQ(registry->Run("test_import", { { "name", "inside" }, { "suite", suiteWith("{ \"do\": \"script\", \"path\": \"tools/setup.ps1\" }") } }, agent).error, "");
	EXPECT_EQ(registry->Run("test_import", { { "name", "withvar" }, { "suite", suiteWith("{ \"do\": \"script\", \"path\": \"${repo}/tools/setup.ps1\" }") } }, agent).error, "");
}

TEST_F(TestCommandsTest, HostsSeeOnlyListStatisticsAndImport)
{
	CommandRegistry hosts(CommandScope{ "repo", folder / "repo" }, nullptr);
	AddTestCommands(hosts, { folder / "repo", folder / "data" / "TestBench" }, true);
	std::vector<std::string> names;
	for (const Command* command : hosts.List("test"))
		names.push_back(command->name);
	std::sort(names.begin(), names.end());
	EXPECT_EQ(names, (std::vector<std::string>{ "test_draft_processes", "test_import", "test_list", "test_processes", "test_stats" }));
}

TEST_F(TestCommandsTest, ProcessesAreListedAndDraftedButNeverStartedAndTheirStepsAreNoCommands)
{
	const std::filesystem::path data = folder / "data" / "TestBench";
	const std::filesystem::path processes = folder / "processes";
	std::filesystem::create_directories(data);
	std::filesystem::create_directories(processes);
	std::ofstream(processes / "Calibrate.xml") << "<Process Name=\"Calibrate Head\" Description=\"Moves to the marks\"><NodeMove/><NodeWait/></Process>";
	std::ofstream(processes / "Plain.xml") << "<Process><NodeMove/></Process>";
	std::ofstream(data / "bench.json") << "{ \"processes\": { \"folder\": \"" << processes.generic_string() << "\" } }";
	const CommandCaller agent{ "mcp", CommandTier::Change, {}, {} };

	const CommandResult listed = registry->Run("test_processes", Json::object(), agent);
	ASSERT_EQ(listed.error, "");
	EXPECT_EQ(listed.data.size(), 2u);
	EXPECT_EQ(registry->Find("test_processes")->tier, CommandTier::Navigate);
	EXPECT_EQ(registry->Find("test_draft_processes")->tier, CommandTier::Change);

	const CommandResult drafted = registry->Run("test_draft_processes", Json::object(), agent);
	ASSERT_EQ(drafted.error, "") << drafted.error;
	EXPECT_EQ(drafted.data["trust"], "draft");
	EXPECT_EQ(drafted.data["tests"], 2);
	EXPECT_EQ(registry->Run("test_list", Json::object(), agent).data[0]["trust"], "draft");
	EXPECT_EQ(registry->Run("test_draft_processes", Json::object(), agent).data["file"].get<std::string>().find("apace-processes-new") != std::string::npos, true)
		<< "a second draft does not replace the first";
	EXPECT_NE(registry->Run("test_draft_processes", { { "name", "../x" } }, agent).error, "");
	EXPECT_NE(registry->Run("test_draft_processes", Json::object(), { "mcp", CommandTier::Navigate, {}, {} }).error.find("rights"), std::string::npos) << "Navigate callers cannot draft";

	for (const char* step : { "app_start", "app_stop", "apace_process" })
	{
		EXPECT_EQ(registry->Find(step), nullptr) << step << " is a suite step, never a command";
		EXPECT_TRUE(IsSuiteStepOnly(step));
	}
	EXPECT_FALSE(IsSuiteStepOnly("test_processes"));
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

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelTestFlows.h"

TEST(TestFlows, ASuiteBecomesAFlowOfTestNodesAndComesBackFromIt)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const Json suite = Json::parse(kSuite);
	const std::unique_ptr<FlowGraph> flow = SuiteToFlow(registry, suite);
	ASSERT_NE(flow, nullptr);
	EXPECT_EQ(flow->name, "Test · quick-notes");
	EXPECT_EQ(flow->section, "Tests");
	int tests = 0;
	bool runs = false;
	for (const auto& node : flow->Nodes())
	{
		if (const NodeProperty* output = node->Property("output"); output != nullptr && output->value.rfind("test_", 0) == 0)
			++tests;
		if (const NodeProperty* tool = node->Property("tool"); tool != nullptr && tool->value == "test_run")
			runs = true;
	}
	EXPECT_EQ(tests, 2);
	EXPECT_TRUE(runs) << "running the flow runs the suite, after the approval node";

	// Through the XML the flow editor saves, an edited test node comes back into the suite.
	LoadedFlow loaded = FlowFromXml(registry, FlowToXml(*flow));
	ASSERT_NE(loaded.flow, nullptr);
	for (auto& node : loaded.flow->Nodes())
		if (node->name == "says hello")
			node->Property("text")->value = R"({ "name": "says hello", "steps": [ { "do": "note", "text": "hello, edited" } ] })";
	std::string problem;
	const Json back = FlowToSuite(*loaded.flow, suite, problem);
	ASSERT_EQ(problem, "");
	ASSERT_EQ(back["tests"].size(), 2u);
	EXPECT_EQ(back["tests"][0]["steps"][0]["text"], "hello, edited");
	EXPECT_EQ(back["name"], "quick-notes") << "the header stays";

	EXPECT_EQ(SuiteToFlow(registry, Json::parse(R"({ "name": "empty", "tests": [] })")), nullptr);
}

TEST(TestFlows, TheSamplesAreValidSuitesWithFlows)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	ASSERT_GE(SampleSuites().size(), 3u);
	for (const auto& [file, text] : SampleSuites())
	{
		const Json suite = Json::parse(text, nullptr, false);
		ASSERT_TRUE(suite.is_object()) << file;
		EXPECT_EQ(suite.value("format", ""), "rs-testsuite/1") << file;
		EXPECT_NE(SuiteToFlow(registry, suite), nullptr) << file;
		std::vector<std::string> problems;
		EXPECT_TRUE(testbench::ParseSuite(text, file + ".json", problems).has_value()) << file << ": " << (problems.empty() ? "" : problems.front());
	}
}

TEST(TestFlows, TheSuiteSchemaDescribesTheStepsFormatTestImportAccepts)
{
	const Json schema = Json::parse(SchemaText("test-suite").value_or("{}"), nullptr, false);
	const Json& suiteFile = schema["$defs"]["suiteFile"];
	ASSERT_TRUE(suiteFile.is_object());
	EXPECT_EQ(suiteFile["properties"]["format"]["const"], "rs-testsuite/1");
	EXPECT_EQ(suiteFile["required"], Json::array({ "format", "name", "tests" }));
	EXPECT_EQ(schema["$defs"]["fileTest"]["required"], Json::array({ "name", "steps" }));
	EXPECT_EQ(schema["$defs"]["step"]["required"], Json::array({ "do" }));

	// Every step kind the schema lists is one ParseSuite knows, and every kind used by the samples is listed.
	std::set<std::string> listed;
	for (const Json& kind : schema["$defs"]["step"]["properties"]["do"]["enum"])
	{
		listed.insert(kind.get<std::string>());
		EXPECT_TRUE(testbench::StepKindFrom(kind.get<std::string>()).has_value()) << kind;
	}
	for (const auto& [file, text] : SampleSuites())
	{
		const Json suite = Json::parse(text, nullptr, false);
		for (const Json& test : suite["tests"])
		{
			EXPECT_TRUE(test.contains("steps")) << file;
			for (const Json& step : test["steps"])
				EXPECT_EQ(listed.count(step.value("do", "")), 1u) << file << ": " << step.value("do", "");
		}
	}
}

TEST_F(TestCommandsTest, SamplesAndFlowsAreWrittenForEveryRepositoryAndAnEditedFlowIsADraftAgain)
{
	registry = std::make_unique<CommandRegistry>(CommandScope{ "repo", folder / "repo" }, nullptr);
	AddTestCommands(*registry, { folder / "repo", folder / "data" / "TestBench", folder / "data" / "Flows" }, false);
	ASSERT_EQ(registry->Run("test_samples", Json::object(), person).error, "");
	EXPECT_TRUE(std::filesystem::exists(folder / "data" / "TestBench" / "suites" / "cpp-index-checks.json"));
	EXPECT_TRUE(std::filesystem::exists(folder / "data" / "Flows" / "test-cpp-index-checks.xml"));
	const CommandResult again = registry->Run("test_samples", Json::object(), person);
	EXPECT_NE(again.text.find("kept cpp-index-checks"), std::string::npos) << "never overwritten";

	ASSERT_EQ(registry->Run("test_import", { { "name", "quick-notes" }, { "suite", kSuite } }, person).error, "");
	ASSERT_EQ(registry->Run("test_approve", { { "suite", "quick-notes" } }, person).error, "");
	ASSERT_EQ(registry->Run("test_from_flow", { { "suite", "quick-notes" } }, person).error, "");
	bool found = false;
	for (const Json& suite : registry->Run("test_list", Json::object(), person).data)
		if (suite["name"] == "quick-notes")
		{
			found = true;
			EXPECT_EQ(suite["trust"], "changed") << "made again from its flow: a person approves it again";
		}
	EXPECT_TRUE(found);
	EXPECT_NE(registry->Run("test_schema", Json::object(), person).text.find("rs-testsuite/1"), std::string::npos);
}
