#include <gtest/gtest.h>

#include <algorithm>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelIntegrationJson.h"
#include "RedSquirrelIntegrationPlaybook.h"
#include "RedSquirrelIntegrationRunner.h"
#include "RedSquirrelIntegrationSimulator.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	// A set with two tests, a data table, inputs and every kind of expectation that has a node form.
	TestSetSpec ItPlaybookSet()
	{
		TestSetSpec set;
		set.name = "Gantry moves";
		set.setup[3].axes = { "X" };
		TestCaseSpec move;
		move.name = "Move X";
		move.target = "MoveX";
		move.precondition.homedAxes = { "X" };
		move.budgetMilliseconds = 4000;
		move.inputs = { { "Motion", "Target", "row.target" }, { "Motion", "Speed", "100" } };
		TestExpectation end;
		TestExpectation position;
		position.kind = ExpectationKind::AxisPosition;
		position.subject = "X";
		position.expected = "row.target";
		position.tolerance = "0.002";
		TestExpectation data;
		data.kind = ExpectationKind::DataValue;
		data.subject = "Move.result";
		data.op = "range";
		data.minimum = "1";
		data.maximum = "row.top";
		TestExpectation log;
		log.kind = ExpectationKind::LogClean;
		log.noWarnings = true;
		log.allow = { "known line" };
		TestExpectation path;
		path.kind = ExpectationKind::NodePath;
		path.subject = "MoveX/Finish";
		TestExpectation timing;
		timing.kind = ExpectationKind::Timing;
		timing.subject = "Move";
		timing.maximum = "300";
		move.expectations = { end, position, data, log, path, timing };
		TestCaseSpec negative;
		negative.name = "Move X outside";
		negative.target = "MoveX";
		negative.perRow = false;
		TestExpectation failing;
		failing.expected = "Error";
		TestExpectation equals;
		equals.kind = ExpectationKind::DataValue;
		equals.subject = "Move.result";
		equals.expected = "none";
		negative.expectations = { failing, equals };
		set.tests = { move, negative };
		set.table.EnsureColumn("target", ColumnRole::Input);
		set.table.EnsureColumn("top", ColumnRole::Note);
		for (const char* target : { "10", "20", "30" })
		{
			const std::size_t row = set.table.AddRow(std::string("to ") + target);
			set.table.SetCell(row, "target", target);
			set.table.SetCell(row, "top", "50");
		}
		return set;
	}

	// The playbooks through their files and back, as the library keeps them.
	TestSetPlaybook ItPlaybookThroughXml(const FlowRegistry& registry, const TestSetPlaybook& made)
	{
		TestSetPlaybook loaded;
		loaded.main = FlowFromXml(registry, FlowToXml(*made.main)).flow;
		loaded.setup = FlowFromXml(registry, FlowToXml(*made.setup)).flow;
		loaded.teardown = FlowFromXml(registry, FlowToXml(*made.teardown)).flow;
		return loaded;
	}

	std::vector<std::string> ItPlaybookTypes(const FlowGraph& graph)
	{
		std::vector<std::string> types;
		for (const std::unique_ptr<FlowNode>& node : graph.Nodes())
			types.push_back(node->name + ":" + node->Type());
		return types;
	}

	const FlowNode* ItPlaybookNode(const FlowGraph& graph, const std::string& name)
	{
		for (const std::unique_ptr<FlowNode>& node : graph.Nodes())
			if (node->name == name)
				return node.get();
		return nullptr;
	}

	FlowNode* ItPlaybookEdit(FlowGraph& graph, const std::string& name)
	{
		return const_cast<FlowNode*>(ItPlaybookNode(graph, name));
	}
}

#define IT_PLAYBOOK_REGISTRY() \
	FlowRegistry registry; \
	RegisterAgentNodes(registry); \
	if (!MissingPlaybookNodeTypes(registry).empty()) \
		GTEST_SKIP() << "this build has no test nodes (TestBench)"

TEST(IntegrationPlaybook, ASetIsBuiltFromTheExistingNodesInTheOrderOfTheSpec)
{
	IT_PLAYBOOK_REGISTRY();
	const TestSetPlaybook made = BuildPlaybook(registry, ItPlaybookSet());
	ASSERT_NE(made.main, nullptr);
	ASSERT_NE(made.setup, nullptr);
	ASSERT_NE(made.teardown, nullptr);
	EXPECT_EQ(made.main->name, "Gantry moves");
	EXPECT_EQ(made.setup->name, "Gantry moves - Setup");
	// Follow the main chain from Start: the first pin of each node leads on.
	std::vector<std::string> chain;
	NodeId at = kStartNodeId;
	for (int guard = 0; guard < 100 && at != kEndNodeId; ++guard)
	{
		const FlowNode* node = made.main->Find(at);
		ASSERT_NE(node, nullptr);
		chain.push_back(node->Type());
		const bool loop = (node->Type() == "NodeForEach");
		NodeId next = 0;
		for (const NodeLink& link : node->connections)
			if (link.outputPin == (loop && chain.size() > 0 ? kPin2 : kPin1) || (!loop && next == 0))
				next = link.target;
		// A loop is left by its second output (Done); inside the loop the chain is not followed here.
		if (loop)
			for (const NodeLink& link : node->connections)
				if (link.outputPin == kPin2)
					next = link.target;
		at = next;
		if (at == 0)
			break;
	}
	EXPECT_EQ(chain, (std::vector<std::string>{ "NodeStart", "NodeValue", "NodeAppStart", "NodeSubflow", "NodeForEach", "NodeForEach", "NodeSubflow", "NodeAppStop" }));
	// The body of the first loop: inputs, the process, the readbacks and checks, then back to the loop.
	const FlowNode* loop = ItPlaybookNode(*made.main, "T1 rows");
	ASSERT_NE(loop, nullptr);
	EXPECT_EQ(loop->Text("split"), "json");
	EXPECT_EQ(loop->List("items").size(), 3u);
	EXPECT_EQ(loop->List("items")[1], R"({"target":"20","top":"50"})");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 input 1")->Text("line"), "param.set Motion Target {{item.target}}");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 input 2")->Text("line"), "param.set Motion Speed 100");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 run")->Text("process"), "MoveX");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 run")->Text("seconds"), "4");   // the budget
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 1")->Text("expected"), "passed");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 read 2")->Text("line"), "get \"Axis X/Position\"");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 2")->Text("expected"), "{{item.target}}");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 2")->Text("tolerance"), "0.002");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 read 3")->Text("line"), "data.get Move result");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 3 min")->Text("op"), ">=");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 3 max")->Text("expected"), "{{item.top}}");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 4")->Text("op"), "!contains");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 4 warn")->Text("expected"), "WARN");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 read 5")->Text("line"), "process.trace");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 5")->Text("op"), "contains");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 check 6"), nullptr);   // a timing has no node: the Process node's seconds are its budget
	// The second test is not data-driven: one item.
	EXPECT_EQ(ItPlaybookNode(*made.main, "T2 rows")->List("items").size(), 1u);
	EXPECT_EQ(ItPlaybookNode(*made.main, "T2 check 1")->Text("expected"), "failed");
	// Setup and Teardown are playbooks of their own.
	EXPECT_EQ(ItPlaybookNode(*made.main, "Setup")->Text("flow"), "Gantry moves - Setup");
	EXPECT_EQ(ItPlaybookNode(*made.main, "Teardown")->Text("flow"), "Gantry moves - Teardown");
	const std::vector<std::string> setup = ItPlaybookTypes(*made.setup);
	EXPECT_NE(std::find(setup.begin(), setup.end(), "remember-state #1:NodeHookLine"), setup.end());
	EXPECT_NE(std::find(setup.begin(), setup.end(), "home-axes #4:NodeProcess"), setup.end());
	EXPECT_EQ(ItPlaybookNode(*made.setup, "sim-on #2")->Text("line"), "sim.on");
	EXPECT_EQ(ItPlaybookNode(*made.setup, "home-axes #4")->Text("process"), "HomeX");
	EXPECT_EQ(ItPlaybookNode(*made.teardown, "restore-params #1")->Text("line"), "param.set Motion Target {{mem.Motion.Target}}");
	EXPECT_EQ(ItPlaybookNode(*made.teardown, "dirty-check #4")->Text("line"), "app.dirty");
}

TEST(IntegrationPlaybook, ASetGoesToAPlaybookAndBackUnchanged)
{
	IT_PLAYBOOK_REGISTRY();
	const TestSetSpec set = ItPlaybookSet();
	const TestSetPlaybook made = BuildPlaybook(registry, set);
	ASSERT_NE(made.main, nullptr);
	// Straight from the graphs.
	std::vector<std::string> notes;
	const TestSetSpec direct = ReadPlaybook(*made.main, made.setup.get(), made.teardown.get(), &notes);
	EXPECT_EQ(TestSetToJson(direct), TestSetToJson(set));
	EXPECT_TRUE(notes.empty());
	// And through the XML files of the playbook library.
	const TestSetPlaybook loaded = ItPlaybookThroughXml(registry, made);
	ASSERT_NE(loaded.main, nullptr);
	const TestSetSpec back = ReadPlaybook(*loaded.main, loaded.setup.get(), loaded.teardown.get(), &notes);
	EXPECT_EQ(TestSetToJson(back), TestSetToJson(set));
	EXPECT_TRUE(notes.empty());
	// Everything the model holds: the allow list and the step-less timing live in the model node, not in the nodes.
	EXPECT_EQ(back.tests[0].expectations[3].allow, (std::vector<std::string>{ "known line" }));
	EXPECT_EQ(back.tests[0].expectations[5].maximum, "300");
	EXPECT_EQ(back.setup[3].axes, (std::vector<std::string>{ "X" }));
	EXPECT_EQ(back.table.rows.size(), 3u);
}

TEST(IntegrationPlaybook, EditingThePlaybookChangesTheSet)
{
	IT_PLAYBOOK_REGISTRY();
	TestSetPlaybook made = BuildPlaybook(registry, ItPlaybookSet());
	ASSERT_NE(made.main, nullptr);
	FlowGraph& main = *made.main;
	ItPlaybookEdit(main, "T1 check 2")->Property("tolerance")->value = "0.01";
	ItPlaybookEdit(main, "T1 check 2")->Property("expected")->value = "{{item.top}}";
	ItPlaybookEdit(main, "T1 run")->Property("process")->value = "MoveXFast";
	ItPlaybookEdit(main, "T1 run")->Property("seconds")->value = "9";
	ItPlaybookEdit(main, "T1 input 2")->Property("line")->value = "param.set Motion Speed 250";
	ItPlaybookEdit(main, "T1 check 3 min")->Property("expected")->value = "2";
	ItPlaybookEdit(main, "T2 check 2")->Property("expected")->value = "ok";
	ItPlaybookEdit(main, "T2 check 2")->Property("op")->value = "!=";
	ItPlaybookEdit(main, "T1 rows")->Property("items")->value = "{\"target\":\"5\",\"top\":\"9\"}\n{\"target\":\"6\",\"top\":\"9\"}";
	ASSERT_TRUE(main.Remove(ItPlaybookNode(main, "T1 check 5")->id));   // a check removed on the canvas
	ASSERT_TRUE(main.Remove(ItPlaybookNode(main, "T1 read 5")->id));
	std::vector<std::string> notes;
	const TestSetSpec edited = ReadPlaybook(main, made.setup.get(), made.teardown.get(), &notes);
	ASSERT_EQ(edited.tests.size(), 2u);
	const TestCaseSpec& move = edited.tests[0];
	EXPECT_EQ(move.target, "MoveXFast");
	EXPECT_EQ(move.budgetMilliseconds, 9000);
	EXPECT_EQ(move.inputs[1].value, "250");
	EXPECT_EQ(move.inputs[0].value, "row.target");   // untouched, still a column
	EXPECT_EQ(move.expectations[1].tolerance, "0.01");
	EXPECT_EQ(move.expectations[1].expected, "row.top");
	EXPECT_EQ(move.expectations[2].minimum, "2");
	EXPECT_EQ(move.expectations[2].maximum, "row.top");
	ASSERT_EQ(move.expectations.size(), 5u);   // the node-path check is gone
	EXPECT_EQ(move.expectations[3].kind, ExpectationKind::LogClean);
	EXPECT_EQ(move.expectations[4].kind, ExpectationKind::Timing);
	EXPECT_EQ(edited.tests[1].expectations[1].op, "!=");
	EXPECT_EQ(edited.tests[1].expectations[1].expected, "ok");
	ASSERT_EQ(edited.table.rows.size(), 2u);
	EXPECT_EQ(edited.table.Row(1).at("target"), "6");
	EXPECT_EQ(edited.table.Row(1).at("top"), "9");
	EXPECT_TRUE(std::any_of(notes.begin(), notes.end(), [](const std::string& note) { return note.find("Reaches MoveX/Finish") != std::string::npos; }));
}

TEST(IntegrationPlaybook, ADeletedTestAndAReorderedSetupAreRead)
{
	IT_PLAYBOOK_REGISTRY();
	TestSetPlaybook made = BuildPlaybook(registry, ItPlaybookSet());
	ASSERT_NE(made.main, nullptr);
	ASSERT_TRUE(made.main->Remove(ItPlaybookNode(*made.main, "T2 rows")->id));
	ASSERT_TRUE(made.setup->Remove(ItPlaybookNode(*made.setup, "sim-on #2")->id));   // a Setup step deleted
	const TestSetSpec edited = ReadPlaybook(*made.main, made.setup.get(), made.teardown.get());
	ASSERT_EQ(edited.tests.size(), 1u);
	EXPECT_EQ(edited.tests[0].name, "Move X");
	ASSERT_EQ(edited.setup.size(), 3u);
	EXPECT_EQ(edited.setup[0].kind, PlanStepKind::RememberState);
	EXPECT_EQ(edited.setup[1].kind, PlanStepKind::ResetAll);
	EXPECT_EQ(edited.setup[2].kind, PlanStepKind::HomeAxes);
	EXPECT_EQ(edited.setup[2].axes, (std::vector<std::string>{ "X" }));
}

TEST(IntegrationPlaybook, APlaybookThatIsNotATestSetAndABuildWithoutTestNodesSayWhy)
{
	FlowRegistry bare;   // no APACE and Test nodes registered
	const TestSetPlaybook none = BuildPlaybook(bare, ItPlaybookSet());
	EXPECT_EQ(none.main, nullptr);
	ASSERT_EQ(none.notes.size(), 1u);
	EXPECT_NE(none.notes[0].find("NodeProcess"), std::string::npos);
	EXPECT_FALSE(MissingPlaybookNodeTypes(bare).empty());
	FlowGraph plain(bare);
	std::vector<std::string> notes;
	const TestSetSpec set = ReadPlaybook(plain, nullptr, nullptr, &notes);
	EXPECT_TRUE(set.tests.empty());
	ASSERT_EQ(notes.size(), 1u);
	EXPECT_NE(notes[0].find("not made from a test set"), std::string::npos);
}

TEST(IntegrationPlaybook, APlaybookAsATestTargetIsAPlaybookNodeAndRoundTrips)
{
	IT_PLAYBOOK_REGISTRY();
	TestSetSpec set;
	set.name = "Uses a playbook";
	TestCaseSpec test;
	test.name = "Calibration";
	test.targetKind = TestTargetKind::Playbook;
	test.target = "Calibrate X";
	set.tests = { test };
	const TestSetPlaybook made = BuildPlaybook(registry, set);
	ASSERT_NE(made.main, nullptr);
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 run")->Type(), "NodeSubflow");
	EXPECT_EQ(ItPlaybookNode(*made.main, "T1 run")->Text("flow"), "Calibrate X");
	const TestSetSpec back = ReadPlaybook(*made.main, made.setup.get(), made.teardown.get());
	EXPECT_EQ(TestSetToJson(back), TestSetToJson(set));
}

TEST(IntegrationVerified, APlaybookNeedsThreeGreenRunsInARowAndAPerson)
{
	VerifiedPlaybooks verified;
	EXPECT_FALSE(verified.IsVerified("Calibrate", "v1"));
	EXPECT_EQ(verified.Status("Calibrate", "v1").reason, "no run of this version");
	verified.RecordRun("Calibrate", { "v1", true, true, "t1" });
	verified.RecordRun("Calibrate", { "v1", true, true, "t2" });
	EXPECT_EQ(verified.Status("Calibrate", "v1").reason, "2 of 3 green runs in a row");
	verified.RecordRun("Calibrate", { "v1", true, true, "t3" });
	EXPECT_EQ(verified.Status("Calibrate", "v1").greenInARow, 3);
	EXPECT_FALSE(verified.IsVerified("Calibrate", "v1"));   // green is not enough
	EXPECT_EQ(verified.Status("Calibrate", "v1").reason, "not approved by a person yet");
	std::string problem;
	EXPECT_FALSE(verified.Approve("Calibrate", "v1", "", "t4", problem));   // a person has to say who
	EXPECT_NE(problem.find("person"), std::string::npos);
	EXPECT_TRUE(verified.Approve("Calibrate", "v1", "Karin", "t4", problem));
	EXPECT_TRUE(verified.IsVerified("Calibrate", "v1"));
	EXPECT_EQ(verified.Approvals("Calibrate").size(), 1u);
	EXPECT_EQ(verified.Approvals("Calibrate")[0].by, "Karin");
	// A changed playbook is a new version: nothing carries over.
	EXPECT_FALSE(verified.IsVerified("Calibrate", "v2"));
	// A red run breaks the streak, and three new green ones restore it (the approval of that version stays).
	verified.RecordRun("Calibrate", { "v1", false, true, "t5" });
	EXPECT_FALSE(verified.IsVerified("Calibrate", "v1"));
	EXPECT_EQ(verified.Status("Calibrate", "v1").greenInARow, 0);
	for (const char* at : { "t6", "t7", "t8" })
		verified.RecordRun("Calibrate", { "v1", true, true, at });
	EXPECT_TRUE(verified.IsVerified("Calibrate", "v1"));
	// A run outside simulation does not count, in either direction.
	verified.RecordRun("Calibrate", { "v1", false, false, "t9" });
	EXPECT_TRUE(verified.IsVerified("Calibrate", "v1"));
	verified.RecordRun("Calibrate", { "v1", true, false, "t10" });
	EXPECT_EQ(verified.Status("Calibrate", "v1").greenInARow, 3);
	verified.Withdraw("Calibrate", "v1");
	EXPECT_FALSE(verified.IsVerified("Calibrate", "v1"));
	// Saved and read back.
	EXPECT_TRUE(verified.Approve("Calibrate", "v1", "Karin", "t11", problem));
	const VerifiedPlaybooks again = VerifiedPlaybooks::FromJson(verified.ToJson());
	EXPECT_TRUE(again.IsVerified("Calibrate", "v1"));
	EXPECT_EQ(again.ToJson(), verified.ToJson());
	EXPECT_FALSE(VerifiedPlaybooks::FromJson(Json(3)).IsVerified("Calibrate", "v1"));
}

TEST(IntegrationVerified, TheVersionIgnoresTheLayoutButNotTheContent)
{
	IT_PLAYBOOK_REGISTRY();
	TestSetPlaybook made = BuildPlaybook(registry, ItPlaybookSet());
	ASSERT_NE(made.main, nullptr);
	const std::string version = PlaybookVersionOf(FlowToXml(*made.main));
	EXPECT_EQ(version.size(), 16u);
	ItPlaybookEdit(*made.main, "T1 run")->position.x += 500.0f;
	EXPECT_EQ(PlaybookVersionOf(FlowToXml(*made.main)), version);   // moved on the canvas: the same playbook
	ItPlaybookEdit(*made.main, "T1 run")->Property("seconds")->value = "5";
	EXPECT_NE(PlaybookVersionOf(FlowToXml(*made.main)), version);
}

TEST(IntegrationVerified, ATestMayNameAPlaybookOnlyWhenItIsVerified)
{
	TestSetSpec set;
	set.name = "Uses playbooks";
	TestCaseSpec plain;
	plain.name = "Plain";
	plain.target = "MoveX";
	TestCaseSpec usesGood;
	usesGood.name = "Good";
	usesGood.targetKind = TestTargetKind::Playbook;
	usesGood.target = "Good playbook";
	TestCaseSpec usesNew;
	usesNew.name = "New";
	usesNew.targetKind = TestTargetKind::Playbook;
	usesNew.target = "New playbook";
	TestCaseSpec usesGone;
	usesGone.name = "Gone";
	usesGone.targetKind = TestTargetKind::Playbook;
	usesGone.target = "Gone playbook";
	set.tests = { plain, usesGood, usesNew, usesGone };
	VerifiedPlaybooks verified;
	std::string problem;
	for (const char* at : { "a", "b", "c" })
		verified.RecordRun("Good playbook", { "v1", true, true, at });
	verified.Approve("Good playbook", "v1", "Karin", "d", problem);
	verified.RecordRun("New playbook", { "v1", true, true, "a" });
	const auto versionOf = [](const std::string& name) { return (name == "Gone playbook" ? std::string() : std::string("v1")); };
	const std::vector<std::string> problems = PlaybookTargetProblems(set, verified, versionOf);
	ASSERT_EQ(problems.size(), 2u);
	EXPECT_NE(problems[0].find("New: the playbook New playbook is not Verified (1 of 3 green runs in a row)"), std::string::npos);
	EXPECT_NE(problems[1].find("does not exist"), std::string::npos);

	// The runner says the same, and touches nothing.
	SimulatorBackend machine;
	RunOptions options;
	options.verified = &verified;
	options.playbookVersion = versionOf;
	int ran = 0;
	options.runPlaybook = [&ran](const std::string&, const RowValues&, int, TestObservation& observation)
	{
		++ran;
		observation.ran = true;
		observation.endState = "Done";
		return BackendReply::Done();
	};
	const TestRunResult refused = RunTestUnit(set, { 2, -1 }, machine, options);
	EXPECT_EQ(refused.state, RunState::NotRunPrecondition);
	EXPECT_NE(refused.detail.find("is not Verified"), std::string::npos);
	EXPECT_EQ(ran, 0);
	EXPECT_TRUE(machine.Calls().empty());
	const TestRunResult missing = RunTestUnit(set, { 3, -1 }, machine, options);
	EXPECT_EQ(missing.state, RunState::NotRunPrecondition);
	// A Verified one runs through the hook, and the result names the playbook and its version.
	const TestRunResult good = RunTestUnit(set, { 1, -1 }, machine, options);
	EXPECT_EQ(good.state, RunState::Passed) << good.detail;
	EXPECT_EQ(ran, 1);
	EXPECT_EQ(good.playbook, "Good playbook");
	EXPECT_EQ(good.playbookVersion, "v1");
	EXPECT_EQ(machine.Calls().back(), "app.dirty");   // Setup and Teardown ran around it
	// Without a runner, nothing runs either.
	RunOptions noRunner = options;
	noRunner.runPlaybook = nullptr;
	EXPECT_EQ(RunTestUnit(set, { 1, -1 }, machine, noRunner).state, RunState::NotRunUnavailable);
	// A playbook test has to be Verified in the version that exists now: another version is not.
	RunOptions changed = options;
	changed.playbookVersion = [](const std::string&) { return std::string("v2"); };
	EXPECT_EQ(RunTestUnit(set, { 1, -1 }, machine, changed).state, RunState::NotRunPrecondition);
}
