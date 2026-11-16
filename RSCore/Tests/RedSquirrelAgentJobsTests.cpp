#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentJobs.h"

using namespace redsquirrel;

namespace
{
	class AgentJobsTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			data = std::filesystem::temp_directory_path() / ("redsquirrel_agentjobs_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(data);
			std::filesystem::create_directories(data);
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(data, error);
		}

		AgentJobRunSetup Setup(const std::string& kind, const std::string& id, AgentJobScript script)
		{
			AgentJobRunSetup setup;
			setup.meta.id = id;
			setup.meta.title = id;
			setup.meta.kind = kind;
			setup.meta.preset = (kind == "task" ? "agent-task-step" : "agent-review-pr");
			setup.meta.packetId = "0123456789ab";
			setup.meta.repo = "repo-aabbccdd";
			setup.meta.budget = AgentJobBudget::ForKind(kind);
			setup.dataFolder = data;
			setup.script = std::move(script);
			setup.script.stepMillis = 0;
			return setup;
		}

		// A Task whose steps "commit" into a list.
		AgentJobRunSetup TaskSetup(const std::string& id, int commits, int failStep = 0, int failTimes = 0, bool pauseAfterLast = false)
		{
			AgentJobRunSetup setup = Setup("task", id, AgentJobStubTask(commits, failStep, failTimes, 0, pauseAfterLast));
			setup.doStep = [this](int index, std::string& summary)
			{
				made.push_back(index);
				summary = "feat(stub): change " + std::to_string(index + 1);
				return std::string();
			};
			return setup;
		}

		std::string Slurp(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::filesystem::path data;
		std::vector<int> made;   // the steps whose commit was made
	};
}

TEST_F(AgentJobsTest, AReviewRunsToDoneWithFourJournalStepsAndTwoFindings)
{
	AgentJobRun run(Setup("review", "review-1", AgentJobStubReview(0)));
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_EQ(meta.endReason, "");
	EXPECT_FALSE(meta.ended.empty());
	EXPECT_EQ(meta.budget.stepsUsed, 4);
	EXPECT_EQ(meta.budget.stepsLimit, 8);
	EXPECT_EQ(meta.budget.minutesLimit, 10);
	EXPECT_EQ(run.Findings().size(), 2u);
	const std::vector<AgentJobEntry> journal = run.Journal();
	ASSERT_EQ(journal.size(), 4u);
	const char* const tools[] = { "packet_get", "rule_check", "symbol_find", "findings_collect" };
	for (std::size_t index = 0; index < journal.size(); ++index)
	{
		EXPECT_EQ(journal[index].n, static_cast<int>(index) + 1) << "in order, from 1";
		EXPECT_EQ(journal[index].tool, tools[index]);
		EXPECT_FALSE(journal[index].time.empty());
		EXPECT_FALSE(journal[index].step.empty());
		EXPECT_FALSE(journal[index].inputs.empty());
		EXPECT_FALSE(journal[index].result.empty());
		EXPECT_FALSE(journal[index].model.empty());
		EXPECT_GE(journal[index].durationMs, 0);
		EXPECT_EQ(journal[index].state, "done");
	}
	EXPECT_EQ(journal[1].model, "stub");
	EXPECT_EQ(journal[1].tokens, StubAgentModel::kWorkTokens + StubAgentModel::kCheckTokens);
}

TEST_F(AgentJobsTest, TheJournalIsOnDiskAfterEveryEntry)
{
	AgentJobRun run(Setup("review", "review-2", AgentJobStubReview(0)));
	run.Advance();
	EXPECT_EQ(run.SavedEntries(), 4);
	EXPECT_EQ(AgentJobLoadJournal(data, "review-2").size(), 4u);
	EXPECT_EQ(AgentJobLoadFindings(data, "review-2").size(), 2u);
	const std::vector<AgentJobMeta> all = AgentJobLoadAll(data);
	ASSERT_EQ(all.size(), 1u);
	EXPECT_EQ(all.front().status, "Done");
	EXPECT_TRUE(std::filesystem::exists(AgentJobFolder(data, "review-2") / "journal.json"));
}

TEST_F(AgentJobsTest, ASaveOnlyAtEndJobWritesNothingWhileItRunsAndEverythingWhenItIsOver)
{
	AgentJobRunSetup setup = Setup("review", "review-late", AgentJobStubReview(0));
	setup.saveOnlyAtEnd = true;
	bool anyFileWhileRunning = false;
	setup.collect = [&](std::vector<AgentJobFinding>& findings, std::string& note)
	{
		anyFileWhileRunning = std::filesystem::exists(AgentJobFolder(data, "review-late") / "job.json");
		findings.push_back({ "x", "a.cpp", 1, "warning", "t" });
		note = "one";
		return std::string("1 finding");
	};
	AgentJobRun run(setup);
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done");
	EXPECT_FALSE(anyFileWhileRunning);
	EXPECT_TRUE(std::filesystem::exists(AgentJobFolder(data, "review-late") / "job.json"));
	EXPECT_EQ(AgentJobLoadJournal(data, "review-late").size(), run.Journal().size());
	EXPECT_EQ(AgentJobLoadFindings(data, "review-late").size(), 1u);
}

TEST_F(AgentJobsTest, TheStepBudgetStopsAReviewAndKeepsTheFindingsSoFar)
{
	AgentJobRunSetup setup = Setup("review", "review-steps", AgentJobStubReview(0));
	setup.meta.budget.stepsLimit = 2;
	AgentJobRun run(setup);
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Budget reached: steps");
	EXPECT_EQ(meta.StopReason(), "steps");
	EXPECT_EQ(meta.budget.stepsUsed, 2);
	EXPECT_EQ(run.Findings().size(), 1u) << "the finding of step 2 stays";
	EXPECT_EQ(run.Journal().size(), 2u);
	EXPECT_EQ(AgentJobLoadFindings(data, "review-steps").size(), 1u) << "also on disk";
}

TEST_F(AgentJobsTest, TheTokenBudgetStopsAJobAndKeepsItsPartialResults)
{
	AgentJobRunSetup setup = Setup("review", "review-tokens", AgentJobStubReview(0));
	setup.meta.budget.tokensLimit = 200;   // the plan (40) and one step (150) leave 10 of 200
	AgentJobRun run(setup);
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Budget reached: tokens");
	EXPECT_EQ(meta.StopReason(), "tokens");
	EXPECT_GE(meta.budget.tokensUsed, 200);
	EXPECT_LT(run.Journal().size(), 4u);
	EXPECT_FALSE(run.Journal().empty());
}

TEST_F(AgentJobsTest, TheMinutesBudgetCountsWorkingTimeNotWaitingForThePerson)
{
	double seconds = 0.0;
	AgentJobRunSetup setup = TaskSetup("task-minutes", 5);
	setup.meta.budget.minutesLimit = 1;
	setup.clock = [&seconds] { return seconds; };
	setup.doStep = [this, &seconds](int index, std::string& summary)
	{
		made.push_back(index);
		seconds += 30.0;   // every commit takes 30 s of work
		summary = "commit";
		return std::string();
	};
	AgentJobRun run(setup);
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	seconds += 3600.0;   // an hour at the confirm card is not working time
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you") << "after 60 s of work the minute is used up, but that is checked before the next step";
	EXPECT_NEAR(run.Meta().budget.minutesUsed, 1.0, 0.01);
	ASSERT_TRUE(run.Continue());
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Budget reached: minutes");
	EXPECT_EQ(meta.StopReason(), "minutes");
	EXPECT_EQ(made.size(), 2u) << "the commits made so far stay";
}

TEST_F(AgentJobsTest, TheStepBudgetOfATaskKeepsItsCommits)
{
	AgentJobRunSetup setup = TaskSetup("task-steps", 5);
	setup.meta.budget.stepsLimit = 2;
	AgentJobRun run(setup);
	run.Advance();
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	ASSERT_TRUE(run.Continue());
	run.Advance();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Budget reached: steps");
	EXPECT_EQ(meta.budget.stepsUsed, 2);
	EXPECT_EQ(made, (std::vector<int>{ 0, 1 }));
}

TEST_F(AgentJobsTest, ATaskPausesAfterEachStepAndTheLastOnlyWhenAsked)
{
	AgentJobRun plain(TaskSetup("task-plain", 2));
	plain.Advance();
	EXPECT_EQ(plain.Meta().status, "Waiting for you");
	ASSERT_TRUE(plain.Continue());
	plain.Advance();
	EXPECT_EQ(plain.Meta().status, "Done") << "no pause after the last step";
	EXPECT_EQ(made.size(), 2u);

	AgentJobRun paused(TaskSetup("task-paused", 2, 0, 0, true));
	paused.Advance();
	ASSERT_TRUE(paused.Continue());
	paused.Advance();
	EXPECT_EQ(paused.Meta().status, "Waiting for you") << "the last step waits for the person too";
	ASSERT_TRUE(paused.Continue());
	paused.Advance();
	EXPECT_EQ(paused.Meta().status, "Done");
	EXPECT_EQ(paused.Meta().budget.stepsUsed, 2);
}

TEST_F(AgentJobsTest, TheConfirmCardFollowsTheJobStateInAToolsJobToo)
{
	// A tools job (Fix this) pauses after step 1: the card must say "done" with Continue, never "running", from the job's state alone.
	AgentJobRunSetup setup = TaskSetup("task-tools-phase", 2);
	setup.script.toolsJob = true;
	setup.script.pauseAfterStep = true;
	std::vector<AgentConfirmPhase> seen;
	AgentJobRun* runPointer = nullptr;
	const auto commit = setup.doStep;
	setup.doStep = [&](int index, std::string& summary)
	{
		seen.push_back(AgentConfirmCardPhase(runPointer->Meta(), false));   // while the step works
		return commit(index, summary);
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	EXPECT_EQ(AgentConfirmCardPhase(run.Meta(), false), AgentConfirmPhase::Running) << "about to start: a step is about to run";
	run.Advance();
	ASSERT_EQ(run.Meta().status, "Waiting for you");
	EXPECT_EQ(AgentConfirmCardPhase(run.Meta(), false), AgentConfirmPhase::Paused) << "paused after step 1: Step 1 of 2 done, Continue, Stop here";
	EXPECT_EQ(AgentConfirmCardPhase(run.Meta(), true), AgentConfirmPhase::None) << "the job asks something else: its own card";
	ASSERT_TRUE(run.Continue());
	EXPECT_EQ(AgentConfirmCardPhase(run.Meta(), false), AgentConfirmPhase::Running) << "Continue: step 2 runs";
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done") << "the last step ends the job without a pause";
	EXPECT_EQ(AgentConfirmCardPhase(run.Meta(), false), AgentConfirmPhase::None);
	ASSERT_EQ(seen.size(), 2u);
	EXPECT_EQ(seen[0], AgentConfirmPhase::Running);
	EXPECT_EQ(seen[1], AgentConfirmPhase::Running);
	EXPECT_EQ(made.size(), 2u);
}

TEST_F(AgentJobsTest, AContinueDuringAStepIsKeptAndAnswersTheNextPause)
{
	// The click lands while step 1 still works (the card was one step behind): it must not be lost.
	AgentJobRun* runPointer = nullptr;
	bool clicked = false;
	AgentJobRunSetup setup = TaskSetup("task-queued", 3, 0, 0, true);
	const auto commit = setup.doStep;
	setup.doStep = [&](int index, std::string& summary)
	{
		if (index == 0 && !clicked)
		{
			clicked = true;
			EXPECT_FALSE(runPointer->Continue()) << "kept, nothing to submit";
		}
		return commit(index, summary);
	};
	AgentJobRun run(std::move(setup));
	runPointer = &run;
	run.Advance();
	EXPECT_EQ(made.size(), 2u) << "the kept Continue let step 2 run";
	EXPECT_EQ(run.Meta().status, "Waiting for you") << "and step 2 waits for its own Continue";
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(made.size(), 3u);
	ASSERT_TRUE(run.Continue());
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done");
}

TEST_F(AgentJobsTest, AContinueWhileNothingWorksOrAfterTheEndIsRefused)
{
	AgentJobRun run(TaskSetup("task-late", 1, 0, 0, true));
	run.Advance();
	ASSERT_TRUE(run.Continue());
	EXPECT_FALSE(run.Continue()) << "Running again, but no step works yet: kept, not a second submit";
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Done");
	EXPECT_FALSE(run.Continue());
}

TEST_F(AgentJobsTest, AFailedCheckRetriesThenEscalatesAndContinueTriesOnce)
{
	AgentJobRunSetup setup = TaskSetup("task-escalate", 3, 1, 2);
	setup.maxRetries = 1;
	AgentJobRun run(setup);
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	const AgentJobRun::Escalation asking = run.Asking();
	EXPECT_TRUE(asking.active);
	EXPECT_EQ(asking.text, "Step 1 failed its check twice");
	EXPECT_NE(asking.note.find("on purpose"), std::string::npos);
	EXPECT_EQ(run.Retries(), 1);
	const std::vector<AgentJobEntry> journal = run.Journal();
	ASSERT_EQ(journal.size(), 3u) << "Build packet, the retried try, the escalated try";
	EXPECT_EQ(journal[0].tool, "packet_get");
	EXPECT_EQ(journal[1].state, "retried");
	EXPECT_EQ(journal[2].state, "escalated");
	EXPECT_TRUE(made.empty()) << "nothing was committed";
	EXPECT_EQ(run.Meta().budget.stepsUsed, 0);

	ASSERT_TRUE(run.Continue());
	EXPECT_FALSE(run.Asking().active);
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Waiting for you");
	EXPECT_FALSE(run.Asking().active) << "this is the confirm card now";
	EXPECT_EQ(made.size(), 1u);
	ASSERT_EQ(run.Journal().size(), 4u);
	EXPECT_EQ(run.Journal().back().state, "done");
	EXPECT_EQ(run.Journal().back().tool, "commit");
	EXPECT_EQ(run.Meta().budget.stepsUsed, 1);
}

TEST_F(AgentJobsTest, MoreRetriesPassWithoutAskingAndEveryRetryIsAJournalEntry)
{
	AgentJobRunSetup setup = TaskSetup("task-retries", 2, 1, 2);
	setup.maxRetries = 2;
	AgentJobRun run(setup);
	run.Advance();
	EXPECT_FALSE(run.Asking().active);
	EXPECT_EQ(run.Retries(), 2);
	EXPECT_EQ(run.Journal().size(), 4u);
	EXPECT_EQ(run.Meta().status, "Waiting for you") << "the confirm card of step 1";
}

TEST_F(AgentJobsTest, StopEndsAWaitingJobAsStoppedByYouAndKeepsItsCommits)
{
	std::string ended;
	AgentJobRunSetup setup = TaskSetup("task-stop", 3);
	setup.onEnd = [&ended](const AgentJobMeta& meta) { ended += meta.status + "|" + meta.endReason + ";"; };
	AgentJobRun run(setup);
	run.Advance();
	run.Stop();
	const AgentJobMeta meta = run.Meta();
	EXPECT_EQ(meta.status, "Stopped");
	EXPECT_EQ(meta.endReason, "Stopped by you");
	EXPECT_EQ(meta.StopReason(), "none");
	EXPECT_EQ(made.size(), 1u);
	EXPECT_EQ(ended, "Stopped|Stopped by you;") << "reported once";
	run.Stop();
	EXPECT_FALSE(run.Continue());
	run.Advance();
	EXPECT_EQ(ended, "Stopped|Stopped by you;");
	EXPECT_EQ(AgentJobLoadAll(data).front().endReason, "Stopped by you");
}

TEST_F(AgentJobsTest, StopOnAnEscalationCardAndStopWhileWorking)
{
	AgentJobRunSetup escalated = TaskSetup("task-stop-card", 3, 1, 5);
	escalated.maxRetries = 1;
	AgentJobRun first(escalated);
	first.Advance();
	ASSERT_TRUE(first.Asking().active);
	first.Stop();
	EXPECT_EQ(first.Meta().status, "Stopped");
	EXPECT_FALSE(first.Asking().active);

	AgentJobRun* running = nullptr;
	AgentJobRunSetup working = TaskSetup("task-stop-working", 3);
	working.doStep = [this, &running](int index, std::string& summary)
	{
		made.push_back(index);
		summary = "commit";
		running->Stop();   // the person clicks Stop job while the step is being made
		return std::string();
	};
	AgentJobRun second(working);
	running = &second;
	made.clear();
	second.Advance();
	EXPECT_EQ(second.Meta().status, "Stopped");
	EXPECT_EQ(second.Meta().endReason, "Stopped by you");
	EXPECT_EQ(made.size(), 1u) << "the step in hand is finished, no further one starts";
}

TEST_F(AgentJobsTest, AFailedCommitFailsTheJobWithTheReason)
{
	AgentJobRunSetup setup = TaskSetup("task-fails", 3);
	setup.doStep = [](int, std::string&) { return std::string("the worktree could not be made"); };
	AgentJobRun run(setup);
	run.Advance();
	EXPECT_EQ(run.Meta().status, "Failed");
	EXPECT_EQ(run.Meta().endReason, "the worktree could not be made");
}

TEST_F(AgentJobsTest, OnlyOneTaskJobPerRepoAtATimeAndReviewsAreNeverRefused)
{
	AgentJobMeta running;
	running.id = "taska-111111";
	running.title = "taskA";
	running.kind = "task";
	running.repo = "repo-1";
	running.status = "Running";
	AgentJobMeta waiting = running;
	waiting.id = "taskw-222222";
	waiting.title = "taskW";
	waiting.status = "Waiting for you";
	AgentJobMeta done = running;
	done.id = "taskd-333333";
	done.status = "Done";
	const std::vector<AgentJobMeta> jobs = { running };
	EXPECT_EQ(AgentJobRefusal(jobs, "task", "repo-1"), "A Task job is already running on this repo (taskA). Finish or stop it first.");
	EXPECT_EQ(AgentJobRefusal({ waiting }, "task", "repo-1"), "A Task job is already running on this repo (taskW). Finish or stop it first.") << "waiting for the person counts as running";
	EXPECT_EQ(AgentJobRefusal(jobs, "task", "repo-2"), "") << "another repository";
	EXPECT_EQ(AgentJobRefusal(jobs, "review", "repo-1"), "") << "reviews have no worktree";
	EXPECT_EQ(AgentJobRefusal({ done }, "task", "repo-1"), "") << "a job that is over does not block";
	AgentJobMeta review = running;
	review.kind = "review";
	EXPECT_EQ(AgentJobRefusal({ review }, "task", "repo-1"), "") << "a running Review does not block a Task";
}

TEST_F(AgentJobsTest, TheStoreRoundTripsAndOrdersOldestFirst)
{
	AgentJobMeta later;
	later.id = "later-bbbbbb";
	later.title = "Later \xC3\xA4";
	later.kind = "review";
	later.status = "Done";
	later.started = "2026-11-10T10:00:00.000000+00:00";
	later.ended = "2026-11-10T10:01:00.000000+00:00";
	later.budget.stepsUsed = 4;
	later.budget.minutesUsed = 1.5;
	later.budget.tokensUsed = 490;
	later.repo = "repo-1";
	AgentJobMeta earlier = later;
	earlier.id = "earlier-aaaaaa";
	earlier.kind = "task";
	earlier.branch = "agent/earlier-aaaaaa";
	earlier.started = "2026-11-09T10:00:00.000000+00:00";
	std::string error;
	ASSERT_TRUE(AgentJobSaveMeta(data, later, error)) << error;
	ASSERT_TRUE(AgentJobSaveMeta(data, earlier, error)) << error;
	AgentJobEntry entry;
	entry.n = 1;
	entry.time = later.started;
	entry.step = "Read";
	entry.tool = "packet_get";
	entry.inputs = "in";
	entry.result = "out";
	entry.model = "stub";
	entry.tokens = 12;
	entry.durationMs = 34;
	entry.state = "retried";
	ASSERT_TRUE(AgentJobSaveJournal(data, later.id, { entry }, error)) << error;
	ASSERT_TRUE(AgentJobSaveFindings(data, later.id, { { "rule_check", "src/A.cpp", 7, "warning", "text" } }, error)) << error;

	const std::vector<AgentJobMeta> loaded = AgentJobLoadAll(data);
	ASSERT_EQ(loaded.size(), 2u);
	EXPECT_EQ(loaded[0].id, "earlier-aaaaaa");
	EXPECT_EQ(loaded[1].id, "later-bbbbbb");
	EXPECT_EQ(AgentJobMetaToJson(loaded[1]), AgentJobMetaToJson(later));
	EXPECT_EQ(AgentJobMetaToJson(loaded[0]), AgentJobMetaToJson(earlier));
	EXPECT_EQ(loaded[1].title, later.title);
	EXPECT_EQ(loaded[0].branch, "agent/earlier-aaaaaa");
	const std::vector<AgentJobEntry> journal = AgentJobLoadJournal(data, later.id);
	ASSERT_EQ(journal.size(), 1u);
	EXPECT_EQ(AgentJobEntryToJson(journal[0]), AgentJobEntryToJson(entry));
	const std::vector<AgentJobFinding> findings = AgentJobLoadFindings(data, later.id);
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].path, "src/A.cpp");
	EXPECT_EQ(findings[0].line, 7);
	EXPECT_TRUE(AgentJobLoadJournal(data, "nothing-000000").empty());
	EXPECT_EQ(AgentJobFolder(data, later.id).parent_path(), AgentJobsFolder(data));
}

TEST_F(AgentJobsTest, ARecordCutShortOrUnreadableIsSkipped)
{
	AgentJobMeta good;
	good.id = "good-111111";
	good.status = "Done";
	good.started = "2026-11-10T10:00:00.000000+00:00";
	std::string error;
	ASSERT_TRUE(AgentJobSaveMeta(data, good, error));
	std::filesystem::create_directories(AgentJobFolder(data, "broken-222222"));
	std::ofstream(AgentJobFolder(data, "broken-222222") / "job.json") << "{ \"id\": \"broken-2";
	std::filesystem::create_directories(AgentJobFolder(data, "empty-333333"));
	const std::vector<AgentJobMeta> loaded = AgentJobLoadAll(data);
	ASSERT_EQ(loaded.size(), 1u);
	EXPECT_EQ(loaded.front().id, "good-111111");
}

TEST_F(AgentJobsTest, AfterARestartRunningAndWaitingJobsReadStoppedAppClosedAndNothingElseChanges)
{
	AgentJobRun waiting(TaskSetup("task-waiting", 3));
	waiting.Advance();
	ASSERT_EQ(waiting.Meta().status, "Waiting for you");
	AgentJobRun finished(Setup("review", "review-done", AgentJobStubReview(0)));
	finished.Advance();
	AgentJobMeta running;
	running.id = "task-running-aaaaaa";
	running.title = "running";
	running.status = "Running";
	running.started = "2026-11-10T10:00:00.000000+00:00";
	std::string error;
	ASSERT_TRUE(AgentJobSaveMeta(data, running, error));

	waiting.Abort();   // the old process is gone
	const std::vector<std::string> rewritten = AgentJobsMarkStopped(data);
	EXPECT_EQ(rewritten.size(), 2u);
	std::map<std::string, AgentJobMeta> byId;
	for (const AgentJobMeta& meta : AgentJobLoadAll(data))
		byId[meta.id] = meta;
	ASSERT_EQ(byId.size(), 3u);
	EXPECT_EQ(byId["task-waiting"].status, "Stopped");
	EXPECT_EQ(byId["task-waiting"].endReason, "Stopped (app closed)");
	EXPECT_FALSE(byId["task-waiting"].ended.empty());
	EXPECT_EQ(byId["task-running-aaaaaa"].endReason, "Stopped (app closed)");
	EXPECT_EQ(byId["review-done"].status, "Done");
	EXPECT_EQ(byId["review-done"].endReason, "");
	EXPECT_EQ(AgentJobLoadJournal(data, "task-waiting").size(), 2u) << "the journal stays: Build packet and step 1";
	EXPECT_EQ(AgentJobLoadFindings(data, "review-done").size(), 2u);
	EXPECT_TRUE(AgentJobsMarkStopped(data).empty()) << "nothing left to rewrite";
}

TEST_F(AgentJobsTest, AnAbortedRunNeverWritesAgain)
{
	AgentJobRun run(TaskSetup("task-abort", 3));
	run.Advance();
	const std::string before = Slurp(AgentJobFolder(data, "task-abort") / "job.json");
	run.Abort();
	run.Stop();
	run.Advance();
	EXPECT_EQ(Slurp(AgentJobFolder(data, "task-abort") / "job.json"), before);
	EXPECT_EQ(run.Meta().status, "Waiting for you");
}

TEST_F(AgentJobsTest, JournalTextIsClippedAndSecretsAreCut)
{
	const std::string clipped = AgentJobClip(std::string(500, 'a'));
	EXPECT_EQ(clipped.size(), 200u);
	std::string text(199, 'b');
	text += "\xC3\xA4";   // a two-byte letter that would be cut in half
	EXPECT_EQ(AgentJobClip(text).size(), 199u);
	const std::string secret = AgentJobClip("token=ghp_abcdefghijklmnopqrstuvwxyz0123456789ABCD end");
	EXPECT_EQ(secret.find("ghp_abcdefghijklmnopqrstuvwxyz0123456789ABCD"), std::string::npos);
}
