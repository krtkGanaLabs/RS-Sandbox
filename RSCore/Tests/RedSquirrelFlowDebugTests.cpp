#include <gtest/gtest.h>

#include <filesystem>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPrNodes.h"

using namespace redsquirrel;

namespace
{
	// Start -> Value "a" -> Command (a step a dry run skips) -> Value "b" -> End.
	std::unique_ptr<FlowGraph> SmallFlow(const FlowRegistry& registry, NodeId& first, NodeId& command, NodeId& last)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		FlowNode* a = flow->Add("NodeValue", "a");
		FlowNode* tool = flow->Add("NodeCommand", "tool");
		FlowNode* b = flow->Add("NodeValue", "b");
		a->Property("output")->value = "x";
		a->Property("text")->value = "hello";
		b->Property("output")->value = "y";
		b->Property("text")->value = "{{x}} again";
		EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, a->id, kPin1), "");
		EXPECT_EQ(flow->Connect(a->id, kPin1, tool->id, kPin1), "");
		EXPECT_EQ(flow->Connect(tool->id, kPin1, b->id, kPin1), "");
		EXPECT_EQ(flow->Connect(tool->id, kPin2, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow->Connect(b->id, kPin1, kEndNodeId, kPin1), "");
		first = a->id;
		command = tool->id;
		last = b->id;
		return flow;
	}
}

TEST(FlowDebug, DryRunSkipsEverythingButLogicAndMarksIt)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	NodeId first = 0, command = 0, last = 0;
	const auto flow = SmallFlow(registry, first, command, last);
	FlowContext context;
	context.dryRun = true;
	FlowRun run(*flow, std::move(context));
	run.Start();
	run.WaitUntilStopped();
	const RunSnapshot snapshot = run.Snapshot();
	EXPECT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	EXPECT_EQ(snapshot.stubbed.count(command), 1u);
	EXPECT_EQ(snapshot.stubbed.count(first), 0u);
	EXPECT_EQ(snapshot.values.at("y"), "hello again");
	EXPECT_EQ(snapshot.outputs.at(first), "x = hello");
}

TEST(FlowDebug, BreakpointPausesBeforeTheNodeAndStepRunsOneNode)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	NodeId first = 0, command = 0, last = 0;
	const auto flow = SmallFlow(registry, first, command, last);
	FlowContext context;
	context.dryRun = true;
	FlowRun run(*flow, std::move(context));
	run.SetBreakpoints({ last });
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().states.count(last) == 0 || run.Snapshot().states.at(last) == NodeState::Idle, true) << "paused before it";
	EXPECT_EQ(run.Snapshot().states.at(command), NodeState::Done);
	run.Step();   // runs the node at the breakpoint, then pauses before the next
	run.WaitUntilStopped();
	EXPECT_EQ(run.Snapshot().states.at(last), NodeState::Done);
	run.Continue();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
}

TEST(FlowDebug, StepStartsARunOneNodeAtATime)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	NodeId first = 0, command = 0, last = 0;
	const auto flow = SmallFlow(registry, first, command, last);
	FlowContext context;
	context.dryRun = true;
	FlowRun run(*flow, std::move(context));
	run.Step();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().states.at(kStartNodeId), NodeState::Done);
	run.Step();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Snapshot().states.at(first), NodeState::Done);
	EXPECT_EQ(run.Snapshot().states.count(command) == 0 || run.Snapshot().states.at(command) == NodeState::Idle, true);
}

TEST(PrFlowFiles, PresetsAreRealFlowsThatReadBackAsTheSamePrFlow)
{
	for (const PrFlow& preset : BuiltInPrFlows())
	{
		const auto graph = PrFlowToGraph(PrFlowRegistry(), preset);
		ASSERT_TRUE(graph != nullptr);
		EXPECT_TRUE(graph->Problems().empty()) << preset.name << ": " << graph->Problems().front();
		const LoadedFlow loaded = FlowFromXml(PrFlowRegistry(), FlowToXml(*graph));
		ASSERT_TRUE(loaded.flow != nullptr);
		const std::optional<PrFlow> back = PrFlowFromGraph(*loaded.flow);
		ASSERT_TRUE(back.has_value()) << preset.name;
		EXPECT_EQ(back->name, preset.name);
		EXPECT_EQ(back->header, preset.header);
		EXPECT_EQ(back->footer, preset.footer);
		EXPECT_EQ(back->extra, preset.extra);
		EXPECT_EQ(back->cardsOn, preset.cardsOn);
	}
}

TEST(PrFlowFiles, FirstUseWritesTheFiveFlowsAndTheStudioStillLoadsThem)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_prflowfiles";
	std::filesystem::remove_all(root);
	const std::vector<PrFlow> flows = LoadPrFlows(root);
	EXPECT_EQ(flows.size(), BuiltInPrFlows().size());
	int files = 0;
	for (const auto& entry : std::filesystem::directory_iterator(PrFlowsFolder(root)))
		files += entry.path().extension() == ".xml" ? 1 : 0;
	EXPECT_EQ(files, 5);
	PrFlow mine = *FindPrFlow("Describe");
	mine.footer = "Short.";
	std::string error;
	ASSERT_TRUE(SavePrFlow(root, mine, error)) << error;
	for (const PrFlow& loaded : LoadPrFlows(root))
		if (loaded.name == "Describe")
			EXPECT_EQ(loaded.footer, "Short.");
	std::filesystem::remove_all(root);
}
