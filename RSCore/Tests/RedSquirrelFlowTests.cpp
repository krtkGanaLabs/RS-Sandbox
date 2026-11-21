#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"

using namespace redsquirrel;

namespace
{
	// Writes a value, and fails a set number of times first, to drive the runner.
	class NodeTestStep : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Writes a value; for tests.";
		static constexpr std::string_view typeSummary = "Writes a value";
		NodeTestStep()
		{
			AddProperty({ "key", "Key", PropertyKind::Text, "result" });
			AddProperty({ "value", "Value", PropertyKind::Text, "done" });
			AddProperty({ "failures", "Fails first", PropertyKind::Number, "0" });
		}
		NodeResult Execute(FlowContext& context) override
		{
			if (failed < Number("failures"))
			{
				++failed;
				return "not yet";
			}
			context.values[Text("key")] = Text("value") + context.values["feedback"];
			return NodeState::Done;
		}
		int failed = 0;
	};

	// Works for a while like an agent and takes a steering note between its steps.
	class NodeTestListen : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription = "Waits for a steering note; for tests.";
		static constexpr std::string_view typeSummary = "Waits for a note";
		NodeResult Execute(FlowContext& context) override
		{
			for (int step = 0; step < 400 && !context.Cancelled(); ++step)
			{
				if (const std::optional<std::string> note = context.steering->Take())
				{
					context.values["note"] = *note;
					context.steering->Answer("Added to the running step");
					return NodeState::Done;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return NodeState::Done;
		}
	};

	FlowRegistry TestRegistry()
	{
		FlowRegistry registry;
		registry.Register<NodeTestStep>("Test/TestStep");
		registry.Register<NodeTestListen>("Test/TestListen");
		return registry;
	}

	// Start -> Plan -> Approve -> End, rejected goes back to Plan.
	std::unique_ptr<FlowGraph> PlanFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Plan";
		FlowNode* plan = flow->Add("NodeTestStep", "Plan", { 150, 0 });
		plan->Property("key")->value = "plan";
		plan->Property("value")->value = "step 1";
		FlowNode* approve = flow->Add("NodeApproval", "Approve plan", { 300, 0 });
		EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, plan->id, kPin1), "");
		EXPECT_EQ(flow->Connect(plan->id, kPin1, approve->id, kPin1), "");
		EXPECT_EQ(flow->Connect(approve->id, kPin1, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow->Connect(approve->id, kPin2, plan->id, kPin1), "");
		return flow;
	}
}

TEST(RedSquirrelFlow, IdsArePackedLikeApace)
{
	EXPECT_EQ(InputPinKey(5, 1), 0x01000005u);
	EXPECT_EQ(OutputPinKey(5, 1), 0x81000005u);
	EXPECT_EQ(LinkKey(5, 1, 6, 1), 0x8100000501000006ull);
}

TEST(RedSquirrelFlow, GraphsCheckTheirLinksAndProblems)
{
	const FlowRegistry registry = TestRegistry();
	FlowGraph flow(registry);
	const auto has = [&](const std::string& problem)
	{
		const std::vector<std::string> problems = flow.Problems();
		return std::find(problems.begin(), problems.end(), problem) != problems.end();
	};
	EXPECT_TRUE(has("Node \"End\" cannot be reached from Start"));
	EXPECT_TRUE(has("Dead end at node \"Start\""));
	FlowNode* step = flow.Add("NodeTestStep");
	EXPECT_EQ(step->id, 3u);
	EXPECT_EQ(flow.Add("NodeStart"), nullptr);
	EXPECT_EQ(flow.Add("NodeMissing"), nullptr);
	EXPECT_EQ(flow.Connect(step->id, kPin1, step->id, kPin1), "a node cannot link to itself");
	EXPECT_EQ(flow.Connect(step->id, kPin2, kEndNodeId, kPin1), "no such pin");
	EXPECT_EQ(flow.Connect(kStartNodeId, kPin1, step->id, kPin1), "");
	EXPECT_EQ(flow.Connect(kStartNodeId, kPin1, step->id, kPin1), "already linked");
	EXPECT_TRUE(has("Dead end at node \"TestStep\""));
	flow.Connect(step->id, kPin1, kEndNodeId, kPin1);
	EXPECT_TRUE(flow.Problems().empty());
	EXPECT_FALSE(flow.Remove(kEndNodeId));
	EXPECT_TRUE(flow.Remove(step->id));
	EXPECT_TRUE(flow.Find(kStartNodeId)->connections.empty());
}

TEST(RedSquirrelFlow, ProblemsTellNodesWithTheSameNameApartById)
{
	const FlowRegistry registry = TestRegistry();
	FlowGraph flow(registry);
	FlowNode* first = flow.Add("NodeTestStep", "Value");
	FlowNode* second = flow.Add("NodeTestStep", "Value");
	FlowNode* unique = flow.Add("NodeTestStep", "Solo");
	const std::vector<std::string> problems = flow.Problems();
	const auto has = [&](const std::string& problem) { return std::find(problems.begin(), problems.end(), problem) != problems.end(); };
	EXPECT_TRUE(has("Node \"Value\" (#" + std::to_string(first->id) + ") cannot be reached from Start"));
	EXPECT_TRUE(has("Node \"Value\" (#" + std::to_string(second->id) + ") cannot be reached from Start"));
	EXPECT_TRUE(has("Dead end at node \"Value\" (#" + std::to_string(second->id) + ")"));
	EXPECT_TRUE(has("Node \"Solo\" cannot be reached from Start"));
	EXPECT_NE(unique, nullptr);
}

TEST(RedSquirrelFlow, FlowsRoundTripThroughApaceStyleXml)
{
	const FlowRegistry registry = TestRegistry();
	const auto flow = PlanFlow(registry);
	flow->Find(3)->Property("value")->value = "first line\nsecond <line> & more";
	const std::string xml = FlowToXml(*flow);
	EXPECT_NE(xml.find("<RedSquirrelFlow schema=\"2\">"), std::string::npos);
	EXPECT_NE(xml.find("<link out=\"1\" in=\"1\" to=\"4\""), std::string::npos);
	EXPECT_NE(xml.find("<layout>"), std::string::npos);
	const LoadedFlow loaded = FlowFromXml(registry, xml);
	ASSERT_TRUE(loaded.flow);
	EXPECT_TRUE(loaded.warnings.empty());
	EXPECT_EQ(FlowToXml(*loaded.flow), xml);
	EXPECT_EQ(loaded.flow->Find(3)->Text("value"), "first line\nsecond <line> & more");

	const LoadedFlow foreign = FlowFromXml(FlowRegistry(), xml);   // a registry without the test node
	ASSERT_TRUE(foreign.flow);
	EXPECT_FALSE(foreign.warnings.empty());
	EXPECT_EQ(FlowFromXml(registry, "<APACE FileType=\"ProcessDefinition\"/>").flow, nullptr);
}

TEST(RedSquirrelFlow, ARunWaitsForApprovalAndLoopsOnRejection)
{
	const FlowRegistry registry = TestRegistry();
	const auto flow = PlanFlow(registry);
	std::vector<RunEvent> events;
	std::mutex eventsMutex;
	FlowRun run(*flow, {}, [&](const RunEvent& event) { std::lock_guard<std::mutex> lock(eventsMutex); events.push_back(event); });
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Waiting);
	EXPECT_EQ(run.Snapshot().states.at(4), NodeState::Ready);
	EXPECT_EQ(run.Snapshot().values.at("plan"), "step 1");

	run.Decide(false, " (smaller please)");
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Waiting);   // back at the approval with a new plan
	EXPECT_EQ(run.Snapshot().values.at("plan"), "step 1 (smaller please)");
	EXPECT_EQ(run.Snapshot().visits.at(3), 2);

	run.Decide(true);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	EXPECT_EQ(run.Snapshot().states.at(kEndNodeId), NodeState::Done);
	EXPECT_FALSE(events.empty());
}

TEST(RedSquirrelFlow, ErrorsPauseUntilContinueAndLoopsHaveALimit)
{
	const FlowRegistry registry = TestRegistry();
	const auto flow = PlanFlow(registry);
	flow->Find(3)->Property("failures")->value = "1";
	FlowRun run(*flow, {});
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().message, "not yet");
	run.Continue();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Waiting);
	EXPECT_EQ(run.Snapshot().visits.at(3), 1);   // the failed try did not count

	for (int rejection = 0; rejection < 3; ++rejection)
	{
		run.Decide(false);
		run.WaitUntilStopped();
	}
	EXPECT_EQ(run.Status(), RunStatus::Paused);   // Plan may run three times
	EXPECT_EQ(run.Snapshot().message, "Ran 3 times; the playbook allows 3");
}

TEST(RedSquirrelFlow, AWaitingRunCarriesOnAfterARestart)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_flow_restart";
	std::filesystem::remove_all(folder);
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	FlowRunStore store(RSCore::Instance().GetDatabase());
	const FlowRegistry registry = TestRegistry();
	const auto flow = PlanFlow(registry);
	std::string runId;
	{
		FlowRun first(*flow, { { { "question", "Plan it" } } }, nullptr, &store, "chat-1");
		first.Start();
		first.WaitUntilStopped();
		runId = first.Snapshot().runId;
	}
	const std::optional<RunSnapshot> saved = store.LatestOpen("chat-1");
	ASSERT_TRUE(saved.has_value());
	EXPECT_EQ(saved->runId, runId);
	EXPECT_EQ(saved->values.at("question"), "Plan it");
	FlowRun second(*flow, {}, nullptr, &store, "chat-1");
	second.Resume(*saved);
	second.Decide(true);
	second.WaitUntilStopped();
	EXPECT_EQ(second.Status(), RunStatus::Finished);
	EXPECT_FALSE(store.LatestOpen("chat-1").has_value());
	RSCore::Instance().Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelFlow, ACancelledRunStops)
{
	const FlowRegistry registry = TestRegistry();
	const auto flow = PlanFlow(registry);
	FlowRun run(*flow, {});
	run.Start();
	run.WaitUntilStopped();
	run.Cancel();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Cancelled);
	run.Decide(true);   // too late: nothing happens
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Cancelled);
}

TEST(RedSquirrelFlow, ARunPausesAfterTheWorkingStepWhenAsked)
{
	const FlowRegistry registry = TestRegistry();
	FlowGraph flow(registry);
	FlowNode* first = flow.Add("NodeTestStep");
	FlowNode* second = flow.Add("NodeTestStep");
	second->Property("key")->value = "second";
	flow.Connect(kStartNodeId, kPin1, first->id, kPin1);
	flow.Connect(first->id, kPin1, second->id, kPin1);
	flow.Connect(second->id, kPin1, kEndNodeId, kPin1);
	FlowRun run(flow, {});
	run.PauseAfterStep();   // asked before the first node: the run stops after Start
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().values.count("result"), 0u);
	run.Continue();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	EXPECT_EQ(run.Snapshot().values.at("second"), "done");
}

TEST(RedSquirrelFlow, ANoteReachesTheWorkingNodeOrComesBack)
{
	const FlowRegistry registry = TestRegistry();
	FlowGraph flow(registry);
	FlowNode* listen = flow.Add("NodeTestListen");
	flow.Connect(kStartNodeId, kPin1, listen->id, kPin1);
	flow.Connect(listen->id, kPin1, kEndNodeId, kPin1);
	FlowRun run(flow, {});
	EXPECT_EQ(run.Steer("too early", std::chrono::milliseconds(10)).outcome, SteeringMailbox::Outcome::Closed);
	run.Start();
	SteeringMailbox::Result result;
	for (int attempt = 0; attempt < 50; ++attempt)   // until the run has opened its mailbox
	{
		result = run.Steer("also check the header");
		if (result.outcome != SteeringMailbox::Outcome::Closed)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	EXPECT_EQ(result.outcome, SteeringMailbox::Outcome::Answered);
	EXPECT_EQ(result.reply, "Added to the running step");
	run.WaitUntilStopped();
	EXPECT_EQ(run.Snapshot().values.at("note"), "also check the header");
	const auto late = run.Steer("one more", std::chrono::milliseconds(10));
	EXPECT_EQ(late.outcome, SteeringMailbox::Outcome::Closed);
	EXPECT_EQ(late.reply, "The run has just stopped; send it as a new message");
}
