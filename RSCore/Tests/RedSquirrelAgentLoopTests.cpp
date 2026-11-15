#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>

#include "RedSquirrelAgentLoop.h"
#include "RedSquirrelAgentLoopNode.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFakeLlama.h"
#include "RedSquirrelFlowEdit.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelFlowSpec.h"

using namespace redsquirrel;

namespace
{
	// The stub, except that the check of one step fails a given number of times before it passes.
	class FailsThenPassesModel : public StubAgentModel
	{
	public:
		FailsThenPassesModel(int step, int failures) : step(step), failures(failures) {}
		AgentCheckReply Check(const std::string& task, int stepNumber, const std::string& stepText, const std::string& output) override
		{
			AgentCheckReply reply = StubAgentModel::Check(task, stepNumber, stepText, output);
			if (stepNumber == step && ++checks[stepNumber] <= failures)
			{
				reply.passed = false;
				reply.note = "not yet";
			}
			return reply;
		}

	private:
		int step;
		int failures;
		std::map<int, int> checks;
	};

	AgentLoopState RunLoop(const AgentLoopSettings& settings, const std::string& task, AgentLoopModel& model)
	{
		AgentLoopState state;
		AgentLoop(settings, model).Run(state, task, "");
		return state;
	}

	std::unique_ptr<FlowGraph> LoopFlow(const FlowRegistry& registry, const std::string& task, int maxRetries)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		FlowNode* loop = flow->Add("NodeAgentLoop");
		loop->Property("task")->value = task;
		loop->Property("maxRetries")->value = std::to_string(maxRetries);
		EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, loop->id, kPin1), "");
		EXPECT_EQ(flow->Connect(loop->id, kPin1, kEndNodeId, kPin1), "");
		EXPECT_EQ(flow->Connect(loop->id, kPin2, kEndNodeId, kPin1), "");
		return flow;
	}
}

TEST(AgentLoop, AHappyPathPlansDoesAndChecksEveryStep)
{
	StubAgentModel model;
	const AgentLoopState state = RunLoop({}, "Summarise the change", model);
	EXPECT_EQ(state.status, AgentLoopStatus::Done);
	ASSERT_EQ(state.steps.size(), 3u);
	ASSERT_EQ(state.journal.size(), 3u);
	for (std::size_t index = 0; index < state.journal.size(); ++index)
	{
		EXPECT_EQ(state.journal[index].step, static_cast<int>(index) + 1);
		EXPECT_EQ(state.journal[index].attempt, 1);
		EXPECT_EQ(state.journal[index].state, AgentStepState::Done);
		EXPECT_EQ(state.journal[index].note, "check passed");
		EXPECT_EQ(state.journal[index].tokens, StubAgentModel::kWorkTokens + StubAgentModel::kCheckTokens);
	}
	EXPECT_EQ(state.tokensUsed, StubAgentModel::kPlanTokens + 3 * (StubAgentModel::kWorkTokens + StubAgentModel::kCheckTokens));
	EXPECT_FALSE(state.Escalated());
	EXPECT_EQ(state.outputs.size(), 3u);
}

TEST(AgentLoop, WithoutAPlanTheTaskIsTheOnlyStepAndMaxStepsCutsThePlan)
{
	StubAgentModel model;
	AgentLoopSettings noPlan;
	noPlan.plan = false;
	const AgentLoopState single = RunLoop(noPlan, "Do it", model);
	EXPECT_EQ(single.status, AgentLoopStatus::Done);
	ASSERT_EQ(single.steps.size(), 1u);
	EXPECT_EQ(single.steps[0], "Do it");
	EXPECT_EQ(single.planTokens, 0);

	AgentLoopSettings twoSteps;
	twoSteps.maxSteps = 2;
	EXPECT_EQ(RunLoop(twoSteps, "Do it", model).steps.size(), 2u);
}

TEST(AgentLoop, AFailedCheckIsRetriedAndThenPasses)
{
	FailsThenPassesModel model(2, 1);
	const AgentLoopState state = RunLoop({}, "Do it", model);
	EXPECT_EQ(state.status, AgentLoopStatus::Done);
	ASSERT_EQ(state.journal.size(), 4u);
	EXPECT_EQ(state.journal[1].step, 2);
	EXPECT_EQ(state.journal[1].state, AgentStepState::Retried);
	EXPECT_EQ(state.journal[1].note, "check failed: not yet");
	EXPECT_EQ(state.journal[2].step, 2);
	EXPECT_EQ(state.journal[2].attempt, 2);
	EXPECT_EQ(state.journal[2].state, AgentStepState::Done);
	EXPECT_FALSE(state.Escalated());
}

TEST(AgentLoop, RetriesUsedUpAsksThePersonAndNothingRunsOn)
{
	StubAgentModel model;
	const AgentLoopState state = RunLoop({}, "Do it stub:fail-step-2", model);
	EXPECT_EQ(state.status, AgentLoopStatus::WaitingForPerson);
	ASSERT_EQ(state.journal.size(), 4u);   // step 1 done, step 2 tried three times
	EXPECT_EQ(state.journal[1].state, AgentStepState::Retried);
	EXPECT_EQ(state.journal[2].state, AgentStepState::Retried);
	EXPECT_EQ(state.journal[3].state, AgentStepState::Escalated);
	EXPECT_EQ(state.journal[3].step, 2);
	EXPECT_NE(state.escalation.find("no retries left"), std::string::npos) << state.escalation;
	EXPECT_EQ(state.currentStep, 1) << "step 3 has not started";
	EXPECT_TRUE(state.Escalated());
}

TEST(AgentLoop, AFailMarkerForStepTwoDoesNotTouchStepTwenty)
{
	StubAgentModel model;
	EXPECT_TRUE(model.Check("stub:fail-step-20", 2, "", "").passed);
	EXPECT_FALSE(model.Check("stub:fail-step-2", 2, "", "").passed);
	EXPECT_TRUE(model.Check("stub:fail-step-2", 3, "", "").passed);
}

TEST(AgentLoop, AnExhaustedBudgetAsksThePersonBeforeTheNextTry)
{
	StubAgentModel model;
	AgentLoopSettings small;
	small.budget = 200;   // the plan and step 1 use 190, step 2 reaches 340
	const AgentLoopState state = RunLoop(small, "Do it", model);
	EXPECT_EQ(state.status, AgentLoopStatus::WaitingForPerson);
	ASSERT_EQ(state.journal.size(), 3u);
	EXPECT_EQ(state.journal[1].state, AgentStepState::Done);
	EXPECT_EQ(state.journal[2].state, AgentStepState::Escalated);
	EXPECT_EQ(state.journal[2].step, 3);
	EXPECT_EQ(state.journal[2].tokens, 0);
	EXPECT_NE(state.escalation.find("budget"), std::string::npos) << state.escalation;
}

TEST(AgentLoop, StopEndsTheLoopAndTheJournalKeepsTheEscalation)
{
	StubAgentModel model;
	const AgentLoop loop({}, model);
	AgentLoopState state;
	loop.Run(state, "Do it stub:fail-step-2", "");
	ASSERT_EQ(state.status, AgentLoopStatus::WaitingForPerson);
	loop.Stop(state);
	EXPECT_EQ(state.status, AgentLoopStatus::Stopped);
	EXPECT_EQ(state.journal.back().state, AgentStepState::Escalated);
	EXPECT_NE(state.journal.back().note.find("Stopped by you"), std::string::npos);
}

TEST(AgentLoop, ContinueGivesOneMoreTryAndFinishesWhenItPasses)
{
	FailsThenPassesModel model(2, 1);
	AgentLoopSettings strict;
	strict.maxRetries = 0;
	const AgentLoop loop(strict, model);
	AgentLoopState state;
	loop.Run(state, "Do it", "");
	ASSERT_EQ(state.status, AgentLoopStatus::WaitingForPerson);
	EXPECT_EQ(state.journal.back().state, AgentStepState::Escalated);
	loop.Continue(state);
	EXPECT_EQ(state.status, AgentLoopStatus::Idle);
	loop.Run(state, "Do it", "");
	EXPECT_EQ(state.status, AgentLoopStatus::Done);
	ASSERT_EQ(state.journal.size(), 4u);
	EXPECT_EQ(state.journal[1].state, AgentStepState::Escalated);
	EXPECT_EQ(state.journal[2].step, 2);
	EXPECT_EQ(state.journal[2].attempt, 2);
	EXPECT_EQ(state.journal[2].state, AgentStepState::Done);
}

TEST(AgentLoop, ContinueAfterAFailingTryEscalatesAgainAndABudgetStopGetsAFreshBudget)
{
	StubAgentModel model;
	AgentLoopSettings strict;
	strict.maxRetries = 0;
	const AgentLoop loop(strict, model);
	AgentLoopState state;
	loop.Run(state, "Do it stub:fail-step-2", "");
	loop.Continue(state);
	loop.Run(state, "Do it stub:fail-step-2", "");
	EXPECT_EQ(state.status, AgentLoopStatus::WaitingForPerson) << "the one more try failed as well";
	EXPECT_EQ(state.journal.back().attempt, 2);

	AgentLoopSettings small;
	small.budget = 200;
	const AgentLoop poor(small, model);
	AgentLoopState broke;
	poor.Run(broke, "Do it", "");
	ASSERT_EQ(broke.status, AgentLoopStatus::WaitingForPerson);
	poor.Continue(broke);
	EXPECT_GT(broke.budgetLimit, 200);
	poor.Run(broke, "Do it", "");
	EXPECT_EQ(broke.status, AgentLoopStatus::Done);
}

TEST(AgentLoop, TheStateSurvivesBeingSavedAsText)
{
	StubAgentModel model;
	AgentLoopState state;
	AgentLoop({}, model).Run(state, "Do it stub:fail-step-3", "");
	const std::optional<AgentLoopState> loaded = AgentLoopState::Decode(state.Encode());
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->status, AgentLoopStatus::WaitingForPerson);
	EXPECT_EQ(loaded->journal.size(), state.journal.size());
	EXPECT_EQ(loaded->tokensUsed, state.tokensUsed);
	EXPECT_EQ(loaded->steps, state.steps);
	EXPECT_EQ(loaded->JournalText(), state.JournalText());
	EXPECT_FALSE(AgentLoopState::Decode("not json").has_value());
}

TEST(AgentLoopNode, TheSpecIsRegisteredWithItsPortsAndIsOfflineByDefault)
{
	const NodeSpec* spec = BuiltInNodeSpecs().Find("NodeAgentLoop");
	ASSERT_NE(spec, nullptr);
	EXPECT_EQ(spec->title, "Agent loop");
	EXPECT_EQ(spec->category, "AI");
	ASSERT_EQ(spec->inputs.size(), 2u);
	EXPECT_EQ(spec->inputs[0].name, "task");
	EXPECT_EQ(spec->inputs[0].type, PortType::Text);
	EXPECT_EQ(spec->inputs[1].name, "context");
	ASSERT_EQ(spec->outputs.size(), 3u);
	EXPECT_EQ(spec->outputs[0].name, "result");
	EXPECT_EQ(spec->outputs[1].name, "journal");
	EXPECT_EQ(spec->outputs[1].type, PortType::List);
	EXPECT_EQ(spec->outputs[2].name, "status");

	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const std::unique_ptr<FlowNode> node = registry.Create("NodeAgentLoop");
	ASSERT_NE(node, nullptr);
	EXPECT_EQ(node->name, "Agent loop");
	EXPECT_TRUE(node->Toggle("plan"));
	EXPECT_EQ(node->Number("maxSteps"), 6);
	EXPECT_EQ(node->Number("maxRetries"), 2);
	EXPECT_EQ(node->Number("budget"), 20000);
	EXPECT_EQ(node->Text("model"), "stub");
	EXPECT_EQ(node->Text("escalate"), "person");
	EXPECT_FALSE(node->NeedsModel());
	node->Property("model")->value = "small";
	EXPECT_TRUE(node->NeedsModel());
}

TEST(AgentLoopNode, AFlowRunWaitsForThePersonAndStopEndsItWithTheJournal)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto flow = LoopFlow(registry, "stub:fail-step-2", 0);
	FlowContext context;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);
	EXPECT_NE(run.Snapshot().message.find("needs you"), std::string::npos) << run.Snapshot().message;
	EXPECT_EQ(run.Snapshot().values.at("agentStatus"), "Waiting for you");
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Waiting) << "nothing runs on until the person answers";

	run.Decide(false);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
	const auto values = run.Snapshot().values;
	EXPECT_EQ(values.at("agentStatus"), "Stopped");
	EXPECT_NE(values.at("agentJournal").find("escalated"), std::string::npos);
	EXPECT_NE(values.at("agentJournal").find("Stopped by you"), std::string::npos);
	const std::optional<AgentLoopState> state = AgentLoopState::Decode(values.at(AgentLoopStateKey(kFirstCustomNodeId)));
	ASSERT_TRUE(state.has_value());
	EXPECT_EQ(state->status, AgentLoopStatus::Stopped);
}

TEST(AgentLoopNode, AStopAnsweredOnEscalationEndsTheRunEvenWhenTheStoppedOutputIsUnlinked)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	auto flow = std::make_unique<FlowGraph>(registry);
	FlowNode* loop = flow->Add("NodeAgentLoop");
	loop->Property("task")->value = "stub:fail-step-2";
	loop->Property("maxRetries")->value = "0";
	EXPECT_EQ(flow->Connect(kStartNodeId, kPin1, loop->id, kPin1), "");
	EXPECT_EQ(flow->Connect(loop->id, kPin1, kEndNodeId, kPin1), "");
	FlowContext context;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);

	run.Decide(false);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished) << "a person's Stop ends the run; it does not pause for the unlinked Stopped output";
	EXPECT_EQ(run.Snapshot().values.at("agentStatus"), "Stopped");
	EXPECT_EQ(run.Snapshot().message.find("No next step"), std::string::npos) << run.Snapshot().message;
}

TEST(AgentLoopNode, ContinueRunsOneMoreTryAndAskedAgainWhenItFailsAgain)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto flow = LoopFlow(registry, "stub:fail-step-2", 0);
	FlowContext context;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Waiting);

	run.Decide(true);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Waiting) << "the stub fails step 2 every time";
	const std::string journal = run.Snapshot().values.at("agentJournal");
	EXPECT_NE(journal.find("Step 2, try 2"), std::string::npos) << journal;
	run.Decide(false);
	run.WaitUntilStopped();
	EXPECT_EQ(run.Status(), RunStatus::Finished);
}

TEST(AgentLoopNode, ATaskThatPassesFinishesWithTheResultJournalAndStatus)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto flow = LoopFlow(registry, "Plain task", 2);
	FlowContext context;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Finished);
	const auto values = run.Snapshot().values;
	EXPECT_EQ(values.at("agentStatus"), "Done");
	EXPECT_NE(values.at("answer").find("Result of step 3"), std::string::npos);
	EXPECT_NE(values.at("agentJournal").find("check passed"), std::string::npos);
}

TEST(AgentLoopNode, AnEmptyTaskOnlyRunsWithTheStubAndTheTaskValueWinsOverTheSetting)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	std::unique_ptr<FlowNode> node = registry.Create("NodeAgentLoop");
	node->id = 3;
	FlowContext context;
	EXPECT_EQ(node->Execute(context).state, NodeState::Done) << "the stub walks its plan even before a task is written";
	node->Property("model")->value = "small";
	FlowContext other;
	EXPECT_EQ(node->Execute(other).state, NodeState::Error) << "a real model needs a task";

	node->Property("model")->value = "stub";
	node->Property("task")->value = "from the setting stub:fail-step-1";
	FlowContext third;
	third.values["question"] = "from the value";
	EXPECT_EQ(node->Execute(third).state, NodeState::Done) << "the value, not the failing setting, was the task";
}

TEST(FlowEditJoin, AStepAddedAloneJoinsTheMainPathAndAWireOrdersItsSteps)
{
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	FlowGraph flow(registry);
	const NodeId loop = flow.Add("NodeAgentLoop")->id;
	EXPECT_EQ(AppendBeforeEnd(flow, loop), "");
	EXPECT_EQ(LinksInto(flow, loop, kPin1).size(), 1u);
	EXPECT_EQ(LinksInto(flow, kEndNodeId, kPin1).size(), 1u);

	const NodeId templateNode = flow.Add("NodeTemplate")->id;
	EXPECT_EQ(AppendBeforeEnd(flow, templateNode), "");
	ASSERT_EQ(LinksInto(flow, templateNode, kPin1).size(), 1u);
	EXPECT_EQ(LinksInto(flow, templateNode, kPin1).front().source, loop) << "added last, so it runs last";

	EXPECT_EQ(flow.ConnectData(templateNode, "text", loop, "task"), "");
	EXPECT_EQ(OrderBefore(flow, templateNode, loop), "");
	ASSERT_EQ(LinksInto(flow, loop, kPin1).size(), 1u);
	EXPECT_EQ(LinksInto(flow, loop, kPin1).front().source, templateNode) << "the producer now runs first";
	EXPECT_EQ(LinksInto(flow, templateNode, kPin1).front().source, kStartNodeId);
	ASSERT_EQ(LinksInto(flow, kEndNodeId, kPin1).size(), 1u);
	EXPECT_EQ(LinksInto(flow, kEndNodeId, kPin1).front().source, loop);
}

namespace
{
	// The local slot, on its own hub and the in-process stand-in.
	struct LocalSlotRig
	{
		LocalSlotRig()
			: stand(std::make_shared<FakeLlamaServer>(FakeLlamaServer::Options{ 20, 2 })),
			  manager(hub, [this] { return MakeFakeLlamaBackend(stand); }, MakeFakeLlamaTransport(stand), Quick())
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_local_slot";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder);
			std::ofstream(folder / "llama-server") << "x";
			std::ofstream(folder / "m.gguf") << "weights";
			settings.program = folder / "llama-server";
			settings.model = folder / "m.gguf";
			settings.port = 18182;
			services.localModel = &manager;
		}
		~LocalSlotRig() { manager.Stop(); hub.WaitForIdle(5.0); std::filesystem::remove_all(folder); }
		static LocalModelOptions Quick()
		{
			LocalModelOptions options;
			options.healthSeconds = 0.05;
			options.watchSeconds = 0.02;
			return options;
		}
		TaskHub hub;
		std::shared_ptr<FakeLlamaServer> stand;
		LocalModelManager manager;
		std::filesystem::path folder;
		LocalModelSettings settings;
		AgentServices services;
	};
}

TEST(AgentLoopNode, TheLocalSlotFallsBackToTheRulesWhenTheModelIsOffAndSaysSo)
{
	LocalSlotRig rig;
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto flow = LoopFlow(registry, "Summarise the change", 0);
	flow->Find(kFirstCustomNodeId)->Property("model")->value = "local";
	EXPECT_FALSE(flow->Find(kFirstCustomNodeId)->NeedsModel());   // it works offline, by the rules

	FlowContext context;
	context.services = &rig.services;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Finished) << run.Snapshot().message;
	EXPECT_EQ(run.Snapshot().values.at("agentStatus"), "Done");
	EXPECT_EQ(run.Snapshot().values.at("agentJournal").rfind("Answered by rules (the local model is off)", 0), 0u) << run.Snapshot().values.at("agentJournal");
	EXPECT_EQ(rig.stand->requests.load(), 0);   // nothing was asked of a model
}

TEST(AgentLoopNode, TheLocalSlotUsesTheModelOnThisPcWhenItIsReady)
{
	LocalSlotRig rig;
	rig.manager.Start(rig.settings);
	ASSERT_TRUE(rig.manager.WaitFor(LocalModelManager::Status::Ready, 5.0));
	FlowRegistry registry;
	RegisterAgentNodes(registry);
	const auto flow = LoopFlow(registry, "Summarise the change", 0);
	flow->Find(kFirstCustomNodeId)->Property("model")->value = "local";
	FlowContext context;
	context.services = &rig.services;
	FlowRun run(*flow, context);
	run.Start();
	run.WaitUntilStopped();
	EXPECT_GT(rig.stand->requests.load(), 2);   // the health check and the plan asked it
	EXPECT_EQ(run.Snapshot().values.at("agentJournal").find("Answered by rules"), std::string::npos);
}
