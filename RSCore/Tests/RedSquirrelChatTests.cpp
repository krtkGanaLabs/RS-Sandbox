#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelChatService.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelDefaultFlows.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReplayCommands.h"
#include "RedSquirrelChatOnce.h"
#include "RedSquirrelRecordedTransport.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	std::string TextReply(const std::string& text)
	{
		return Json{ { "choices", { { { "message", { { "content", text } } }, { "finish_reason", "stop" } } } },
			{ "usage", { { "prompt_tokens", 50 }, { "completion_tokens", 5 } } } }.dump();
	}

	std::string ToolCallReply(const std::string& tool, const Json& arguments)
	{
		const Json call = { { "id", "call_1" }, { "type", "function" }, { "function", { { "name", tool }, { "arguments", arguments.dump() } } } };
		return Json{ { "choices", { { { "message", { { "content", nullptr }, { "tool_calls", { call } } } }, { "finish_reason", "tool_calls" } } } } }.dump();
	}

	class ChatTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_chat_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			Write("motion/Axis.h", "class Axis {\npublic:\n    void Home();\n    void Move(int target);\n};\n");
			Write("motion/Axis.cpp", "#include \"Axis.h\"\n\nvoid Axis::Home()\n{\n    Move(0);\n}\n\nvoid Axis::Move(int target)\n{\n}\n");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);

			RegisterAgentNodes(registry);
			library = std::make_unique<FlowLibrary>(registry, folder / "repo" / ".redsquirrel" / "flows", folder / "personal");
			search = std::make_unique<CodeSearch>(core.GetDatabase(), core.Files(), core.Symbols());
			graph = std::make_unique<GraphQueries>(core.GetDatabase(), 0.4);
			commands = std::make_unique<CommandRegistry>(CommandScope{ repository.id, folder / "repo" }, std::make_shared<ActivityLog>(folder / "activity"));
			AddCodeCommands(*commands, { *search, *graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
			auto tools = std::make_shared<ToolRegistry>();
			AddCommandTools(*tools, *commands, CodeCommandNames(), { "agent", CommandTier::Navigate, {}, {} });
			this->tools = tools;
			auto actions = std::make_shared<ToolRegistry>();
			actions->Add({ { "apply_diff", "Apply a diff", { { "type", "object" } } },
				[](const Json&) -> ToolResult { return { "Committed abc1234 on llmgen/clamp" }; } });
			this->actions = actions;
			conversation = core.Conversations().Create(repository.id, "Homing");
			StartService();
		}

		void TearDown() override
		{
			service.reset();
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void StartService()
		{
			RSCore& core = RSCore::Instance();
			ProviderSettings settings;
			settings.name = "Local";
			settings.kind = ProviderKind::ChatCompletions;
			settings.baseUrl = "http://localhost:8080/v1";
			settings.apiKeyEnv.clear();
			settings.stream = false;
			settings.maxRetries = 0;
			service = std::make_unique<ChatService>(ChatSetup{ repository.id, folder / "repo", core.Conversations(), core.FlowRuns(), *library,
				{ *search, *graph, core.Files(), core.Symbols(), core.Settings().retrieval, nullptr },
				{ std::make_shared<ChatProvider>(settings, transport) }, tools, actions, 3000, std::make_shared<ActivityLog>(folder / "Activity") });
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::filesystem::create_directories((folder / "repo" / relPath).parent_path());
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		// The first event of this kind not returned yet, taking events until it arrives; all stay in seen.
		ChatEvent WaitFor(ChatEventKind kind)
		{
			const auto deadline = std::chrono::steady_clock::now() + 5s;
			while (std::chrono::steady_clock::now() < deadline)
			{
				for (ChatEvent& event : service->TakeEvents())
					seen.push_back(std::move(event));
				used.resize(seen.size(), false);
				for (std::size_t index = 0; index < seen.size(); ++index)
				{
					if (!used[index] && seen[index].kind == kind)
					{
						used[index] = true;
						return seen[index];
					}
				}
				std::this_thread::sleep_for(1ms);
			}
			ADD_FAILURE() << "no event of kind " << static_cast<int>(kind);
			return {};
		}

		std::string Prompt(std::size_t request) const
		{
			const Json messages = Json::parse(transport->Requests().at(request).body)["messages"];
			return messages[1]["content"].get<std::string>();
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		ConversationRecord conversation;
		FlowRegistry registry;
		std::unique_ptr<FlowLibrary> library;
		std::unique_ptr<CodeSearch> search;
		std::unique_ptr<GraphQueries> graph;
		std::unique_ptr<CommandRegistry> commands;
		std::shared_ptr<const ToolRegistry> tools;
		std::shared_ptr<const ToolRegistry> actions;
		std::shared_ptr<RecordedTransport> transport = std::make_shared<RecordedTransport>();
		std::unique_ptr<ChatService> service;
		std::vector<ChatEvent> seen;
		std::vector<bool> used;   // events WaitFor already returned; others may come in any order
	};
}

TEST_F(ChatTest, AskAnswersWithToolsAndFollowUpsGetTheHistory)
{
	transport->Queue({ 200, ToolCallReply("callers", { { "symbol", "Move" } }), {}, {} });
	transport->Queue({ 200, TextReply("Axis::Home calls Move."), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "Who calls Move?"), SendOutcome::Started);
	const ChatEvent finished = WaitFor(ChatEventKind::Finished);
	EXPECT_EQ(finished.text, "Axis::Home calls Move.");
	EXPECT_EQ(finished.usage.output, 5);
	EXPECT_EQ(seen.front().kind, ChatEventKind::Started);
	EXPECT_EQ(seen.front().detail, "Ask");
	const auto toolCall = std::find_if(seen.begin(), seen.end(), [](const ChatEvent& event) { return event.kind == ChatEventKind::ToolCall; });
	ASSERT_NE(toolCall, seen.end());
	EXPECT_NE(toolCall->detail.find("Axis::Home"), std::string::npos);   // the real graph answered
	EXPECT_NE(Prompt(0).find("## context\n"), std::string::npos);        // the seed went in
	EXPECT_EQ(Prompt(0).find("## history"), std::string::npos);          // nothing before the first question

	const std::vector<MessageRecord> messages = RSCore::Instance().Conversations().Messages(conversation.id);
	ASSERT_EQ(messages.size(), 2u);
	EXPECT_EQ(messages[0].role, "user");
	EXPECT_EQ(messages[1].content, "Axis::Home calls Move.");

	const std::vector<Json> runs = ReadActivity(folder / "Activity", { 1, "flow", 10 });   // the run is in the log beside its commands
	ASSERT_EQ(runs.size(), 2u);
	EXPECT_EQ(runs[0]["action"], "flow.started");
	EXPECT_EQ(runs[1]["action"], "flow.finished");
	EXPECT_EQ(runs[1]["tokens"]["output"], 5);

	transport->Queue({ 200, TextReply("Only Axis::Home."), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "And nobody else?"), SendOutcome::Started);
	WaitFor(ChatEventKind::Finished);
	EXPECT_NE(Prompt(2).find("## history\nPerson: Who calls Move?\n\nAssistant: Axis::Home calls Move."), std::string::npos);
}

TEST_F(ChatTest, BuildShowsThePlanAndTheDiffForApproval)
{
	transport->Queue({ 200, TextReply("1. Clamp the target in Move"), {}, {} });
	transport->Queue({ 200, TextReply("Clamp\n--- a/motion/Axis.cpp\n+++ b/motion/Axis.cpp"), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Build", "Clamp the target"), SendOutcome::Started);
	const ChatEvent plan = WaitFor(ChatEventKind::Waiting);
	EXPECT_EQ(plan.nodeName, "Approve plan");
	EXPECT_EQ(plan.text, "1. Clamp the target in Move");
	EXPECT_EQ(service->Send(conversation.id, "Build", "hello?"), SendOutcome::Busy);

	ASSERT_TRUE(service->Decide(conversation.id, true));
	const ChatEvent diff = WaitFor(ChatEventKind::Waiting);
	EXPECT_EQ(diff.nodeName, "Approve change");
	EXPECT_NE(diff.text.find("+++ b/motion/Axis.cpp"), std::string::npos);
	ASSERT_TRUE(service->Decide(conversation.id, true));
	const ChatEvent finished = WaitFor(ChatEventKind::Finished);
	EXPECT_EQ(finished.text, "Committed abc1234 on llmgen/clamp");
	EXPECT_FALSE(service->RunOf(conversation.id).has_value());   // gone once its last event was taken
}

TEST_F(ChatTest, ARunWaitingWhenTheAppClosedCarriesOn)
{
	transport->Queue({ 200, TextReply("1. Clamp"), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Build", "Clamp the target"), SendOutcome::Started);
	WaitFor(ChatEventKind::Waiting);
	service.reset();   // the app closes
	StartService();

	ASSERT_TRUE(service->Reopen(conversation.id));
	EXPECT_FALSE(service->Reopen(conversation.id));   // already open
	const ChatEvent plan = WaitFor(ChatEventKind::Waiting);
	EXPECT_EQ(plan.text, "1. Clamp");
	transport->Queue({ 200, TextReply("1. Clamp, also in Home"), {}, {} });
	ASSERT_TRUE(service->Decide(conversation.id, false, "Home too"));
	const ChatEvent again = WaitFor(ChatEventKind::Waiting);
	EXPECT_EQ(again.text, "1. Clamp, also in Home");
	EXPECT_NE(Prompt(1).find("## planFeedback\nHome too"), std::string::npos);
	service->Cancel(conversation.id);
	WaitFor(ChatEventKind::Cancelled);
}

TEST_F(ChatTest, AModelErrorPausesAndContinueRetries)
{
	transport->Queue({ 500, R"({"error":{"message":"overloaded"}})", {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "Who calls Move?"), SendOutcome::Started);
	const ChatEvent paused = WaitFor(ChatEventKind::Paused);
	EXPECT_NE(paused.text.find("overloaded"), std::string::npos);
	transport->Queue({ 200, TextReply("Axis::Home."), {}, {} });
	ASSERT_TRUE(service->Continue(conversation.id));
	EXPECT_EQ(WaitFor(ChatEventKind::Finished).text, "Axis::Home.");
}

TEST_F(ChatTest, TeamAndPersonalFlowsOverrideTheBuiltInOnes)
{
	std::unique_ptr<FlowGraph> ask = MakeAskFlow(registry);
	ask->description = "Team version";
	ask->Find(3)->Property("instructions")->value = "Answer like the team wants.";
	std::filesystem::create_directories(folder / "repo" / ".redsquirrel" / "flows");
	ASSERT_TRUE(SaveFlow(*ask, folder / "repo" / ".redsquirrel" / "flows" / "Ask.xml"));
	ask->name = "Review";
	ask->description = "Mine";
	std::filesystem::create_directories(folder / "personal");
	ASSERT_TRUE(SaveFlow(*ask, folder / "personal" / "Review.xml"));

	const std::vector<FlowEntry> flows = library->List();
	const std::size_t builtIn = MakeBuiltInFlows(registry).size();
	ASSERT_EQ(flows.size(), builtIn);   // Ask, Build, Review (the person's), Review page, then the ready-made ones
	EXPECT_EQ(flows[0].name, "Ask");
	EXPECT_EQ(flows[0].origin, FlowOrigin::Team);
	EXPECT_EQ(flows[1].origin, FlowOrigin::BuiltIn);
	EXPECT_EQ(flows[2].name, "Review");
	EXPECT_EQ(flows[2].origin, FlowOrigin::Personal);
	EXPECT_EQ(service->Send(conversation.id, "Nope", "hi"), SendOutcome::UnknownFlow);

	transport->Queue({ 200, TextReply("ok"), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "Who calls Move?"), SendOutcome::Started);
	WaitFor(ChatEventKind::Finished);
	EXPECT_EQ(Json::parse(transport->Requests().at(0).body)["messages"][0]["content"], "Answer like the team wants.");
}

TEST_F(ChatTest, AMessageWhileTheAgentWorksBecomesANote)
{
	// The first model call holds until the note is waiting, so the agent takes it before its second call.
	auto holding = std::make_shared<std::atomic<bool>>(true);
	struct HoldingTransport : RecordedTransport
	{
		std::shared_ptr<std::atomic<bool>> hold;
		std::atomic<bool> entered{ false };
		HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
		{
			entered.store(true, std::memory_order_release);
			while (hold->load(std::memory_order_acquire))
				std::this_thread::sleep_for(1ms);
			return RecordedTransport::Post(request, onChunk, cancel);
		}
	};
	auto slow = std::make_shared<HoldingTransport>();
	slow->hold = holding;
	transport = slow;
	service.reset();
	StartService();

	transport->Queue({ 200, ToolCallReply("callers", { { "symbol", "Move" } }), {}, {} });
	transport->Queue({ 200, TextReply("Only motion/ has callers."), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "Who calls Move?"), SendOutcome::Started);
	while (!slow->entered.load(std::memory_order_acquire))   // the agent is inside its first model call
		std::this_thread::sleep_for(1ms);
	EXPECT_EQ(service->Send(conversation.id, "Ask", "Only in motion/"), SendOutcome::Steered);
	while (!service->NoteWaiting(conversation.id))   // the note sender runs on its own thread
		std::this_thread::sleep_for(1ms);
	holding->store(false, std::memory_order_release);

	const ChatEvent note = WaitFor(ChatEventKind::Note);
	EXPECT_EQ(note.detail, "The agent reads it before its next step");
	WaitFor(ChatEventKind::Finished);
	const Json messages = Json::parse(transport->Requests().at(1).body)["messages"];
	EXPECT_EQ(messages.back()["content"], "A note from the person while you work: Only in motion/");
}

TEST_F(ChatTest, TwoConversationsRunAtOnceAndEachCanBeShownAgain)
{
	const std::string other = RSCore::Instance().Conversations().Create(repository.id, "Other").id;
	transport->Queue({ 200, TextReply("1. Clamp"), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Build", "Clamp the target"), SendOutcome::Started);
	WaitFor(ChatEventKind::Waiting);
	transport->Queue({ 500, R"({"error":{"message":"overloaded"}})", {}, {} });
	ASSERT_EQ(service->Send(other, "Ask", "Who calls Move?"), SendOutcome::Started);   // the first one waits meanwhile
	WaitFor(ChatEventKind::Paused);

	EXPECT_EQ(service->StatusOf(conversation.id), RunStatus::Waiting);
	EXPECT_EQ(service->StatusOf(other), RunStatus::Paused);
	EXPECT_FALSE(service->AnyRunning());
	const std::optional<ChatEvent> waiting = service->CurrentState(conversation.id);
	ASSERT_TRUE(waiting.has_value());
	EXPECT_EQ(waiting->kind, ChatEventKind::Waiting);
	EXPECT_EQ(waiting->nodeName, "Approve plan");
	EXPECT_EQ(waiting->text, "1. Clamp");
	const std::optional<ChatEvent> paused = service->CurrentState(other);
	ASSERT_TRUE(paused.has_value());
	EXPECT_EQ(paused->kind, ChatEventKind::Paused);
	EXPECT_NE(paused->text.find("overloaded"), std::string::npos);
	EXPECT_FALSE(service->CurrentState("no-such-chat").has_value());

	transport->Queue({ 200, TextReply("Diff\n--- a/x\n+++ b/x"), {}, {} });
	ASSERT_TRUE(service->Decide(conversation.id, true));   // deciding one leaves the other alone
	WaitFor(ChatEventKind::Waiting);
	EXPECT_EQ(service->StatusOf(other), RunStatus::Paused);
	service->Cancel(conversation.id);
	service->Cancel(other);
	WaitFor(ChatEventKind::Cancelled);
	WaitFor(ChatEventKind::Cancelled);
}

TEST_F(ChatTest, AWorkingRunReportsItsStep)
{
	auto holding = std::make_shared<std::atomic<bool>>(true);
	struct HoldingTransport : RecordedTransport
	{
		std::shared_ptr<std::atomic<bool>> hold;
		std::atomic<bool> entered{ false };
		HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override
		{
			entered.store(true, std::memory_order_release);
			while (hold->load(std::memory_order_acquire))
				std::this_thread::sleep_for(1ms);
			return RecordedTransport::Post(request, onChunk, cancel);
		}
	};
	auto slow = std::make_shared<HoldingTransport>();
	slow->hold = holding;
	transport = slow;
	service.reset();
	StartService();
	transport->Queue({ 200, TextReply("Axis::Home."), {}, {} });
	ASSERT_EQ(service->Send(conversation.id, "Ask", "Who calls Move?"), SendOutcome::Started);
	while (!slow->entered.load(std::memory_order_acquire))
		std::this_thread::sleep_for(1ms);

	EXPECT_TRUE(service->AnyRunning());
	const std::optional<ChatEvent> working = service->CurrentState(conversation.id);
	ASSERT_TRUE(working.has_value());
	EXPECT_EQ(working->kind, ChatEventKind::Step);
	EXPECT_EQ(working->nodeName, "Answer");
	holding->store(false, std::memory_order_release);
	WaitFor(ChatEventKind::Finished);
	EXPECT_FALSE(service->CurrentState(conversation.id).has_value());   // gone once its last event was taken
}

TEST_F(ChatTest, TheFlowEditorSavesForThePersonOrTheTeam)
{
	std::unique_ptr<FlowGraph> flow = library->Load("Build");
	ASSERT_NE(flow, nullptr);
	flow->name = "Build carefully";
	std::filesystem::path saved;
	EXPECT_EQ(library->Save(*flow, FlowOrigin::Personal, &saved), "");
	EXPECT_EQ(saved, folder / "personal" / "Build_carefully.xml");
	flow->name = "Team review";
	EXPECT_EQ(library->Save(*flow, FlowOrigin::Team, &saved), "");
	EXPECT_EQ(saved, folder / "repo" / ".redsquirrel" / "flows" / "Team_review.xml");
	EXPECT_NE(library->Save(*flow, FlowOrigin::BuiltIn), "");
	flow->name = "??";
	EXPECT_EQ(library->Save(*flow, FlowOrigin::Personal), "Give the playbook a name first");

	const std::vector<FlowEntry> flows = library->List();
	const std::size_t builtIn = MakeBuiltInFlows(registry).size();
	ASSERT_EQ(flows.size(), builtIn + 2);   // the built-in ones, then the team's and the person's
	EXPECT_FALSE(flows[3].needsModel);   // Review page runs offline
	EXPECT_TRUE(flows[0].needsModel);
	EXPECT_EQ(flows[builtIn].name, "Team review");
	EXPECT_EQ(flows[builtIn + 1].name, "Build carefully");
	EXPECT_EQ(library->Load("Build carefully")->Nodes().size(), library->Load("Build")->Nodes().size());
}

TEST_F(ChatTest, EveryBuiltInFlowHasASectionAndPassesItsChecks)
{
	// Every command the ready-made flows use changes nothing, except these, which wait behind an approval.
	std::set<std::string> changing = { "apply_diff", "create_branch", "import_page", "remember" };
	changing.insert(ReplayWriteCommandNames().begin(), ReplayWriteCommandNames().end());
	const auto changes = [&](const std::string& tool) { return (changing.count(tool) != 0); };
	for (const std::unique_ptr<FlowGraph>& flow : MakeBuiltInFlows(registry))
	{
		EXPECT_FALSE(flow->section.empty()) << flow->name;
		EXPECT_EQ(CheckFlow(*flow, *library, changes), std::vector<std::string>{}) << flow->name;
	}
}

TEST_F(ChatTest, FlowChecksFindChangesWithoutApprovalAndSubflowsThatWaitOrLoop)
{
	const auto changes = [](const std::string& tool) { return (tool == "create_branch"); };
	FlowGraph flow(registry);
	flow.name = "Careless";
	FlowNode* make = flow.Add("NodeTool", "Make it");
	make->Property("tool")->value = "create_branch";
	make->Property("arguments")->value = "{}";
	FlowNode* inner = flow.Add("NodeSubflow", "Inner");
	inner->Property("flow")->value = "Review branch for a pull request";   // waits for a person inside
	FlowNode* missing = flow.Add("NodeSubflow", "Missing");
	missing->Property("flow")->value = "No such flow";
	flow.Connect(kStartNodeId, kPin1, make->id, kPin1);
	flow.Connect(make->id, kPin1, inner->id, kPin1);
	flow.Connect(inner->id, kPin1, missing->id, kPin1);
	flow.Connect(missing->id, kPin1, kEndNodeId, kPin1);
	const std::vector<std::string> problems = CheckFlow(flow, *library, changes);
	const auto mentions = [&](const std::string& text)
	{
		return (std::any_of(problems.begin(), problems.end(), [&](const std::string& problem) { return problem.find(text) != std::string::npos; }));
	};
	EXPECT_TRUE(mentions("\"Make it\" changes the repository with no approval before it"));
	EXPECT_TRUE(mentions("waits for a person"));
	EXPECT_TRUE(mentions("No such flow, which does not exist"));
}

TEST_F(ChatTest, ASubflowRunsInsideOneStepAndAValueStepFillsItsText)
{
	// The inner flow: one Value step. The outer: a Subflow, then a Value that uses what came back.
	FlowGraph inner(registry);
	inner.name = "Inner";
	FlowNode* name = inner.Add("NodeValue", "Name it");
	name->Property("output")->value = "branch";
	name->Property("text")->value = "review/{{question}}";
	inner.Connect(kStartNodeId, kPin1, name->id, kPin1);
	inner.Connect(name->id, kPin1, kEndNodeId, kPin1);
	std::filesystem::create_directories(folder / "personal");
	ASSERT_TRUE(SaveFlow(inner, folder / "personal" / "Inner.xml"));

	FlowGraph outer(registry);
	FlowNode* run = outer.Add("NodeSubflow", "Run inner");
	run->Property("flow")->value = "Inner";
	FlowNode* say = outer.Add("NodeValue", "Say it");
	say->Property("output")->value = "answer";
	say->Property("text")->value = "made {{branch}}";
	outer.Connect(kStartNodeId, kPin1, run->id, kPin1);
	outer.Connect(run->id, kPin1, say->id, kPin1);
	outer.Connect(say->id, kPin1, kEndNodeId, kPin1);

	AgentServices services;
	services.loadFlow = [this](const std::string& flowName) { return library->Load(flowName); };
	FlowContext context;
	context.services = &services;
	context.values["question"] = "feature/timing";
	EXPECT_EQ(RunFlowInline(outer, context).state, NodeState::Done);
	EXPECT_EQ(context.values["answer"], "made review/feature/timing");

	// A flow that runs itself stops after four levels instead of running forever.
	run->Property("flow")->value = "Loop";
	outer.name = "Loop";
	ASSERT_TRUE(SaveFlow(outer, folder / "personal" / "Loop.xml"));
	FlowContext looping;
	looping.services = &services;
	const NodeResult result = RunFlowInline(outer, looping);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_NE(result.message.find("more than 4 deep"), std::string::npos);
}

TEST_F(ChatTest, ARunCountsTokensStepByStepAndRunsOnceToTheEnd)
{
	transport->Queue({ 200, ToolCallReply("callers", { { "symbol", "Move" } }), {}, {} });
	transport->Queue({ 200, TextReply("Axis::Home calls Move."), {}, {} });
	const ChatOnceResult once = RunChatOnce(*service, conversation.id, "Ask", "Who calls Move?", {}, 5s);
	EXPECT_EQ(once.status, "finished");
	EXPECT_EQ(once.answer, "Axis::Home calls Move.");
	ASSERT_EQ(once.nodeTokens.size(), 1u);   // the Answer step made both model calls
	EXPECT_EQ(once.nodeTokens[0].calls, 2);
	EXPECT_EQ(once.nodeTokens[0].usage.output, once.usage.output);
	EXPECT_FALSE(once.nodeTokens[0].name.empty());
	EXPECT_FALSE(once.steps.empty());
	const Json json = ChatOnceToJson(once);
	EXPECT_EQ(json["modelCalls"], 2);
	EXPECT_EQ(json["nodeTokens"][0]["usage"]["output"], once.usage.output);
	EXPECT_NE(ChatOnceUsageText(once).find("2 model calls"), std::string::npos);

	EXPECT_EQ(RunChatOnce(*service, conversation.id, "No such flow", "x", {}, 5s).status, "unknown_flow");
}

TEST_F(ChatTest, ARunOnceStopsAtAnApprovalForAPerson)
{
	transport->Queue({ 200, TextReply("1. Clamp the target in Move"), {}, {} });
	const ChatOnceResult once = RunChatOnce(*service, conversation.id, "Build", "Clamp the target", {}, 5s);
	EXPECT_EQ(once.status, "waiting");
	EXPECT_EQ(once.answer, "1. Clamp the target in Move");   // the plan to approve
	EXPECT_EQ(RunChatOnce(*service, conversation.id, "Build", "again", {}, 5s).status, "busy");
}
