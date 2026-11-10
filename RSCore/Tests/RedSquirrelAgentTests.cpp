#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelDefaultFlows.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelRecordedTransport.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	std::string TextReply(const std::string& text)
	{
		return Json{ { "choices", { { { "message", { { "content", text } } }, { "finish_reason", "stop" } } } },
			{ "usage", { { "prompt_tokens", 100 }, { "completion_tokens", 10 } } } }.dump();
	}

	std::string ToolCallReply(const std::string& callId, const std::string& tool, const Json& arguments)
	{
		const Json call = { { "id", callId }, { "type", "function" }, { "function", { { "name", tool }, { "arguments", arguments.dump() } } } };
		return Json{ { "choices", { { { "message", { { "content", nullptr }, { "tool_calls", { call } } } }, { "finish_reason", "tool_calls" } } } } }.dump();
	}

	class AgentTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			RegisterAgentNodes(registry);
			ProviderSettings settings;
			settings.name = "Local";
			settings.kind = ProviderKind::ChatCompletions;
			settings.baseUrl = "http://localhost:8080/v1";
			settings.apiKeyEnv.clear();
			settings.stream = false;
			settings.maxRetries = 0;
			services.providers.push_back(std::make_shared<ChatProvider>(settings, transport));
			tools.Add({ { "lookup", "Look a symbol up", { { "type", "object" } } }, [this](const Json& arguments) -> ToolResult
			{
				lookups.push_back(arguments);
				toolStarted.store(true, std::memory_order_release);
				while (holdTool.load(std::memory_order_acquire))
					std::this_thread::sleep_for(1ms);
				return { "Axis::Home calls Move" };
			} });
			services.tools = &tools;
			actions.Add({ { "apply_diff", "Apply a diff", { { "type", "object" } } }, [this](const Json& arguments) -> ToolResult
			{
				applied.push_back(arguments);
				return { "Committed abc1234 on llmgen/clamp-targets" };
			} });
			services.actions = &actions;
			services.onToolCall = [this](NodeId, const ToolCall&, const ToolResult& result) { toolResults.push_back(result); };
			services.onUsage = [this](NodeId, const TokenUsage& usage) { outputTokens += usage.output; };
		}

		FlowContext Context(const std::string& question)
		{
			FlowContext context;
			context.values["question"] = question;
			context.services = &services;
			return context;
		}

		Json SentMessages(std::size_t request) const
		{
			return Json::parse(transport->Requests().at(request).body)["messages"];
		}

		FlowRegistry registry;
		std::shared_ptr<RecordedTransport> transport = std::make_shared<RecordedTransport>();
		ToolRegistry tools;
		ToolRegistry actions;
		std::vector<Json> applied;
		AgentServices services;
		std::vector<Json> lookups;            // written on the run thread, read after it stopped
		std::vector<ToolResult> toolResults;
		int outputTokens = 0;
		std::atomic<bool> holdTool{ false };
		std::atomic<bool> toolStarted{ false };
	};
}

TEST(RedSquirrelAgent, PlaceholdersAreFilledAsJsonText)
{
	// The raw strings stay outside the macro: MSVC misreads a raw string inside a macro argument that spans lines.
	const std::string filled = FillPlaceholders(R"({"q": "{{question}}", "x": "{{missing}}"})", { { "question", "Say \"hi\"\nnow" } });
	const std::string expected = R"({"q": "Say \"hi\"\nnow", "x": ""})";
	EXPECT_EQ(filled, expected);
	EXPECT_EQ(FillPlaceholders("no placeholders {{", {}), "no placeholders {{");
}

TEST(RedSquirrelAgent, ToolResultsAreLimitedAndErrorsComeBackAsText)
{
	ToolRegistry registry;
	registry.Add({ { "fails", "", Json::object() }, [](const Json&) -> ToolResult { throw std::runtime_error("disk gone"); } });
	EXPECT_EQ(registry.Run("fails", Json::object()).content, "fails failed: disk gone");
	EXPECT_TRUE(registry.Run("unknown", Json::object()).isError);
	EXPECT_TRUE(registry.Run("fails", Json::array()).isError);
	const std::string limited = LimitText(std::string(50, 'a') + "\n" + std::string(50, 'b'), 60);
	EXPECT_EQ(limited.substr(0, 51), std::string(50, 'a') + "\n");
	EXPECT_NE(limited.find("51 more characters"), std::string::npos);
}

TEST_F(AgentTest, TheAskFlowUsesAToolThenAnswers)
{
	const auto flow = MakeAskFlow(registry);
	EXPECT_TRUE(flow->Problems().empty());
	flow->Find(3)->Property("tools")->value = "lookup";
	transport->Queue({ 200, ToolCallReply("call_1", "lookup", { { "symbol", "Move" } }), {}, {} });
	transport->Queue({ 200, TextReply("Axis::Home calls Move (motion/Axis.cpp:6)."), {}, {} });

	FlowRun run(*flow, Context("Who calls Move?"));
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Finished) << run.Snapshot().message;
	EXPECT_EQ(run.Snapshot().values.at("answer"), "Axis::Home calls Move (motion/Axis.cpp:6).");
	ASSERT_EQ(lookups.size(), 1u);
	EXPECT_EQ(lookups[0]["symbol"], "Move");
	EXPECT_EQ(outputTokens, 10);

	const Json first = SentMessages(0);
	EXPECT_EQ(first[0]["role"], "system");
	EXPECT_NE(first[1]["content"].get<std::string>().find("## question\nWho calls Move?"), std::string::npos);
	const Json second = SentMessages(1);
	EXPECT_EQ(second.back()["role"], "tool");
	EXPECT_EQ(second.back()["content"], "Axis::Home calls Move");
	EXPECT_EQ(Json::parse(transport->Requests().at(0).body)["tools"][0]["function"]["name"], "lookup");
}

TEST_F(AgentTest, ToolsOutsideTheAgentsListAreRefused)
{
	const auto flow = MakeAskFlow(registry);
	flow->Find(3)->Property("tools")->value = "search_symbols";
	transport->Queue({ 200, ToolCallReply("call_1", "lookup", Json::object()), {}, {} });
	transport->Queue({ 200, TextReply("I could not check it."), {}, {} });
	FlowRun run(*flow, Context("Who calls Move?"));
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	EXPECT_TRUE(lookups.empty());
	ASSERT_EQ(toolResults.size(), 1u);
	EXPECT_TRUE(toolResults[0].isError);
}

TEST_F(AgentTest, AnAgentStopsAfterItsModelCallLimit)
{
	const auto flow = MakeAskFlow(registry);
	flow->Find(3)->Property("tools")->value = "lookup";
	flow->Find(3)->Property("maxTurns")->value = "2";
	transport->Queue({ 200, ToolCallReply("call_1", "lookup", Json::object()), {}, {} });
	transport->Queue({ 200, ToolCallReply("call_2", "lookup", Json::object()), {}, {} });
	FlowRun run(*flow, Context("Loop forever"));
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_EQ(run.Snapshot().states.at(3), NodeState::Error);
	EXPECT_NE(run.Snapshot().message.find("No answer after 2 model calls"), std::string::npos);
	EXPECT_EQ(transport->Requests().size(), 2u);
}

TEST_F(AgentTest, AModelErrorPausesTheRun)
{
	const auto flow = MakeAskFlow(registry);
	transport->Queue({ 401, R"({"error":{"message":"invalid key"}})", {}, {} });
	FlowRun run(*flow, Context("Hello"));
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Paused);
	EXPECT_NE(run.Snapshot().message.find("invalid key"), std::string::npos);
}

TEST_F(AgentTest, ANoteReachesTheAgentBeforeItsNextCall)
{
	const auto flow = MakeAskFlow(registry);
	flow->Find(3)->Property("tools")->value = "lookup";
	transport->Queue({ 200, ToolCallReply("call_1", "lookup", Json::object()), {}, {} });
	transport->Queue({ 200, TextReply("Done, only in motion/."), {}, {} });
	holdTool.store(true, std::memory_order_release);

	FlowRun run(*flow, Context("Who calls Move?"));
	run.Start();
	while (!toolStarted.load(std::memory_order_acquire))   // the tool is running and holds
		std::this_thread::sleep_for(1ms);
	std::thread release([this] { std::this_thread::sleep_for(50ms); holdTool.store(false, std::memory_order_release); });
	const SteeringMailbox::Result steered = run.Steer("Only look in motion/", 2s);
	release.join();
	run.WaitUntilStopped();

	EXPECT_EQ(steered.outcome, SteeringMailbox::Outcome::Answered);
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	EXPECT_EQ(SentMessages(1).back()["content"], "A note from the person while you work: Only look in motion/");
}

TEST_F(AgentTest, TheBuildFlowPlansAgainOnRejectionAndEndsWithADiff)
{
	const auto flow = MakeBuildFlow(registry);
	EXPECT_TRUE(flow->Problems().empty());
	transport->Queue({ 200, TextReply("1. Clamp the target in Move"), {}, {} });
	transport->Queue({ 200, TextReply("1. Clamp the target in Move and Home"), {}, {} });
	transport->Queue({ 200, TextReply("Clamp targets\n--- a/motion/Axis.cpp\n+++ b/motion/Axis.cpp"), {}, {} });

	FlowRun run(*flow, Context("Clamp the axis targets"));
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);
	EXPECT_EQ(run.Snapshot().values.at("plan"), "1. Clamp the target in Move");

	run.Decide(false, "Home too");
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);
	EXPECT_EQ(run.Snapshot().values.at("plan"), "1. Clamp the target in Move and Home");
	const std::string secondPrompt = SentMessages(1)[1]["content"].get<std::string>();
	EXPECT_NE(secondPrompt.find("## plan\n1. Clamp the target in Move"), std::string::npos);
	EXPECT_NE(secondPrompt.find("## planFeedback\nHome too"), std::string::npos);

	run.Decide(true);
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);   // the diff waits for approval
	EXPECT_NE(run.Snapshot().values.at("diff").find("+++ b/motion/Axis.cpp"), std::string::npos);
	EXPECT_EQ(SentMessages(2)[1]["content"].get<std::string>().find("planFeedback"), std::string::npos);

	run.Decide(true);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	ASSERT_EQ(applied.size(), 1u);   // the approved diff is applied, not shown to a model as a tool
	EXPECT_NE(applied[0]["diff"].get<std::string>().find("+++ b/motion/Axis.cpp"), std::string::npos);
	EXPECT_EQ(run.Snapshot().values.at("applied"), "Committed abc1234 on llmgen/clamp-targets");
	for (std::size_t request = 0; request < transport->Requests().size(); ++request)
		EXPECT_EQ(transport->Requests()[request].body.find("apply_diff"), std::string::npos);
}

TEST_F(AgentTest, AToolNodeRunsWithValuesAsArguments)
{
	FlowGraph flow(registry);
	FlowNode* tool = flow.Add("NodeTool", "Look up", { 200, 0 });
	tool->Property("tool")->value = "lookup";
	tool->Property("arguments")->value = R"({ "symbol": "{{question}}" })";
	EXPECT_EQ(flow.Connect(kStartNodeId, kPin1, tool->id, kPin1), "");
	EXPECT_EQ(flow.Connect(tool->id, kPin1, kEndNodeId, kPin1), "");
	FlowRun run(flow, Context("Axis::\"Move\""));
	run.Start();
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	ASSERT_EQ(lookups.size(), 1u);
	EXPECT_EQ(lookups[0]["symbol"], "Axis::\"Move\"");
	EXPECT_EQ(run.Snapshot().values.at("toolResult"), "Axis::Home calls Move");
	EXPECT_TRUE(transport->Requests().empty());   // no model needed
}

TEST_F(AgentTest, PartsNameTheProviderThatPlaysThem)
{
	ProviderSettings big;
	big.name = "Claude";
	big.kind = ProviderKind::ChatCompletions;
	big.baseUrl = "http://localhost:8081/v1";
	services.providers.push_back(std::make_shared<ChatProvider>(big, transport));
	services.roles = { { "small", "" }, { "standard", "" }, { "strong", "Claude" } };
	EXPECT_EQ(services.Provider("")->Settings().name, "Local");          // the default is the first
	EXPECT_EQ(services.Provider("Strong")->Settings().name, "Claude");   // a part, in any case
	EXPECT_EQ(services.Provider("standard")->Settings().name, "Local");  // a part without its own provider: the default
	EXPECT_EQ(services.Provider("small")->Settings().name, "Local");
	EXPECT_EQ(services.Provider("Claude")->Settings().name, "Claude");   // a provider by name still works
	services.roles["strong"] = "Removed";
	EXPECT_EQ(services.Provider("strong")->Settings().name, "Local");    // its provider is gone: the default plays it
	EXPECT_EQ(services.Provider("Unknown"), nullptr);
}
