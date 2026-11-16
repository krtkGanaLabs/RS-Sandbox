#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelPresetLibrary.h"

// Auto mode for Task jobs (docs/plans/automode.md): no confirm between steps; the same commits, budgets and journal; it still stops and asks on a
// failing check, a budget, an approve-class tool and the final move of the person's branch; the mode can be switched on a running job.

using namespace redsquirrel;

namespace
{
	class AgentAutoModeTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			data = std::filesystem::temp_directory_path() / ("redsquirrel_automode_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(data);
			std::filesystem::create_directories(data);
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(data, error);
		}

		AgentJobRunSetup TaskSetup(const std::string& id, int commits, AgentTaskMode mode, int failStep = 0, int failTimes = 0, bool pauseAfterLast = false)
		{
			AgentJobRunSetup setup;
			setup.meta.id = id;
			setup.meta.title = id;
			setup.meta.kind = "task";
			setup.meta.preset = (mode == AgentTaskMode::Auto ? "agent-task-auto" : "agent-task-step");
			setup.meta.mode = AgentTaskModeName(mode);
			setup.meta.packetId = "0123456789ab";
			setup.meta.repo = "repo-aabbccdd";
			setup.meta.budget = AgentJobBudget::ForKind("task");
			setup.dataFolder = data;
			setup.script = AgentJobStubTask(commits, failStep, failTimes, 0, pauseAfterLast, mode);
			setup.script.stepMillis = 0;
			setup.doStep = [this](int index, std::string& summary)
			{
				made.push_back(index);
				summary = "feat(stub): change " + std::to_string(index + 1);
				return std::string();
			};
			return setup;
		}

		// Answers the card of the job once it shows (a person's click), from another thread.
		static std::thread Answer(AgentJobRun& run, bool accepted, std::string& reasonSeen)
		{
			return std::thread([&run, accepted, &reasonSeen]
				{
					for (int tries = 0; tries < 2000 && !run.Approving().active; ++tries)
						std::this_thread::sleep_for(std::chrono::milliseconds(2));
					reasonSeen = run.WaitingReason();
					run.AnswerApproval(accepted);
				});
		}

		static AgentCommitRecord Commit(const std::string& id, AgentReview review, const std::string& tests = "passed")
		{
			AgentCommitRecord commit;
			commit.changeId = id;
			commit.subject = "feat(stub): " + id;
			commit.review = review;
			commit.testsResult = tests;
			return commit;
		}

		std::filesystem::path data;
		std::vector<int> made;
	};
}

TEST_F(AgentAutoModeTest, TheModeNamesRoundTripAndAnythingElseIsTheFallback)
{
	EXPECT_STREQ(AgentTaskModeName(AgentTaskMode::Step), "step");
	EXPECT_STREQ(AgentTaskModeName(AgentTaskMode::Auto), "auto");
	EXPECT_EQ(AgentTaskModeFromText("auto"), AgentTaskMode::Auto);
	EXPECT_EQ(AgentTaskModeFromText("AUTO"), AgentTaskMode::Auto);
	EXPECT_EQ(AgentTaskModeFromText("step"), AgentTaskMode::Step);
	EXPECT_EQ(AgentTaskModeFromText(""), AgentTaskMode::Step) << "the default stays step by step";
	EXPECT_EQ(AgentTaskModeFromText("whenever"), AgentTaskMode::Step);
	EXPECT_EQ(AgentTaskModeFromText("whenever", AgentTaskMode::Auto), AgentTaskMode::Auto);
}

TEST_F(AgentAutoModeTest, TheSettingExistsAndDefaultsToStepByStep)
{
	const SettingDefinition* definition = FindSetting("agent_task_mode_default");
	ASSERT_NE(definition, nullptr);
	EXPECT_EQ(definition->defaultValue, "step");
	ASSERT_EQ(definition->choices.size(), 2u);
	EXPECT_EQ(definition->choices[0], "step");
	EXPECT_EQ(definition->choices[1], "auto");
}

TEST_F(AgentAutoModeTest, TheModeAndTheConfirmCountAreInJobJsonAndAnOldFileReadsStep)
{
	AgentJobMeta meta;
	meta.id = "task-1";
	meta.mode = "auto";
	meta.confirmsAsked = 2;
	AgentJobMeta back;
	ASSERT_TRUE(AgentJobMetaFromJson(AgentJobMetaToJson(meta), back));
	EXPECT_EQ(back.mode, "auto");
	EXPECT_EQ(back.confirmsAsked, 2);
	EXPECT_TRUE(back.IsAuto());

	nlohmann::json old = AgentJobMetaToJson(meta);
	old.erase("mode");
	old.erase("confirms_asked");
	AgentJobMeta older;
	ASSERT_TRUE(AgentJobMetaFromJson(old, older));
	EXPECT_EQ(older.mode, "step");
	EXPECT_EQ(older.confirmsAsked, 0);
	EXPECT_FALSE(older.IsAuto());

	old["mode"] = "sideways";
	ASSERT_TRUE(AgentJobMetaFromJson(old, older));
	EXPECT_EQ(older.mode, "step") << "an unknown mode is step by step";
}

TEST_F(AgentAutoModeTest, AnAutoJobRunsEveryStepWithoutOneConfirm)
{
	AgentJobRun run(TaskSetup("auto-1", 3, AgentTaskMode::Auto));
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_EQ(made, (std::vector<int>{ 0, 1, 2 })) << "one commit per step";
	EXPECT_EQ(run.ConfirmsAsked(), 0);
	EXPECT_EQ(meta.confirmsAsked, 0);
	EXPECT_EQ(run.WaitingReason(), "none");
	EXPECT_EQ(run.Mode(), AgentTaskMode::Auto);
}

TEST_F(AgentAutoModeTest, AStepByStepJobCountsEveryConfirmCardItShowed)
{
	AgentJobRun run(TaskSetup("step-1", 3, AgentTaskMode::Step));
	run.Advance();
	EXPECT_EQ(run.WaitingReason(), "step_confirm");
	ASSERT_TRUE(run.Continue());
	run.Advance();
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done");
	EXPECT_EQ(run.ConfirmsAsked(), 2) << "after step 1 and step 2, none after the last";
	EXPECT_EQ(AgentJobLoadAll(data).front().confirmsAsked, 2) << "and the file says so";
}

TEST_F(AgentAutoModeTest, AutoEndsDoneEvenWhenAStepByStepJobWouldWaitAfterItsLastStep)
{
	AgentJobRun run(TaskSetup("auto-2", 2, AgentTaskMode::Auto, 0, 0, true));
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done") << "the review of the commits is at the end, not a confirm card";
	AgentJobRun step(TaskSetup("step-2", 2, AgentTaskMode::Step, 0, 0, true));
	step.Advance();
	ASSERT_TRUE(step.Continue());
	step.Advance();
	EXPECT_EQ(step.Meta().status, "Waiting for you") << "the named stub job of step mode still waits after its last step";
}

TEST_F(AgentAutoModeTest, AutoSpendsTheSameBudgetAndWritesTheSameJournalAsStepByStep)
{
	AgentJobRun autoRun(TaskSetup("auto-3", 3, AgentTaskMode::Auto));
	autoRun.Advance();
	AgentJobRun stepRun(TaskSetup("step-3", 3, AgentTaskMode::Step));
	for (int round = 0; round < 3; ++round)
	{
		stepRun.Advance();
		if (stepRun.Meta().status == "Waiting for you")
			ASSERT_TRUE(stepRun.Continue());
	}
	EXPECT_EQ(stepRun.Meta().status, "Done");
	EXPECT_EQ(autoRun.Meta().budget.stepsUsed, stepRun.Meta().budget.stepsUsed);
	EXPECT_EQ(autoRun.Meta().budget.tokensUsed, stepRun.Meta().budget.tokensUsed);
	const std::vector<AgentJobEntry> left = autoRun.Journal();
	const std::vector<AgentJobEntry> right = stepRun.Journal();
	ASSERT_EQ(left.size(), right.size());
	for (std::size_t index = 0; index < left.size(); ++index)
	{
		EXPECT_EQ(left[index].step, right[index].step);
		EXPECT_EQ(left[index].tool, right[index].tool);
		EXPECT_EQ(left[index].state, right[index].state);
	}
}

TEST_F(AgentAutoModeTest, AnAutoJobStopsOnTheStepBudgetAndAsksForNothingByItself)
{
	AgentJobRunSetup setup = TaskSetup("auto-4", 5, AgentTaskMode::Auto);
	setup.meta.budget.stepsLimit = 2;
	AgentJobRun run(setup);
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Budget reached: steps");
	EXPECT_EQ(made, (std::vector<int>{ 0, 1 })) << "the commits so far stay";
	EXPECT_EQ(run.WaitingReason(), "budget");
	EXPECT_EQ(run.ConfirmsAsked(), 0);
}

TEST_F(AgentAutoModeTest, AFailingCheckEscalatesAfterTheRetriesEvenInAuto)
{
	AgentJobRun run(TaskSetup("auto-5", 3, AgentTaskMode::Auto, 2, 5));
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	EXPECT_EQ(run.WaitingReason(), "escalation");
	EXPECT_TRUE(run.Asking().active);
	EXPECT_EQ(run.Asking().text, "Step 2 failed its check 3 times");
	EXPECT_EQ(made, (std::vector<int>{ 0 })) << "step 1 committed, step 2 did not";
	EXPECT_EQ(run.ConfirmsAsked(), 0);
	EXPECT_EQ(run.Retries(), 2);
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you") << "five failures in a row: it asks again, nothing goes on by itself";
	EXPECT_EQ(run.WaitingReason(), "escalation");
}

TEST_F(AgentAutoModeTest, AnApproveClassToolStillAsksInAutoAndDeclineSendsNothing)
{
	AgentJobRunSetup setup = TaskSetup("auto-6", 2, AgentTaskMode::Auto);
	AgentJobRun* runPointer = nullptr;
	bool agreed = true;
	setup.doStep = [&](int index, std::string&)
	{
		made.push_back(index);
		if (index == 0)
			agreed = runPointer->AwaitApproval("ado.comment", "Post comment to Azure DevOps?", "Post comment");
		return std::string();
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	std::string seen;
	std::thread person = Answer(run, false, seen);
	run.Advance();
	person.join();
	EXPECT_EQ(seen, "approval");
	EXPECT_FALSE(agreed) << "declined: nothing is sent";
	EXPECT_EQ(run.Meta().status, "Done");
	EXPECT_EQ(made.size(), 2u);
	EXPECT_EQ(run.ConfirmsAsked(), 0);
}

TEST_F(AgentAutoModeTest, TheFinalMoveOfThePersonsBranchAlwaysAsksInAuto)
{
	AgentJobRunSetup setup = TaskSetup("auto-7", 2, AgentTaskMode::Auto);
	bool moved = false;
	setup.finish = [&moved](AgentJobRun& job)
	{
		const AgentJobRun::ConfirmAnswer answer = job.AwaitConfirm("merge.move", "Move story/1114-mine to 3fa21c9 (fast-forward)", "1 merge commit", "Confirm move", "Not now",
			[&moved] { moved = true; return std::string(); });
		AgentJobFinish done;
		if (answer != AgentJobRun::ConfirmAnswer::Confirmed)
		{
			done.status = "Stopped";
			done.reason = "declined";
		}
		return done;
	};
	AgentJobRun run(std::move(setup));
	std::string seen;
	std::thread person = Answer(run, false, seen);
	run.Advance();
	person.join();
	EXPECT_EQ(made.size(), 2u) << "both steps ran without a confirm";
	EXPECT_EQ(seen, "merge_confirm");
	EXPECT_FALSE(moved) << "Not now moves nothing";
	EXPECT_EQ(run.Meta().status, "Stopped");
	EXPECT_EQ(run.ConfirmsAsked(), 0);
}

TEST_F(AgentAutoModeTest, PauseAfterThisStepTurnsARunningAutoJobIntoAStepJob)
{
	AgentJobRunSetup setup = TaskSetup("auto-8", 3, AgentTaskMode::Auto);
	AgentJobRun* runPointer = nullptr;
	bool requested = false;
	setup.doStep = [&](int index, std::string&)
	{
		made.push_back(index);
		if (index == 0)
		{
			EXPECT_EQ(runPointer->SetMode(AgentTaskMode::Step), "");
			requested = runPointer->PauseRequested();
		}
		return std::string();
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	run.Advance();
	EXPECT_TRUE(requested);
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	EXPECT_EQ(run.WaitingReason(), "step_confirm");
	EXPECT_EQ(made, (std::vector<int>{ 0 })) << "the step that worked finished, the next did not start";
	EXPECT_EQ(run.ConfirmsAsked(), 1);
	EXPECT_EQ(run.Mode(), AgentTaskMode::Step);
	EXPECT_FALSE(run.PauseRequested()) << "the card is there now";
}

TEST_F(AgentAutoModeTest, StepToAutoIsRefusedWhileAStepWorksAndAllowedOnTheConfirmCard)
{
	AgentJobRunSetup setup = TaskSetup("step-4", 3, AgentTaskMode::Step);
	AgentJobRun* runPointer = nullptr;
	std::string refusal;
	setup.doStep = [&](int index, std::string&)
	{
		made.push_back(index);
		if (index == 0)
			refusal = runPointer->SetMode(AgentTaskMode::Auto);
		return std::string();
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	run.Advance();
	EXPECT_FALSE(refusal.empty()) << "between steps only";
	EXPECT_EQ(run.Mode(), AgentTaskMode::Step);
	ASSERT_EQ(run.Meta().status, "Waiting for you");
	EXPECT_EQ(run.SetMode(AgentTaskMode::Auto), "");
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done") << "no more confirm cards after the switch";
	EXPECT_EQ(made, (std::vector<int>{ 0, 1, 2 }));
	EXPECT_EQ(run.ConfirmsAsked(), 1);
	EXPECT_EQ(run.Mode(), AgentTaskMode::Auto);
	EXPECT_EQ(AgentJobLoadAll(data).front().mode, "auto") << "the switch is saved with the job";
}

TEST_F(AgentAutoModeTest, AContinueClickMadeInAutoIsNotKeptForALaterPause)
{
	AgentJobRunSetup setup = TaskSetup("auto-9", 3, AgentTaskMode::Auto);
	AgentJobRun* runPointer = nullptr;
	setup.doStep = [&](int index, std::string&)
	{
		made.push_back(index);
		if (index == 0)
		{
			EXPECT_FALSE(runPointer->Continue()) << "nothing to confirm in auto";
			EXPECT_EQ(runPointer->SetMode(AgentTaskMode::Step), "");
		}
		return std::string();
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you") << "the old click must not answer the new pause";
	EXPECT_EQ(made.size(), 1u);
}

TEST_F(AgentAutoModeTest, ReviewJobsAndFinishedJobsRefuseAModeSwitch)
{
	AgentJobRunSetup reviewSetup;
	reviewSetup.meta.id = "review-1";
	reviewSetup.meta.title = "review-1";
	reviewSetup.meta.kind = "review";
	reviewSetup.meta.budget = AgentJobBudget::ForKind("review");
	reviewSetup.dataFolder = data;
	reviewSetup.script = AgentJobStubReview(0);
	AgentJobRun review(reviewSetup);
	EXPECT_FALSE(review.SetMode(AgentTaskMode::Auto).empty());

	AgentJobRun done(TaskSetup("auto-10", 1, AgentTaskMode::Auto));
	done.Advance();
	ASSERT_EQ(done.Meta().status, "Done");
	EXPECT_FALSE(done.SetMode(AgentTaskMode::Step).empty());
	EXPECT_EQ(done.Mode(), AgentTaskMode::Auto);
}

TEST_F(AgentAutoModeTest, AcceptAllAcceptsTheUndecidedCommitsAndLeavesTheOthersAlone)
{
	AgentJobRecord record;
	record.status = "Done";
	record.commits = { Commit("c1", AgentReview::Unreviewed), Commit("c2", AgentReview::Skipped), Commit("c3", AgentReview::Unreviewed),
		Commit("c4", AgentReview::Edited), Commit("c5", AgentReview::Unreviewed, "failed") };
	EXPECT_EQ(record.Waiting(), 3);
	EXPECT_EQ(AgentAcceptAllCount(record), 2) << "a commit whose tests failed keeps its own Accept anyway";
	EXPECT_EQ(AgentAcceptAll(record), 2);
	EXPECT_EQ(record.commits[0].review, AgentReview::Accepted);
	EXPECT_EQ(record.commits[1].review, AgentReview::Skipped);
	EXPECT_EQ(record.commits[2].review, AgentReview::Accepted);
	EXPECT_EQ(record.commits[3].review, AgentReview::Edited);
	EXPECT_EQ(record.commits[4].review, AgentReview::Unreviewed);
	EXPECT_EQ(record.Waiting(), 1);
	EXPECT_EQ(AgentAcceptAll(record), 0) << "a second click changes nothing";
}

TEST_F(AgentAutoModeTest, TheWaitingReasonNamesWhyAJobNeedsThePerson)
{
	AgentJobMeta waiting;
	waiting.status = "Waiting for you";
	EXPECT_EQ(AgentWaitingReason(waiting, false, false, false), "step_confirm");
	EXPECT_EQ(AgentWaitingReason(waiting, true, false, false), "escalation");
	EXPECT_EQ(AgentWaitingReason(waiting, false, true, false), "approval");
	EXPECT_EQ(AgentWaitingReason(waiting, false, true, true), "merge_confirm");
	AgentJobMeta running;
	running.status = "Running";
	EXPECT_EQ(AgentWaitingReason(running, false, false, false), "none");
	AgentJobMeta budget;
	budget.status = "Stopped";
	budget.endReason = "Budget reached: tokens";
	EXPECT_EQ(AgentWaitingReason(budget, false, false, false), "budget");
	AgentJobMeta stopped;
	stopped.status = "Stopped";
	stopped.endReason = "Stopped by you";
	EXPECT_EQ(AgentWaitingReason(stopped, false, false, false), "none");
}

TEST_F(AgentAutoModeTest, AnAutoJobThatWasRunningWhenTheAppClosedStaysAutoAfterTheRestart)
{
	AgentJobRunSetup setup = TaskSetup("auto-11", 3, AgentTaskMode::Auto, 2, 5);
	{
		AgentJobRun run(setup);
		run.Advance();
		ASSERT_EQ(run.Meta().status, "Waiting for you");
		run.Abort();
	}
	const std::vector<std::string> rewritten = AgentJobsMarkStopped(data);
	ASSERT_EQ(rewritten.size(), 1u);
	const std::vector<AgentJobMeta> all = AgentJobLoadAll(data);
	ASSERT_EQ(all.size(), 1u);
	EXPECT_EQ(all.front().status, "Stopped");
	EXPECT_EQ(all.front().endReason, "Stopped (app closed)");
	EXPECT_EQ(all.front().mode, "auto");
}

TEST(AgentAutoModePreset, TaskAutoSitsNextToTaskStepByStepAndBothLintClean)
{
	ASSERT_FALSE(SourcePresetFolder().empty());
	static const FlowRegistry registry = []
	{
		FlowRegistry made;
		RegisterAgentNodes(made);
		return made;
	}();
	const FlowPresetLibrary library(registry, { SourcePresetFolder() }, std::filesystem::temp_directory_path() / "rs_automode_feedback.json");
	std::vector<std::string> agentNames;
	for (const PresetEntry& entry : library.List())
		if (entry.section == "Agent")
			agentNames.push_back(entry.name);
	const auto step = std::find(agentNames.begin(), agentNames.end(), "Task (step by step)");
	const auto autoMode = std::find(agentNames.begin(), agentNames.end(), "Task (auto)");
	ASSERT_NE(step, agentNames.end());
	ASSERT_NE(autoMode, agentNames.end());
	EXPECT_EQ(std::abs(autoMode - step), 1) << "next to each other in the Agent section";

	LintOptions options;
	options.loadFlow = [&library](const std::string& name) -> std::unique_ptr<FlowGraph>
	{
		for (const PresetEntry& entry : library.List())
			if (entry.name == name)
				return library.Load(entry.id);
		return nullptr;
	};
	for (const char* id : { "agent-task-step", "agent-task-auto" })
	{
		const std::unique_ptr<FlowGraph> flow = library.Load(id);
		ASSERT_TRUE(flow) << id;
		const LintReport report = LintFlow(*flow, {}, options);
		EXPECT_TRUE(report.Clean()) << id << ": " << report.Text();
		std::string mode = "(no loop node)";
		for (const std::unique_ptr<FlowNode>& node : flow->Nodes())
			if (node->Type() == "NodeAgentLoop")
				mode = node->Property("mode")->value;
		EXPECT_EQ(mode, std::string(id) == "agent-task-auto" ? "auto" : "step") << id;
	}
}
