#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelFlowCommands.h"
#include "RedSquirrelFlowXml.h"

using namespace redsquirrel;

namespace
{
	struct FlowDraftTest : ::testing::Test
	{
		std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_test_flow_draft";
		FlowRegistry nodes;
		const CommandCaller agent{ "mcp:claude", CommandTier::Change, {}, {} };

		void SetUp() override
		{
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo");
			RegisterAgentNodes(nodes);
		}
		void TearDown() override { std::filesystem::remove_all(folder); }

		std::unique_ptr<CommandRegistry> Registry(FlowDraftModel model = {})
		{
			auto registry = std::make_unique<CommandRegistry>(CommandScope{ "repo", folder / "repo" }, nullptr);
			AddFlowCommands(*registry, folder / "team", folder / "mine", std::move(model));
			return registry;
		}

		std::string GoodXml(const std::string& name)
		{
			FlowGraph flow(nodes);
			flow.name = name;
			FlowNode* ask = flow.Add("NodeAsk");
			FlowNode* show = flow.Add("NodeShow");
			EXPECT_EQ(flow.Connect(kStartNodeId, kPin1, ask->id, kPin1), "");
			EXPECT_EQ(flow.Connect(ask->id, kPin1, show->id, kPin1), "");
			EXPECT_EQ(flow.Connect(ask->id, kPin2, kEndNodeId, kPin1), "");
			EXPECT_EQ(flow.Connect(show->id, kPin1, kEndNodeId, kPin1), "");
			return FlowToXml(flow);
		}
	};
}

TEST_F(FlowDraftTest, WithoutAModelItHandsOverThePaletteAndSavesNothing)
{
	const auto registry = Registry();
	const CommandResult result = registry->Run("flow_draft", { { "words", "ask for an axis, then run Calibrate" } }, agent);
	ASSERT_EQ(result.error, "");
	EXPECT_EQ(result.data["mode"], "palette");
	EXPECT_FALSE(result.data["saved"].get<bool>());
	for (const char* path : { "Human/Ask", "Human/Show", "Flow/Approval", "Logic/Compare" })
		EXPECT_NE(result.text.find(path), std::string::npos) << path;
	EXPECT_NE(result.text.find("<value> <operator> <text>"), std::string::npos) << "the condition syntax";
	EXPECT_NE(result.text.find("call flow_draft again with xml="), std::string::npos);
	EXPECT_FALSE(result.data["palette"].empty());
	EXPECT_FALSE(std::filesystem::exists(folder / "mine"));
	EXPECT_NE(registry->Run("flow_draft", Json::object(), agent).error, "") << "words or xml are needed";
}

TEST_F(FlowDraftTest, WrittenXmlIsSavedAsADraftThatNeverReplacesAFlowAndProblemsComeBack)
{
	const auto registry = Registry();
	const CommandResult saved = registry->Run("flow_draft", { { "words", "ask a person" }, { "xml", GoodXml("Ask first") } }, agent);
	ASSERT_EQ(saved.error, "");
	EXPECT_TRUE(saved.data["saved"].get<bool>());
	EXPECT_TRUE(saved.data["draft"].get<bool>());
	EXPECT_TRUE(saved.data["valid"].get<bool>()) << saved.text;
	EXPECT_TRUE(std::filesystem::exists(folder / "mine" / "Ask_first.xml"));

	// The same name again, and the name of a built-in flow: a draft, never the flow itself.
	const CommandResult again = registry->Run("flow_draft", { { "xml", GoodXml("Ask first") } }, agent);
	EXPECT_EQ(again.data["flow"], "Ask first (draft)");
	const CommandResult builtIn = registry->Run("flow_draft", { { "xml", GoodXml("Search everything") } }, agent);
	EXPECT_EQ(builtIn.data["flow"], "Search everything (draft)");

	// A step of an unknown kind loads with a warning: saved as a draft, with the problem.
	std::string broken = GoodXml("Broken");
	broken.replace(broken.find("NodeShow"), 8, "NodeNoSuchStep");
	const CommandResult flawed = registry->Run("flow_draft", { { "xml", broken } }, agent);
	ASSERT_EQ(flawed.error, "");
	EXPECT_FALSE(flawed.data["valid"].get<bool>());
	EXPECT_FALSE(flawed.data["problems"].empty());
	EXPECT_TRUE(flawed.data["saved"].get<bool>());

	EXPECT_NE(registry->Run("flow_draft", { { "xml", "not xml at all" } }, agent).error, "");
	const CommandResult listed = registry->Run("list_flows", Json::object(), agent);
	EXPECT_NE(listed.text.find("Ask first"), std::string::npos) << "it shows under the person's flows";
}

TEST_F(FlowDraftTest, WithAModelItIsAskedWithThePaletteAndItsFlowIsSavedAsADraft)
{
	std::string sawSystem;
	std::string sawPrompt;
	const auto registry = Registry([&](const std::string& system, const std::string& prompt, std::string&)
	{
		sawSystem = system;
		sawPrompt = prompt;
		return "Here is the flow:\n```xml\n" + GoodXml("Model made this") + "\n```\nDone.";
	});
	const CommandResult result = registry->Run("flow_draft", { { "words", "ask first" } }, { "ui", CommandTier::Approve, {}, {} });
	ASSERT_EQ(result.error, "");
	EXPECT_EQ(result.data["mode"], "model");
	EXPECT_EQ(result.data["flow"], "Model made this");
	EXPECT_NE(sawSystem.find("Human/Ask"), std::string::npos) << "the palette went with the request";
	EXPECT_NE(sawSystem.find("<value> <operator> <text>"), std::string::npos);
	EXPECT_EQ(sawPrompt, "ask first");
	EXPECT_TRUE(std::filesystem::exists(folder / "mine" / "Model_made_this.xml"));

	const auto failing = Registry([](const std::string&, const std::string&, std::string& error) { error = "offline"; return std::string(); });
	EXPECT_NE(failing->Run("flow_draft", { { "words", "x" } }, agent).error.find("offline"), std::string::npos);
	const auto chatty = Registry([](const std::string&, const std::string&, std::string&) { return std::string("I cannot do that."); });
	EXPECT_NE(chatty->Run("flow_draft", { { "words", "x" } }, agent).error, "");

	// Revising selected steps of a flow tells the model which ones.
	EXPECT_EQ(registry->Run("flow_draft", { { "words", "change it" }, { "flow", "Model made this" }, { "nodes", Json::array({ "3" }) } }, agent).error, "");
	EXPECT_NE(sawPrompt.find("ids: 3"), std::string::npos) << sawPrompt;
	EXPECT_NE(sawPrompt.find("NodeAsk"), std::string::npos);
}

TEST_F(FlowDraftTest, ItIsAChangeTierCommandAnAgentMayCall)
{
	const auto registry = Registry();
	ASSERT_NE(registry->Find("flow_draft"), nullptr);
	EXPECT_EQ(registry->Find("flow_draft")->tier, CommandTier::Change);
	EXPECT_NE(registry->Run("flow_draft", { { "words", "x" } }, { "mcp", CommandTier::Navigate, {}, {} }).error, "") << "above a read-only caller";
}

TEST_F(FlowDraftTest, RunFlowRunsLogicAndLoopStepsThroughTheRunnerAndStopsAtAHumanStep)
{
	const auto registry = Registry();
	const auto save = [&](FlowGraph& flow)
	{
		std::filesystem::create_directories(folder / "mine");
		std::ofstream(folder / "mine" / (flow.name + ".xml")) << FlowToXml(flow);
	};

	// Start -> Repeat (3 times) around a Counter -> End.
	FlowGraph looping(nodes);
	looping.name = "Count three";
	FlowNode* repeat = looping.Add("NodeRepeat");
	repeat->Property("times")->value = "3";
	FlowNode* counter = looping.Add("NodeCounter");
	counter->Property("value")->value = "count";
	EXPECT_EQ(looping.Connect(kStartNodeId, kPin1, repeat->id, kPin1), "");
	EXPECT_EQ(looping.Connect(repeat->id, kPin1, counter->id, kPin1), "");
	EXPECT_EQ(looping.Connect(counter->id, kPin1, repeat->id, kPin1), "");
	EXPECT_EQ(looping.Connect(repeat->id, kPin2, kEndNodeId, kPin1), "");
	save(looping);
	const CommandResult counted = registry->Run("run_flow", { { "name", "Count three" }, { "question", "go" } }, agent);
	ASSERT_EQ(counted.error, "");
	EXPECT_EQ(counted.data["values"]["count"], "3");
	EXPECT_FALSE(counted.data["model_steps_left"].get<bool>());

	// A question belongs to a person: the run stops there and says so.
	FlowGraph asking(nodes);
	asking.name = "Ask first";
	asking.Add("NodeAsk");
	EXPECT_EQ(asking.Connect(kStartNodeId, kPin1, 3, kPin1), "");
	EXPECT_EQ(asking.Connect(3, kPin1, kEndNodeId, kPin1), "");
	EXPECT_EQ(asking.Connect(3, kPin2, kEndNodeId, kPin1), "");
	save(asking);
	const CommandResult person = registry->Run("run_flow", { { "name", "Ask first" } }, { "ui", CommandTier::Navigate, {}, {} });
	ASSERT_EQ(person.error, "");
	EXPECT_TRUE(person.data["model_steps_left"].get<bool>());
	EXPECT_NE(person.text.find("Waits for a person"), std::string::npos) << person.text;
	const CommandResult ai = registry->Run("run_flow", { { "name", "Ask first" } }, agent);
	EXPECT_NE(ai.error.find("Only a person can answer"), std::string::npos) << ai.error << ai.text;
}
