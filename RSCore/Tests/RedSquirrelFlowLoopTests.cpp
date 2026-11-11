#include <gtest/gtest.h>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"

using namespace redsquirrel;

namespace
{
	FlowNode* Add(FlowGraph& flow, const std::string& type, const std::map<std::string, std::string>& settings, const std::string& name = {})
	{
		FlowNode* node = flow.Add(type, name);
		EXPECT_NE(node, nullptr) << type;
		for (const auto& [key, value] : settings)
		{
			NodeProperty* property = node->Property(key);
			EXPECT_NE(property, nullptr) << type << "." << key;
			if (property != nullptr)
				property->value = value;
		}
		return node;
	}

	void Link(FlowGraph& flow, NodeId from, PinId pin, NodeId to)
	{
		EXPECT_EQ(flow.Connect(from, pin, to, kPin1), "");
	}

	RunSnapshot RunToStop(const FlowGraph& flow, FlowContext context, std::set<NodeId> breakpoints = {})
	{
		FlowRun run(flow, std::move(context));
		run.SetBreakpoints(std::move(breakpoints));
		run.Start();
		run.WaitUntilStopped();
		return run.Snapshot();
	}

	// Start -> ForEach(from) -> Counter sum += {{item}} -> back; Done -> End.
	struct SumFlow
	{
		std::unique_ptr<FlowGraph> flow;
		FlowNode* each = nullptr;
		FlowNode* add = nullptr;
	};

	SumFlow MakeSumFlow(const FlowRegistry& registry, const std::string& onError)
	{
		SumFlow made{ std::make_unique<FlowGraph>(registry) };
		made.each = Add(*made.flow, "NodeForEach", { { "from", "numbers" }, { "onError", onError } }, "each number");
		made.add = Add(*made.flow, "NodeCounter", { { "value", "sum" }, { "step", "{{item}}" } }, "add");
		Link(*made.flow, kStartNodeId, kPin1, made.each->id);
		Link(*made.flow, made.each->id, kPin1, made.add->id);
		Link(*made.flow, made.add->id, kPin1, made.each->id);
		Link(*made.flow, made.add->id, kPin2, made.each->id);
		Link(*made.flow, made.each->id, kPin2, kEndNodeId);
		return made;
	}
}

TEST(FlowLoops, ForEachOverJsonFindingsShowsEachRoundInTheRunView)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* each = Add(flow, "NodeForEach", { { "from", "checks" }, { "split", "json" }, { "path", "data.findings" }, { "itemTo", "finding" } });
	FlowNode* line = Add(flow, "NodeValue", { { "output", "lines" }, { "text", "{{lines}}{{finding.path}}:{{finding.line}} " } });
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, line->id);
	Link(flow, line->id, kPin1, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	FlowContext context;
	context.values["checks"] = R"({ "data": { "findings": [ { "path": "a.cpp", "line": 3 }, { "path": "b.h", "line": 12 } ] } })";
	const RunSnapshot snapshot = RunToStop(flow, std::move(context));
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.values.at("lines"), "a.cpp:3 b.h:12 ");
	ASSERT_EQ(snapshot.rounds.size(), 2u);
	EXPECT_EQ(snapshot.rounds[0].index, 1);
	EXPECT_EQ(snapshot.rounds[1].index, 2);
	EXPECT_NE(snapshot.rounds[1].item.find("b.h"), std::string::npos);
	EXPECT_FALSE(snapshot.rounds[1].open);
	bool sawLines = false;
	for (const auto& [key, value] : snapshot.rounds[0].changed)
		sawLines = sawLines || (key == "lines" && value == "a.cpp:3 ");
	EXPECT_TRUE(sawLines) << "a round lists the values it changed";
	EXPECT_EQ(snapshot.values.count("_loop." + std::to_string(each->id)), 0u) << "the loop forgets its place when it is done";
}

TEST(FlowLoops, ItemsCanBeCommasAndAnEmptyListRunsNothing)
{
	const FlowRegistry registry;
	SumFlow made = MakeSumFlow(registry, "pause");
	made.each->Property("split")->value = "commas";
	FlowContext context;
	context.values["numbers"] = "1, 2,3";
	context.values["sum"] = "0";
	RunSnapshot snapshot = RunToStop(*made.flow, context);
	EXPECT_EQ(snapshot.values.at("sum"), "6");

	FlowContext empty;
	empty.values["numbers"] = "";
	empty.values["sum"] = "0";
	snapshot = RunToStop(*made.flow, empty);
	EXPECT_EQ(snapshot.status, RunStatus::Finished);
	EXPECT_EQ(snapshot.values.at("sum"), "0");
	EXPECT_TRUE(snapshot.rounds.empty());
	EXPECT_EQ(snapshot.states.count(made.add->id), 0u) << "the body never ran";
}

TEST(FlowLoops, NestedLoopsRunEveryPairAndRecordTheirRounds)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* outer = Add(flow, "NodeForEach", { { "items", "A\nB" }, { "itemTo", "letter" } }, "letters");
	FlowNode* inner = Add(flow, "NodeForEach", { { "items", "1\n2\n3" }, { "itemTo", "digit" }, { "indexTo", "" } }, "digits");
	FlowNode* pair = Add(flow, "NodeValue", { { "output", "pairs" }, { "text", "{{pairs}}{{letter}}{{digit}} " } });
	Link(flow, kStartNodeId, kPin1, outer->id);
	Link(flow, outer->id, kPin1, inner->id);
	Link(flow, inner->id, kPin1, pair->id);
	Link(flow, pair->id, kPin1, inner->id);
	Link(flow, inner->id, kPin2, outer->id);
	Link(flow, outer->id, kPin2, kEndNodeId);
	EXPECT_EQ(flow.LoopsAround(pair->id), (std::vector<NodeId>{ inner->id, outer->id })) << "innermost first";
	const RunSnapshot snapshot = RunToStop(flow, FlowContext{});
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.values.at("pairs"), "A1 A2 A3 B1 B2 B3 ");
	EXPECT_EQ(std::count_if(snapshot.rounds.begin(), snapshot.rounds.end(), [&](const LoopRound& round) { return round.loop == inner->id; }), 6);
	EXPECT_EQ(std::count_if(snapshot.rounds.begin(), snapshot.rounds.end(), [&](const LoopRound& round) { return round.loop == outer->id; }), 2);
}

TEST(FlowLoops, TheIterationCapStopsALongList)
{
	const FlowRegistry registry;
	SumFlow made = MakeSumFlow(registry, "pause");
	made.each->Property("most")->value = "2";
	FlowContext context;
	context.values["numbers"] = "1\n2\n3";
	const RunSnapshot snapshot = RunToStop(*made.flow, context);
	EXPECT_EQ(snapshot.status, RunStatus::Paused);
	EXPECT_NE(snapshot.message.find("at most 2"), std::string::npos) << snapshot.message;
	EXPECT_EQ(snapshot.states.at(made.each->id), NodeState::Error);
}

TEST(FlowLoops, AFailedStepPausesSkipsTheItemOrBreaksTheLoop)
{
	const FlowRegistry registry;
	FlowContext context;
	context.values["numbers"] = "1\nx\n3";
	context.values["sum"] = "0";
	{
		SumFlow made = MakeSumFlow(registry, "pause");
		const RunSnapshot snapshot = RunToStop(*made.flow, context);
		EXPECT_EQ(snapshot.status, RunStatus::Paused);
		EXPECT_EQ(snapshot.states.at(made.add->id), NodeState::Error);
		EXPECT_EQ(snapshot.values.at("sum"), "1");
	}
	{
		SumFlow made = MakeSumFlow(registry, "skip");
		const RunSnapshot snapshot = RunToStop(*made.flow, context);
		ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
		EXPECT_EQ(snapshot.values.at("sum"), "4");
		EXPECT_NE(snapshot.values.at("loopErrors").find("x: add: the step is not a number"), std::string::npos) << snapshot.values.at("loopErrors");
		ASSERT_EQ(snapshot.rounds.size(), 3u);
		EXPECT_FALSE(snapshot.rounds[1].error.empty());
		EXPECT_TRUE(snapshot.rounds[2].error.empty());
	}
	{
		SumFlow made = MakeSumFlow(registry, "break");
		const RunSnapshot snapshot = RunToStop(*made.flow, context);
		ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
		EXPECT_EQ(snapshot.values.at("sum"), "1") << "nothing after the failed item";
		EXPECT_EQ(snapshot.values.count("_loop." + std::to_string(made.each->id) + ".break"), 0u);
	}
	{
		// The same in a sub-flow's runner.
		SumFlow made = MakeSumFlow(registry, "skip");
		FlowContext inline_ = context;
		EXPECT_EQ(RunFlowInline(*made.flow, inline_).state, NodeState::Done);
		EXPECT_EQ(inline_.values.at("sum"), "4");
	}
}

TEST(FlowLoops, AnOnErrorLinkCatchesAFailedStep)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* bad = Add(flow, "NodeCounter", { { "value", "count" }, { "step", "many" } }, "bad step");
	FlowNode* caught = Add(flow, "NodeValue", { { "output", "report" }, { "text", "{{error.step}} failed: {{error}}" } });
	Link(flow, kStartNodeId, kPin1, bad->id);
	Link(flow, bad->id, kPin1, kEndNodeId);
	Link(flow, bad->id, kPin2, kEndNodeId);
	EXPECT_EQ(flow.Connect(bad->id, kErrorPin, caught->id, kPin1), "");
	Link(flow, caught->id, kPin1, kEndNodeId);
	EXPECT_TRUE(flow.Problems().empty()) << flow.Problems().front();

	const LoadedFlow loaded = FlowFromXml(registry, FlowToXml(flow));
	ASSERT_NE(loaded.flow, nullptr);
	EXPECT_TRUE(loaded.warnings.empty());
	const RunSnapshot snapshot = RunToStop(*loaded.flow, FlowContext{});
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.values.at("report"), "bad step failed: the step is not a number");
	EXPECT_EQ(snapshot.states.at(bad->id), NodeState::Error) << "the run view still shows which step failed";
	FlowContext inline_;
	EXPECT_EQ(RunFlowInline(*loaded.flow, inline_).state, NodeState::Done);
	EXPECT_EQ(inline_.values.at("report"), "bad step failed: the step is not a number");
}

TEST(FlowLoops, ParallelBranchesRunOneAfterAnotherAndJoinMergesThem)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* split = Add(flow, "NodeParallel", { { "branches", "3" } });
	FlowNode* first = Add(flow, "NodeValue", { { "output", "a" }, { "text", "one{{order}}" } });
	FlowNode* firstMore = Add(flow, "NodeValue", { { "output", "order" }, { "text", "{{order}}a" } });
	FlowNode* second = Add(flow, "NodeValue", { { "output", "order" }, { "text", "{{order}}b" } });
	FlowNode* third = Add(flow, "NodeValue", { { "output", "order" }, { "text", "{{order}}c" } });
	FlowNode* join = Add(flow, "NodeJoin", { { "merge", "a\norder" } });
	FlowNode* after = Add(flow, "NodeValue", { { "output", "done" }, { "text", "{{order}}!" } });
	Link(flow, kStartNodeId, kPin1, split->id);
	Link(flow, split->id, 1, first->id);
	Link(flow, first->id, kPin1, firstMore->id);
	Link(flow, firstMore->id, kPin1, join->id);
	Link(flow, split->id, 2, second->id);
	Link(flow, second->id, kPin1, join->id);
	Link(flow, split->id, 3, third->id);
	Link(flow, third->id, kPin1, join->id);
	Link(flow, join->id, kPin1, after->id);
	Link(flow, after->id, kPin1, kEndNodeId);
	EXPECT_TRUE(flow.Problems().empty());
	const RunSnapshot snapshot = RunToStop(flow, FlowContext{});
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.values.at("done"), "abc!") << "branch 1 to its end, then 2, then 3, then after the Join once";
	EXPECT_EQ(snapshot.values.at("joined"), "### a\n\none\n\n### order\n\nabc\n\n");
	EXPECT_EQ(snapshot.visits.at(after->id), 1);
	EXPECT_EQ(snapshot.values.count(kParallelValue), 0u);
	EXPECT_EQ(snapshot.values.count(kDeferredValue), 0u);
	FlowContext inline_;
	EXPECT_EQ(RunFlowInline(flow, inline_).state, NodeState::Done);
	EXPECT_EQ(inline_.values.at("done"), "abc!") << "the same in a sub-flow";
}

TEST(FlowLoops, NestedParallelInsideALoop)
{
	const FlowRegistry registry;
	FlowGraph flow(registry);
	FlowNode* each = Add(flow, "NodeForEach", { { "items", "x\ny" } });
	FlowNode* outer = Add(flow, "NodeParallel", {});
	FlowNode* inner = Add(flow, "NodeParallel", {});
	FlowNode* a = Add(flow, "NodeValue", { { "output", "log" }, { "text", "{{log}}{{item}}a " } });
	FlowNode* b = Add(flow, "NodeValue", { { "output", "log" }, { "text", "{{log}}{{item}}b " } });
	FlowNode* innerJoin = Add(flow, "NodeJoin", {});
	FlowNode* c = Add(flow, "NodeValue", { { "output", "log" }, { "text", "{{log}}{{item}}c " } });
	FlowNode* outerJoin = Add(flow, "NodeJoin", {});
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, outer->id);
	Link(flow, outer->id, 1, inner->id);
	Link(flow, inner->id, 1, a->id);
	Link(flow, inner->id, 2, b->id);
	Link(flow, a->id, kPin1, innerJoin->id);
	Link(flow, b->id, kPin1, innerJoin->id);
	Link(flow, innerJoin->id, kPin1, outerJoin->id);
	Link(flow, outer->id, 2, c->id);
	Link(flow, c->id, kPin1, outerJoin->id);
	Link(flow, outerJoin->id, kPin1, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	const RunSnapshot snapshot = RunToStop(flow, FlowContext{});
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.values.at("log"), "xa xb xc ya yb yc ");
}

TEST(FlowLoops, BreakpointsStepAndCancelWorkInsideALoop)
{
	const FlowRegistry registry;
	SumFlow made = MakeSumFlow(registry, "pause");
	FlowContext context;
	context.values["numbers"] = "1\n2\n3\n4";
	context.values["sum"] = "0";
	FlowRun run(*made.flow, context);
	run.SetBreakpoints({ made.add->id });
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().values.at("sum"), "0") << "paused before the first round's step";
	run.Continue();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused) << "the breakpoint holds again in the next round";
	EXPECT_EQ(run.Snapshot().values.at("sum"), "1");
	run.Step();   // the step of round 2, then a pause before the loop node
	run.WaitUntilStopped();
	EXPECT_EQ(run.Snapshot().values.at("sum"), "3");
	EXPECT_EQ(run.Snapshot().pending.front(), made.each->id);
	run.Cancel();   // mid-loop
	run.WaitUntilStopped();
	const RunSnapshot snapshot = run.Snapshot();
	EXPECT_EQ(snapshot.status, RunStatus::Cancelled);
	EXPECT_EQ(snapshot.values.at("sum"), "3");
	EXPECT_EQ(snapshot.values.at("index"), "2");
}

TEST(FlowLoops, ADryRunGoesRoundTheLoopAndSkipsTheRealSteps)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	FlowGraph flow(registry);
	FlowNode* each = Add(flow, "NodeForEach", { { "items", "a.cpp\nb.cpp\nc.cpp" }, { "itemTo", "file" } });
	FlowNode* scan = Add(flow, "NodeCommand", { { "command", "file_overview" }, { "arguments", R"({ "path": "{{file}}" })" } });
	FlowNode* ask = Add(flow, "NodePrompt", { { "prompt", "{{commandResult}}" } });
	Link(flow, kStartNodeId, kPin1, each->id);
	Link(flow, each->id, kPin1, scan->id);
	Link(flow, scan->id, kPin1, ask->id);
	Link(flow, scan->id, kPin2, each->id);
	Link(flow, ask->id, kPin1, each->id);
	Link(flow, each->id, kPin2, kEndNodeId);
	FlowContext context;
	context.dryRun = true;
	const RunSnapshot snapshot = RunToStop(flow, std::move(context), {});
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.visits.at(scan->id), 3);
	EXPECT_EQ(snapshot.stubbed.count(scan->id), 1u);
	EXPECT_EQ(snapshot.stubbed.count(ask->id), 1u);
	EXPECT_EQ(snapshot.rounds.size(), 3u);
	EXPECT_TRUE(ask->NeedsModel());

	// A breakpoint in the body of a dry run pauses there too.
	FlowContext again;
	again.dryRun = true;
	const RunSnapshot paused = RunToStop(flow, std::move(again), { ask->id });
	EXPECT_EQ(paused.status, RunStatus::Paused);
	EXPECT_EQ(paused.values.at("file"), "a.cpp");
}
