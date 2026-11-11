#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelFlowCommands.h"
#include "RedSquirrelFlowLibrary.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelTestCommands.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	int FreePort(int offset)
	{
		return 30000 + static_cast<int>(std::chrono::steady_clock::now().time_since_epoch().count() % 15000) + offset;
	}

	// A bench like TestBench's own tests use: the stand-in hook (fake_apace) is the "apace" program.
	struct BenchNodesTest : ::testing::Test
	{
		fs::path folder = fs::temp_directory_path() / "redsquirrel_test_bench_nodes";
		FlowRegistry registry;
		AgentServices services;

		void SetUp() override
		{
			fs::remove_all(folder);
			RegisterAgentNodes(registry);
			services.caller = { "ui", CommandTier::Approve, {}, {} };
			services.root = folder / "repo";
			services.testData = folder / "TestBench";
			fs::create_directories(services.root);
		}
		void TearDown() override
		{
			services.bench.reset();
			fs::remove_all(folder);
		}

		void WriteBench(const std::string& simulation, int port)
		{
			fs::create_directories(folder / "processes");
			for (const char* name : { "Calibrate", "Fail_Check" })
				std::ofstream(folder / "processes" / (std::string(name) + ".xml")) << "<Process Name=\"" << name << "\"><Node/></Process>";
			std::ostringstream bench;
			bench << R"({ "environment": "simulation", "apacePort": )" << port << R"(, "replySeconds": 5,
				"simulationProbeLine": "get \"Settings/Global simulation\"", "simulationProbeExpect": "true",
				"programs": { "apace": { "path": ")" << fs::path(REDSQUIRREL_FAKE_APACE).generic_string() << R"(",
					"args": ["--port", ")" << port << R"(", "--log", ")" << (folder / "apace.log").generic_string() << R"(",
							 "--simulation", ")" << simulation << R"(", "--process-seconds", "0.6"],
					"ready": "hook", "readySeconds": 20, "stopSeconds": 3 } },
				"processes": { "folder": ")" << (folder / "processes").generic_string() << R"(", "pollSeconds": 0.2 },
				"log": { "file": ")" << (folder / "apace.log").generic_string() << R"(" },
				"evidence": { "dashcamFps": 0 } })";
			fs::create_directories(services.testData);
			std::ofstream(services.testData / "bench.json") << bench.str();
		}

		// One node, run with the values so far (a fresh context each time, the services shared like in a run).
		NodeResult Run(const std::string& type, const std::map<std::string, std::string>& settings, std::map<std::string, std::string>& values)
		{
			auto node = registry.Create(type);
			EXPECT_NE(node, nullptr) << type;
			for (const auto& [key, value] : settings)
			{
				NodeProperty* property = node->Property(key);
				EXPECT_NE(property, nullptr) << type << "." << key;
				if (property != nullptr)
					property->value = value;
			}
			FlowContext context;
			context.services = &services;
			context.values = values;
			const NodeResult result = node->Execute(context);
			values = context.values;
			return result;
		}
	};

	const std::map<std::string, std::string> kApproved = { { kApprovedValue, "yes" } };
}

TEST_F(BenchNodesTest, AssertComparesNumbersWithinATolerance)
{
	std::map<std::string, std::string> values = { { "x", "9.98" }, { "state", "homed" } };
	EXPECT_EQ(Run("NodeAssert", { { "value", "x" }, { "op", "==" }, { "expected", "10" }, { "tolerance", "0.05" } }, values).outputPin, kPin1);
	const NodeResult off = Run("NodeAssert", { { "value", "x" }, { "op", "==" }, { "expected", "10" }, { "message", "X is at the target" }, { "writes", "ok" } }, values);
	EXPECT_EQ(off.state, NodeState::DoneAlt);
	EXPECT_EQ(off.outputPin, kPin2);
	EXPECT_NE(off.message.find("X is at the target: failed"), std::string::npos) << off.message;
	EXPECT_EQ(values["ok"], "failed");
	EXPECT_EQ(Run("NodeAssert", { { "value", "state" }, { "op", "contains" }, { "expected", "home" } }, values).outputPin, kPin1);
	EXPECT_EQ(Run("NodeAssert", { { "value", "missing" }, { "op", "exists" } }, values).outputPin, kPin2);
	EXPECT_EQ(Run("NodeAssert", { { "value", "state" }, { "op", ">" }, { "expected", "3" } }, values).state, NodeState::Error) << "text is not a number";
	EXPECT_EQ(Run("NodeAssert", { { "value", "x" }, { "tolerance", "lots" } }, values).state, NodeState::Error);
}

TEST_F(BenchNodesTest, TheMachineNodesRefuseAnAiCallerAndWantAnApprovalFirst)
{
	WriteBench("on", FreePort(0));
	std::map<std::string, std::string> values;
	EXPECT_NE(Run("NodeAppStart", { { "program", "apace" } }, values).message.find("approval earlier in the run"), std::string::npos);
	EXPECT_NE(Run("NodeProcess", { { "process", "Calibrate" } }, values).message.find("approval earlier in the run"), std::string::npos);
	EXPECT_NE(Run("NodeHookLine", { { "line", "process.start" } }, values).message.find("approval earlier in the run"), std::string::npos) << "a moving line";

	for (const char* client : { "agent:Plan", "mcp:claude" })
	{
		services.caller = { client, CommandTier::Approve, {}, {} };
		values = kApproved;
		for (const auto& [type, settings] : std::vector<std::pair<std::string, std::map<std::string, std::string>>>{
				{ "NodeAppStart", { { "program", "apace" } } }, { "NodeProcess", { { "process", "Calibrate" } } },
				{ "NodeHookLine", { { "line", "get \"Axis X/Position\"" } } }, { "NodeRunSuite", { { "suite", "x" } } } })
		{
			const NodeResult result = Run(type, settings, values);
			EXPECT_EQ(result.state, NodeState::Error) << client << " " << type;
			EXPECT_NE(result.message.find("a person's to reach"), std::string::npos) << result.message;
		}
	}
	services.caller = { "cli", CommandTier::Change, {}, {} };
	EXPECT_NE(Run("NodeAppStart", { { "program", "apace" } }, values).message.find("above what this run may do"), std::string::npos);
	EXPECT_EQ(services.bench, nullptr) << "nothing reached the bench";
}

TEST_F(BenchNodesTest, ApaceNodesRunThroughTestBenchAgainstTheStandInHook)
{
	WriteBench("on", FreePort(2));
	std::map<std::string, std::string> values = kApproved;

	const NodeResult started = Run("NodeAppStart", { { "program", "apace" } }, values);
	ASSERT_EQ(started.state, NodeState::Done) << started.message;
	EXPECT_EQ(values["appStart"], "passed");
	EXPECT_EQ(Run("NodeAppStart", { { "program", "notepad" } }, values).outputPin, kPin2) << "only programs bench.json names";
	EXPECT_NE(values["appStart.detail"].find("no program"), std::string::npos);

	const NodeResult probe = Run("NodeProbe", { { "expect", "simulation" } }, values);
	EXPECT_EQ(probe.outputPin, kPin1) << probe.message;
	EXPECT_EQ(values["environment"], "simulation");
	EXPECT_EQ(Run("NodeProbe", { { "expect", "testbench" } }, values).outputPin, kPin2);

	// Reads: allowed, the reply lands in the value; anything else is refused before it is sent.
	EXPECT_EQ(Run("NodeReadback", { { "line", "get \"Settings/Global simulation\"" }, { "output", "sim" } }, values).outputPin, kPin1);
	EXPECT_EQ(values["sim"], "true");
	EXPECT_EQ(values["sim.class"], "read");
	const NodeResult notRead = Run("NodeReadback", { { "line", "process.start" } }, values);
	EXPECT_EQ(notRead.state, NodeState::Error);
	EXPECT_NE(notRead.message.find("read lines only"), std::string::npos) << notRead.message;
	EXPECT_EQ(Run("NodeHookLine", { { "line", "format_the_disk now" } }, values).outputPin, kPin2) << "RS Guard has the last word, approved or not";

	// A hook line: a read goes through, a line written with {{name}} is not "written as is" and is not sent.
	EXPECT_EQ(Run("NodeHookLine", { { "line", "get \"Settings/Global simulation\"" }, { "output", "reply" } }, values).outputPin, kPin1);
	EXPECT_NE(values["reply"].find("true"), std::string::npos) << values["reply"];
	values["verb"] = "process.start";
	const NodeResult templated = Run("NodeHookLine", { { "line", "{{verb}}" } }, values);
	EXPECT_EQ(templated.outputPin, kPin2) << templated.message;

	// Processes run to their end exactly as an apace_process step does.
	const NodeResult done = Run("NodeProcess", { { "process", "Calibrate" }, { "seconds", "20" } }, values);
	EXPECT_EQ(done.state, NodeState::Done) << done.message;
	EXPECT_EQ(values["processResult"], "passed");
	EXPECT_NE(values["processResult.output"].find("Process Calibrate finished"), std::string::npos) << values["processResult.output"];
	EXPECT_TRUE(fs::exists(values["processResult.artifact"]));
	const NodeResult failed = Run("NodeProcess", { { "process", "Fail_Check" }, { "seconds", "20" } }, values);
	EXPECT_EQ(failed.outputPin, kPin2);
	EXPECT_NE(failed.message.find("error: "), std::string::npos) << failed.message;
	const NodeResult unknown = Run("NodeProcess", { { "process", "Made_Up" }, { "seconds", "5" } }, values);
	EXPECT_EQ(unknown.outputPin, kPin2);
	EXPECT_NE(unknown.message.find("not an existing process"), std::string::npos) << unknown.message;

	// A run closes what it started.
	EXPECT_EQ(Run("NodeAppStop", { { "program", "apace" } }, values).state, NodeState::Done);
	EXPECT_EQ(Run("NodeReadback", { { "line", "get \"Settings/Global simulation\"" } }, values).outputPin, kPin2) << "the hook does not answer any more";
}

TEST_F(BenchNodesTest, NothingMovesWhenTheMachineIsNotSimulated)
{
	WriteBench("off", FreePort(4));
	std::map<std::string, std::string> values = kApproved;
	ASSERT_EQ(Run("NodeAppStart", { { "program", "apace" } }, values).state, NodeState::Done);
	const NodeResult probe = Run("NodeProbe", { { "expect", "any" } }, values);
	EXPECT_EQ(probe.outputPin, kPin2);
	EXPECT_NE(values["environment"].find("not confirmed"), std::string::npos) << values["environment"];
	const NodeResult move = Run("NodeHookLine", { { "line", "process.start" } }, values);
	EXPECT_EQ(move.outputPin, kPin2);
	EXPECT_NE(move.message.find("not sent"), std::string::npos) << move.message;
	const NodeResult process = Run("NodeProcess", { { "process", "Calibrate" }, { "seconds", "5" } }, values);
	EXPECT_EQ(process.outputPin, kPin2);
	EXPECT_NE(process.message.find("not simulated"), std::string::npos) << process.message;
	std::ifstream log(folder / "apace.log");
	const std::string written((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
	EXPECT_EQ(written.find("started"), std::string::npos) << "APACE was never asked to start it";
	Run("NodeAppStop", { { "program", "apace" } }, values);
}

TEST_F(BenchNodesTest, RunSuiteRunsOnlyWhatAPersonApprovedAndRefusesDrafts)
{
	const char* const suite = R"json({ "format": "rs-testsuite/1", "name": "quick", "tests": [
		{ "name": "one", "steps": [ { "do": "set", "name": "x", "text": "1" }, { "do": "note", "text": "x is ${x}" } ] } ] })json";
	CommandRegistry commands({ "repo", services.root }, nullptr);
	AddTestCommands(commands, { services.root, services.testData, {} }, false);
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };
	ASSERT_EQ(commands.Run("test_import", { { "name", "quick" }, { "suite", suite } }, person).error, "");

	std::map<std::string, std::string> values;
	const NodeResult draft = Run("NodeRunSuite", { { "suite", "quick" } }, values);
	EXPECT_EQ(draft.state, NodeState::Error) << "a draft is refused, the run waits for a person";
	EXPECT_NE(draft.message.find("draft"), std::string::npos) << draft.message;
	EXPECT_EQ(values["testRun"], "refused");
	EXPECT_EQ(Run("NodeRunSuite", { { "suite", "nothing" } }, values).state, NodeState::Error);

	ASSERT_EQ(commands.Run("test_approve", { { "suite", "quick" } }, person).error, "");
	const NodeResult passed = Run("NodeRunSuite", { { "suite", "quick" } }, values);
	EXPECT_EQ(passed.state, NodeState::Done) << passed.message;
	EXPECT_EQ(values["testRun"], "passed");
	EXPECT_NE(values["testRun.report"].find("quick"), std::string::npos);
	EXPECT_TRUE(fs::exists(fs::path(values["testRun.folder"]) / "run.json"));
	EXPECT_TRUE(fs::exists(services.testData / "history.jsonl")) << "the run is in the history like any other";
	EXPECT_EQ(services.bench, nullptr) << "a suite without APACE steps needs no link";
}

TEST_F(BenchNodesTest, AFlowWithMachineStepsNeedsAnApprovalOnEveryPathAndTheNodesAreDescribed)
{
	for (const NodeTypeEntry& entry : registry.Types())
	{
		const auto node = registry.Create(entry.type);
		ASSERT_NE(node, nullptr);
		EXPECT_FALSE(node->Description().empty()) << entry.path;
		EXPECT_FALSE(entry.summary.empty()) << entry.path;
	}
	for (const char* path : { "Test/RunSuite", "Test/Assert", "Test/Readback", "APACE/AppStart", "APACE/AppStop", "APACE/Process", "APACE/HookLine", "APACE/Probe" })
	{
		const auto entry = std::find_if(registry.Types().begin(), registry.Types().end(), [path](const NodeTypeEntry& type) { return type.path == path; });
		EXPECT_NE(entry, registry.Types().end()) << path;
	}

	FlowGraph flow(registry);
	flow.name = "Unapproved";
	FlowNode* process = flow.Add("NodeProcess");
	process->Property("process")->value = "Calibrate";
	ASSERT_EQ(flow.Connect(kStartNodeId, kPin1, process->id, kPin1), "");
	ASSERT_EQ(flow.Connect(process->id, kPin1, kEndNodeId, kPin1), "");
	ASSERT_EQ(flow.Connect(process->id, kPin2, kEndNodeId, kPin1), "");
	FlowLibrary library(registry, folder / "team", folder / "mine");
	const auto none = [](const std::string&) { return false; };
	const std::vector<std::string> problems = CheckFlow(flow, library, none);
	ASSERT_FALSE(problems.empty());
	EXPECT_NE(problems.back().find("no approval before it"), std::string::npos) << problems.back();

	FlowGraph approved(registry);
	approved.name = "Approved";
	FlowNode* approval = approved.Add("NodeApproval");
	FlowNode* run = approved.Add("NodeProcess");
	run->Property("process")->value = "Calibrate";
	ASSERT_EQ(approved.Connect(kStartNodeId, kPin1, approval->id, kPin1), "");
	ASSERT_EQ(approved.Connect(approval->id, kPin1, run->id, kPin1), "");
	ASSERT_EQ(approved.Connect(approval->id, kPin2, kEndNodeId, kPin1), "");
	ASSERT_EQ(approved.Connect(run->id, kPin1, kEndNodeId, kPin1), "");
	ASSERT_EQ(approved.Connect(run->id, kPin2, kEndNodeId, kPin1), "");
	EXPECT_TRUE(CheckFlow(approved, library, none).empty());
}

TEST(BenchNodesSimulation, SimulatedStepsHandOnValuesAndAssertsReallyCheckThem)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto run = [&](const std::string& expected)
	{
		FlowGraph flow(registry);
		FlowNode* move = flow.Add("NodeHookLine");
		move->Property("line")->value = "moveabs X 12.5";
		move->Property("sim")->value = "X.position=12.5";
		FlowNode* check = flow.Add("NodeAssert");
		check->Property("value")->value = "X.position";
		check->Property("expected")->value = expected;
		check->Property("tolerance")->value = "0.002";
		EXPECT_EQ(flow.Connect(kStartNodeId, kPin1, move->id, kPin1), "");
		EXPECT_EQ(flow.Connect(move->id, kPin1, check->id, kPin1), "");
		EXPECT_EQ(flow.Connect(move->id, kPin2, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow.Connect(check->id, kPin1, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow.Connect(check->id, kPin2, kEndNodeId, kPin1), "");
		AgentServices services;
		FlowContext context;
		context.dryRun = true;
		context.simulate = true;
		context.services = &services;
		FlowRun flowRun(flow, std::move(context));
		flowRun.Start();
		flowRun.WaitUntilStopped();
		EXPECT_EQ(flowRun.Status(), RunStatus::Finished);
		return flowRun.Snapshot().states.at(check->id);
	};
	EXPECT_EQ(run("12.5"), NodeState::Done);
	EXPECT_EQ(run("99"), NodeState::DoneAlt) << "a wrong expected value fails";
}
