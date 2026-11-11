#include <gtest/gtest.h>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowXml.h"

using namespace redsquirrel;

namespace
{
	FlowRegistry MakeRegistry()
	{
		FlowRegistry registry;
		RegisterAgentNodes(registry);
		return registry;
	}

	// Start -> Ask (question) -> Show (the answer) -> End; skipping goes straight to End.
	std::unique_ptr<FlowGraph> AskFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Ask";
		FlowNode* ask = flow->Add("NodeAsk");
		ask->Property("question")->value = "Which axis for {{machine}}?";
		ask->Property("output")->value = "axis";
		FlowNode* show = flow->Add("NodeShow");
		show->Property("title")->value = "Axis";
		show->Property("text")->value = "You chose **{{axis}}**";
		EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, ask->id, kPin1), "");
		EXPECT_EQ(flow->Connect(ask->id, kPin1, show->id, kPin1), "");
		EXPECT_EQ(flow->Connect(ask->id, kPin2, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow->Connect(show->id, kPin1, kEndNodeId, kPin1), "");
		return flow;
	}
}

TEST(HumanNodes, AskPausesTheRunAndResumesFromACheckpointWithTheTypedAnswer)
{
	const FlowRegistry registry = MakeRegistry();
	const auto flow = AskFlow(registry);
	EXPECT_TRUE(flow->Problems().empty());

	AgentServices services;
	services.caller = { "ui", CommandTier::Approve, {}, {} };
	std::vector<std::string> cards;
	services.onShow = [&cards](NodeId, const std::string& title, const std::string& markdown, const std::string&) { cards.push_back(title + "|" + markdown); };
	FlowContext context;
	context.services = &services;
	context.values["machine"] = "Bonder 7";

	RunSnapshot saved;
	{
		FlowRun run(*flow, context);
		run.Start();
		run.WaitUntilStopped();
		EXPECT_EQ(run.Status(), RunStatus::Waiting);
		EXPECT_NE(run.Snapshot().message.find("Which axis for Bonder 7?"), std::string::npos) << run.Snapshot().message;
		saved = *RunSnapshot::Decode(run.Snapshot().Encode());   // what is written to the checkpoint
	}   // the app closes here

	FlowRun later(*flow, context);
	later.Resume(saved);
	later.WaitUntilStopped();
	EXPECT_EQ(later.Status(), RunStatus::Waiting) << "still waiting for the person after the restart";

	later.Decide(true, "   ");   // an empty answer is not an answer
	later.WaitUntilStopped();
	EXPECT_EQ(later.Status(), RunStatus::Waiting);
	EXPECT_NE(later.Snapshot().message.find("An answer is needed"), std::string::npos);

	later.Decide(true, "Axis Z");
	later.WaitUntilStopped();
	EXPECT_EQ(later.Status(), RunStatus::Finished);
	EXPECT_EQ(later.Snapshot().values.at("axis"), "Axis Z");
	ASSERT_EQ(cards.size(), 1u);
	EXPECT_EQ(cards[0], "Axis|You chose **Axis Z**");
}

TEST(HumanNodes, SkippingFollowsTheOtherPinAndAnAiCallerCannotAnswer)
{
	const FlowRegistry registry = MakeRegistry();
	const auto flow = AskFlow(registry);
	AgentServices person;
	person.caller = { "ui", CommandTier::Approve, {}, {} };
	FlowContext context;
	context.services = &person;
	{
		FlowRun run(*flow, context);
		run.Start();
		run.WaitUntilStopped();
		run.Decide(false);   // skipped
		run.WaitUntilStopped();
		EXPECT_EQ(run.Status(), RunStatus::Finished);
		EXPECT_EQ(run.Snapshot().values.count("axis"), 0u);
		EXPECT_EQ(run.Snapshot().states.count(4), 0u) << "Show was not reached";
	}

	for (const char* client : { "agent:Plan", "mcp:claude" })
	{
		AgentServices ai;
		ai.caller = { client, CommandTier::Change, {}, {} };
		FlowContext aiContext;
		aiContext.services = &ai;
		FlowRun run(*flow, aiContext);
		run.Start();
		run.WaitUntilStopped();
		EXPECT_EQ(run.Status(), RunStatus::Paused) << client;
		EXPECT_NE(run.Snapshot().message.find("Only a person can answer"), std::string::npos) << run.Snapshot().message;
	}
}

TEST(HumanNodes, ShowWritesTheCardAndWarnsAboutAMissingPicture)
{
	const FlowRegistry registry = MakeRegistry();
	auto node = registry.Create("NodeShow");
	node->Property("title")->value = "";
	node->Property("text")->value = "";
	node->Property("image")->value = "{{shot}}";
	AgentServices services;
	std::string image;
	services.onShow = [&image](NodeId, const std::string&, const std::string&, const std::string& path) { image = path; };
	FlowContext context;
	context.services = &services;
	context.values["shot"] = "/nonexistent/trace.png";
	const NodeResult result = node->Execute(context);
	EXPECT_EQ(result.state, NodeState::Done);
	EXPECT_TRUE(result.logWarning);
	EXPECT_NE(result.message.find("does not exist"), std::string::npos);
	EXPECT_EQ(image, "/nonexistent/trace.png");

	node->Property("image")->value = "";
	EXPECT_EQ(node->Execute(context).state, NodeState::Error) << "nothing to show";
	EXPECT_FALSE(node->Problems().empty());
}
