#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelFixtureCache.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	// A real temporary repository on branch "main" with one commit, and a data folder next to it (never inside it).
	class AgentBranchTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_agentbranch_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			repo = folder / "repo";
			data = folder / "data";
			testing_support::FixtureCopy("agentbranch-start", [this](const std::filesystem::path& template_)
				{
					const std::filesystem::path templateRepo = template_ / "repo";
					std::filesystem::create_directories(templateRepo);
					std::filesystem::create_directories(template_ / "data");
					Git({ "init", "-q", "-b", "main" }, templateRepo);
					Git({ "config", "user.name", "Test Person" }, templateRepo);
					Git({ "config", "user.email", "person@example.com" }, templateRepo);
					Git({ "config", "core.autocrlf", "false" }, templateRepo);
					std::ofstream(templateRepo / "README.txt", std::ios::binary) << "start\n";
					Git({ "add", "." }, templateRepo);
					Git({ "commit", "-q", "-m", "chore: start" }, templateRepo);
				}, folder);
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		std::string Git(const std::vector<std::string>& arguments, const std::filesystem::path& where = {})
		{
			const AgentGitRun run = AgentGit(where.empty() ? repo : where, arguments);
			EXPECT_TRUE(run.ok) << run.Text();
			return run.output;
		}

		void Write(const std::string& name, const std::string& text)
		{
			std::ofstream(repo / name, std::ios::binary) << text;
		}

		AgentJobRecord NewJob(int steps = 3)
		{
			AgentJobRecord record;
			record.slug = AgentSlug("Fix the empty list");
			record.id = AgentNewId("test");
			record.repoRoot = ToUtf8(repo);
			record.totalSteps = steps;
			return record;
		}

		// Makes the worktree and N commits through the same functions the Task job uses.
		AgentJobRecord JobWithCommits(int commits)
		{
			AgentJobRecord record = NewJob(commits);
			const AgentOutcome made = AgentCreateWorktree(data, record);
			EXPECT_TRUE(made.ok) << made.problem;
			for (const AgentTaskStep& step : AgentStubSteps(commits))
			{
				const AgentOutcome committed = AgentMakeCommit(record, step.commit);
				EXPECT_TRUE(committed.ok) << committed.problem;
			}
			return record;
		}

		std::filesystem::path folder;
		std::filesystem::path repo;
		std::filesystem::path data;
	};
}

TEST(AgentBranchNames, SlugIdAndRepoKey)
{
	EXPECT_EQ(AgentSlug("Fix the empty list!"), "fix-the-empty-list");
	EXPECT_EQ(AgentSlug("  "), "task");
	EXPECT_LE(AgentSlug("a very long task title that goes on and on").size(), 24u);
	EXPECT_NE(AgentSlug("a very long task title that goes on and on").back(), '-');
	const std::string first = AgentNewId("same");
	const std::string second = AgentNewId("same");
	EXPECT_EQ(first.size(), 6u);
	EXPECT_NE(first, second);
	EXPECT_EQ(AgentRepoKey(std::filesystem::temp_directory_path() / "one" / "repo").rfind("repo-", 0), 0u);
	EXPECT_NE(AgentRepoKey(std::filesystem::temp_directory_path() / "one" / "repo"), AgentRepoKey(std::filesystem::temp_directory_path() / "two" / "repo"));
}

TEST_F(AgentBranchTest, WorktreeAndBranchLeaveThePersonsFolderAlone)
{
	const AgentUserState before = AgentReadUserState(repo);
	ASSERT_TRUE(before.Valid());
	EXPECT_EQ(before.branch, "main");

	AgentJobRecord record = JobWithCommits(3);
	ASSERT_EQ(record.commits.size(), 3u);
	EXPECT_EQ(record.branch, "agent/" + record.slug + "-" + record.id);
	EXPECT_EQ(record.baseBranch, "main");
	EXPECT_EQ(record.baseCommit, before.head);

	// The worktree is under the data folder, outside the repository, and the branch holds the three commits.
	EXPECT_TRUE(AgentIsInside(data, FromUtf8(record.worktree)));
	EXPECT_FALSE(AgentIsInside(repo, FromUtf8(record.worktree)));
	EXPECT_TRUE(std::filesystem::exists(FromUtf8(record.worktree) / "src" / "Stub3.cpp"));
	const AgentBranchFacts facts = AgentReadFacts(record);
	EXPECT_TRUE(facts.branchExists);
	EXPECT_TRUE(facts.worktreeExists);
	ASSERT_EQ(facts.commitsBeyondBase, 3);
	EXPECT_EQ(facts.subjects[0], "feat(stub): change 1");
	EXPECT_EQ(facts.subjects[2], "feat(stub): change 3");
	EXPECT_NE(Git({ "log", "-1", "--format=%B", record.branch }).find("Agent-Job: " + record.Name()), std::string::npos);
	EXPECT_EQ(record.commits[1].files.size(), 1u);
	EXPECT_EQ(record.commits[1].added, 5);

	// The person's branch, HEAD, index and working copy are what they were.
	EXPECT_EQ(AgentReadUserState(repo), before);
	EXPECT_FALSE(std::filesystem::exists(repo / "src"));
	EXPECT_EQ(Git({ "log", "--format=%s", "main" }), "chore: start");
}

TEST_F(AgentBranchTest, RefusesAnExistingBranchNameAndReusesNothing)
{
	AgentJobRecord record = NewJob();
	Git({ "branch", "agent/" + record.Name() });
	const std::string tip = Git({ "rev-parse", "agent/" + record.Name() });
	const AgentOutcome made = AgentCreateWorktree(data, record);
	EXPECT_FALSE(made.ok);
	EXPECT_NE(made.problem.find("already exists"), std::string::npos) << made.problem;
	EXPECT_TRUE(record.worktree.empty());
	EXPECT_FALSE(std::filesystem::exists(AgentWorktreePath(data, repo, record.slug, record.id)));
	EXPECT_EQ(Git({ "rev-parse", "agent/" + record.Name() }), tip);   // not moved (no -B)
}

TEST_F(AgentBranchTest, StartFromMakesTheAgentBranchOnTopOfThatBranchAndLeavesTheCheckoutAlone)
{
	Git({ "switch", "-q", "-c", "story/reviewed" });
	std::ofstream(repo / "reviewed.txt", std::ios::binary) << "reviewed\n";
	Git({ "add", "." });
	Git({ "commit", "-q", "-m", "feat: reviewed work" });
	const std::string reviewedTip = Git({ "rev-parse", "story/reviewed" });
	Git({ "switch", "-q", "main" });
	const std::string head = Git({ "rev-parse", "HEAD" });
	AgentJobRecord record = NewJob();
	record.startFrom = "story/reviewed";
	const AgentOutcome made = AgentCreateWorktree(data, record);
	ASSERT_TRUE(made.ok) << made.problem;
	EXPECT_EQ(record.baseCommit, reviewedTip);
	EXPECT_EQ(Git({ "rev-parse", record.branch }), reviewedTip);
	EXPECT_TRUE(std::filesystem::exists(FromUtf8(record.worktree) / "reviewed.txt"));
	EXPECT_EQ(Git({ "rev-parse", "HEAD" }), head);   // the person's checkout is where it was
	EXPECT_EQ(Git({ "symbolic-ref", "--short", "HEAD" }), "main");
	AgentJobRecord missing = NewJob();
	missing.startFrom = "no/such-branch";
	EXPECT_FALSE(AgentCreateWorktree(data, missing).ok);
}

TEST_F(AgentBranchTest, RefusesAWorktreeInsideTheRepositoryFolder)
{
	AgentJobRecord record = NewJob();
	const std::filesystem::path inside = repo / ".agent-data";
	const AgentOutcome made = AgentCreateWorktree(inside, record);
	EXPECT_FALSE(made.ok);
	EXPECT_NE(made.problem.find("inside your repository"), std::string::npos) << made.problem;
	EXPECT_FALSE(std::filesystem::exists(inside));
	EXPECT_EQ(Git({ "branch", "--list", "agent/*" }), "");
	EXPECT_EQ(Git({ "worktree", "list", "--porcelain" }).find(record.slug), std::string::npos);
	// ".." out of and back into the repository is still inside
	AgentJobRecord sneaky = NewJob();
	EXPECT_FALSE(AgentCreateWorktree(data / ".." / "repo" / "sub", sneaky).ok);
}

TEST_F(AgentBranchTest, RefusesAnEmptyRepository)
{
	std::filesystem::create_directories(folder / "empty");
	AgentGit(folder / "empty", { "init", "-q", "-b", "main" });
	AgentJobRecord record = NewJob();
	record.repoRoot = ToUtf8(folder / "empty");
	const AgentOutcome made = AgentCreateWorktree(data, record);
	EXPECT_FALSE(made.ok);
	EXPECT_TRUE(record.worktree.empty());
}

TEST_F(AgentBranchTest, SkipTheMiddleCommitRebuildsTheBranchInTheWorktree)
{
	AgentJobRecord record = JobWithCommits(3);
	const AgentUserState before = AgentReadUserState(repo);
	AgentAccept(record, 0);
	EXPECT_EQ(record.commits[0].review, AgentReview::Accepted);

	AgentRewrite request;
	request.skip.insert(1);
	const AgentRewriteOutcome outcome = AgentRewriteBranch(record, request);
	ASSERT_TRUE(outcome.ok) << outcome.problem;

	const AgentBranchFacts facts = AgentReadFacts(record);
	ASSERT_EQ(facts.commitsBeyondBase, 2);
	EXPECT_EQ(facts.subjects[0], "feat(stub): change 1");
	EXPECT_EQ(facts.subjects[1], "feat(stub): change 3");
	EXPECT_EQ(record.commits[1].review, AgentReview::Skipped);
	EXPECT_EQ(record.commits[2].sha, facts.shas[1]);   // the card follows its commit through the rewrite
	EXPECT_EQ(record.Count(AgentReview::Unreviewed), 1);
	EXPECT_FALSE(std::filesystem::exists(FromUtf8(record.worktree) / "src" / "Stub2.cpp"));
	EXPECT_TRUE(std::filesystem::exists(FromUtf8(record.worktree) / "src" / "Stub3.cpp"));
	EXPECT_EQ(Git({ "branch", "--list", "agent-tmp/*" }), "");   // the temporary branch is gone
	EXPECT_FALSE(Git({ "rev-parse", "--verify", "refs/agent/" + record.Name() + "/undo" }).empty());   // and the old tip is kept
	EXPECT_EQ(AgentReadUserState(repo), before);
}

TEST_F(AgentBranchTest, EditTheMessageKeepsTheBodyAndTheLaterCommits)
{
	AgentJobRecord record = JobWithCommits(3);
	const AgentUserState before = AgentReadUserState(repo);
	AgentRewrite request;
	request.subjects[2] = "feat(stub): change 3 reworded";
	ASSERT_TRUE(AgentRewriteBranch(record, request).ok);
	AgentBranchFacts facts = AgentReadFacts(record);
	ASSERT_EQ(facts.commitsBeyondBase, 3);
	EXPECT_EQ(facts.subjects[2], "feat(stub): change 3 reworded");
	EXPECT_EQ(record.commits[2].review, AgentReview::Edited);
	const std::string message = Git({ "log", "-1", "--format=%B", record.branch });
	EXPECT_NE(message.find("Why: scripted step 3"), std::string::npos);
	EXPECT_NE(message.find("Agent-Job: " + record.Name()), std::string::npos);

	// A message in the middle: the commits after it follow.
	AgentRewrite middle;
	middle.subjects[0] = "feat(stub): change 1 first";
	ASSERT_TRUE(AgentRewriteBranch(record, middle).ok);
	facts = AgentReadFacts(record);
	ASSERT_EQ(facts.commitsBeyondBase, 3);
	EXPECT_EQ(facts.subjects[0], "feat(stub): change 1 first");
	EXPECT_EQ(facts.subjects[1], "feat(stub): change 2");
	EXPECT_EQ(facts.subjects[2], "feat(stub): change 3 reworded");
	EXPECT_EQ(AgentReadUserState(repo), before);

	AgentRewrite empty;
	empty.subjects[1] = "   ";
	EXPECT_FALSE(AgentRewriteBranch(record, empty).ok);
}

TEST_F(AgentBranchTest, ASkipThatConflictsLeavesTheBranchExactlyAsItWas)
{
	// Commit 3 changes the line commit 2 wrote: skipping 2 cannot be applied without help.
	AgentJobRecord record = NewJob(3);
	ASSERT_TRUE(AgentCreateWorktree(data, record).ok);
	AgentCommitSpec one{ "feat: one", "why one", "", "T: 1 passed", "passed", { { "list.txt", "a\n" } } };
	AgentCommitSpec two{ "feat: two", "why two", "", "T: 1 passed", "passed", { { "list.txt", "b\n" } } };
	AgentCommitSpec three{ "feat: three", "why three", "", "T: 1 passed", "passed", { { "list.txt", "c\n" } } };
	ASSERT_TRUE(AgentMakeCommit(record, one).ok);
	ASSERT_TRUE(AgentMakeCommit(record, two).ok);
	ASSERT_TRUE(AgentMakeCommit(record, three).ok);
	const AgentUserState before = AgentReadUserState(repo);
	const std::string tip = Git({ "rev-parse", record.branch });
	const AgentJobRecord recordBefore = record;

	AgentRewrite request;
	request.skip.insert(1);
	const AgentRewriteOutcome outcome = AgentRewriteBranch(record, request);
	EXPECT_FALSE(outcome.ok);
	EXPECT_TRUE(outcome.conflict);
	EXPECT_EQ(outcome.conflictCard, 2u);
	ASSERT_EQ(outcome.conflictFiles.size(), 1u);
	EXPECT_EQ(outcome.conflictFiles[0], "list.txt");
	EXPECT_NE(outcome.conflictHunk.find("<<<<<<<"), std::string::npos);
	EXPECT_NE(outcome.problem.find("conflicts with #3"), std::string::npos) << outcome.problem;
	EXPECT_EQ(outcome.together, (std::set<std::size_t>{ 1, 2 }));

	// Nothing half done: same tip, no temporary branch, no cherry-pick in progress, a clean worktree, the record as it was.
	const std::filesystem::path worktree = FromUtf8(record.worktree);
	EXPECT_EQ(Git({ "rev-parse", record.branch }), tip);
	EXPECT_EQ(Git({ "symbolic-ref", "--short", "HEAD" }, worktree), record.branch);
	EXPECT_EQ(Git({ "status", "--porcelain" }, worktree), "");
	EXPECT_EQ(Git({ "branch", "--list", "agent-tmp/*" }), "");
	EXPECT_FALSE(AgentGit(worktree, { "rev-parse", "--verify", "--quiet", "CHERRY_PICK_HEAD" }).ok);   // no cherry-pick left in progress
	EXPECT_EQ(record.commits.size(), recordBefore.commits.size());
	for (std::size_t card = 0; card < record.commits.size(); ++card)
	{
		EXPECT_EQ(record.commits[card].sha, recordBefore.commits[card].sha);
		EXPECT_EQ(record.commits[card].review, AgentReview::Unreviewed);
	}
	EXPECT_EQ(AgentReadUserState(repo), before);

	// "Skip #2 and #3 together" is its own, explicit choice and works.
	AgentRewrite together;
	together.skip = outcome.together;
	const AgentRewriteOutcome both = AgentRewriteBranch(record, together);
	ASSERT_TRUE(both.ok) << both.problem;
	EXPECT_EQ(AgentReadFacts(record).commitsBeyondBase, 1);
	EXPECT_EQ(record.Count(AgentReview::Skipped), 2);
}

TEST_F(AgentBranchTest, DiscardRemovesTheWorktreeAndKeepsTheBranchUntilItIsDeleted)
{
	AgentJobRecord record = JobWithCommits(2);
	const AgentUserState before = AgentReadUserState(repo);
	const std::filesystem::path worktree = FromUtf8(record.worktree);

	// The branch cannot be deleted while its worktree is there.
	EXPECT_FALSE(AgentDeleteBranch(record).ok);
	ASSERT_TRUE(AgentDiscardWorktree(record).ok);
	EXPECT_FALSE(std::filesystem::exists(worktree));
	EXPECT_EQ(Git({ "worktree", "list", "--porcelain" }).find(record.slug), std::string::npos);
	AgentBranchFacts facts = AgentReadFacts(record);
	EXPECT_FALSE(facts.worktreeExists);
	EXPECT_TRUE(facts.branchExists);
	EXPECT_EQ(facts.commitsBeyondBase, 2);
	EXPECT_EQ(AgentReadUserState(repo), before);

	// Skip and Edit need the worktree: with it gone they refuse and change nothing.
	AgentRewrite request;
	request.skip.insert(0);
	EXPECT_FALSE(AgentRewriteBranch(record, request).ok);
	EXPECT_EQ(AgentReadFacts(record).commitsBeyondBase, 2);

	ASSERT_TRUE(AgentDeleteBranch(record).ok);
	EXPECT_FALSE(AgentReadFacts(record).branchExists);
	EXPECT_EQ(AgentReadUserState(repo), before);
}

TEST_F(AgentBranchTest, ASecondJobOnTheSameBranchGetsItsOwnIdBranchAndWorktree)
{
	const AgentJobRecord first = JobWithCommits(1);
	const AgentJobRecord second = JobWithCommits(1);
	EXPECT_NE(first.id, second.id);
	EXPECT_NE(first.branch, second.branch);
	EXPECT_NE(first.worktree, second.worktree);
	EXPECT_TRUE(AgentReadFacts(first).worktreeExists);
	EXPECT_TRUE(AgentReadFacts(second).worktreeExists);
}

TEST_F(AgentBranchTest, MergeIsOnlyAnAnnouncedCommandAndRecordsSurviveARestart)
{
	AgentJobRecord record = JobWithCommits(2);
	EXPECT_EQ(AgentMergeCommand(record), "git merge " + record.branch);
	EXPECT_EQ(Git({ "log", "--format=%s", "main" }), "chore: start");   // never merged

	AgentAccept(record, 0);
	record.status = "Done";
	record.startedAt = 100;
	std::string error;
	ASSERT_TRUE(AgentSaveRecord(data, record, error)) << error;
	const std::vector<AgentJobRecord> loaded = AgentLoadRecords(data, repo);
	ASSERT_EQ(loaded.size(), 1u);
	EXPECT_EQ(loaded[0].id, record.id);
	EXPECT_EQ(loaded[0].commits.size(), 2u);
	EXPECT_EQ(loaded[0].commits[0].review, AgentReview::Accepted);
	EXPECT_EQ(loaded[0].commits[1].review, AgentReview::Unreviewed);
	EXPECT_EQ(loaded[0].Waiting(), 1);

	// A job that was still stepping when the app closed ends as Stopped, and its commits then wait for review.
	record.status = "Waiting for you";
	EXPECT_EQ(record.Waiting(), 0);
	ASSERT_TRUE(AgentSaveRecord(data, record, error));
	EXPECT_EQ(AgentLoadRecords(data, repo)[0].status, "Stopped");
}

TEST_F(AgentBranchTest, TheTaskJobStepsOneCommitAtATimeAndReportsThroughTheJobCore)
{
	AgentJobRecord record = NewJob(3);
	record.title = "Stub task";
	std::vector<std::string> events;
	JobCore core("job-test", "local", "abc", AgentJobKind::Task, [&events](const JobEvent& event) { events.push_back(std::string(JobEventKindName(event.kind)) + ":" + event.text); });
	const std::vector<AgentTaskStep> steps = AgentStubSteps(3);
	const AgentUserState before = AgentReadUserState(repo);

	ASSERT_TRUE(AgentRunStep(record, data, steps[0], core).ok);
	EXPECT_EQ(record.status, "Waiting for you");
	EXPECT_EQ(record.step, 1);
	EXPECT_EQ(core.Commits().size(), 1u);
	ASSERT_TRUE(AgentRunStep(record, data, steps[1], core).ok);
	ASSERT_TRUE(AgentRunStep(record, data, steps[2], core).ok);
	EXPECT_EQ(record.status, "Done");
	EXPECT_EQ(core.Status(), JobStatus::Done);
	EXPECT_EQ(core.Commits().size(), 3u);
	EXPECT_EQ(core.Journal().size(), 3u);
	EXPECT_EQ(core.Steps()[1], "Step 2 of 3: Stub change 2");
	EXPECT_EQ(AgentReadFacts(record).commitsBeyondBase, 3);
	EXPECT_EQ(AgentReadUserState(repo), before);
	EXPECT_FALSE(AgentRunStep(record, data, steps[0], core).ok);   // a finished job runs no more

	// Stop here ends the job and keeps its commits.
	AgentJobRecord stopped = NewJob(3);
	JobCore other("job-test2", "local", "abc", AgentJobKind::Task, nullptr);
	ASSERT_TRUE(AgentRunStep(stopped, data, steps[0], other).ok);
	AgentStopJob(stopped, other);
	EXPECT_EQ(stopped.status, "Stopped");
	EXPECT_EQ(other.Status(), JobStatus::Stopped);
	EXPECT_EQ(stopped.Waiting(), 1);
	EXPECT_EQ(AgentReadFacts(stopped).commitsBeyondBase, 1);

	// A refusal fails the job and creates nothing.
	AgentJobRecord refused = NewJob(3);
	JobCore third("job-test3", "local", "abc", AgentJobKind::Task, nullptr);
	const std::filesystem::path inside = repo / "data";
	EXPECT_FALSE(AgentRunStep(refused, inside, steps[0], third).ok);
	EXPECT_EQ(refused.status, "Failed");
	EXPECT_EQ(third.Status(), JobStatus::Failed);
	EXPECT_FALSE(std::filesystem::exists(inside));
}

TEST_F(AgentBranchTest, ACommitCannotWriteOutsideTheWorktree)
{
	AgentJobRecord record = NewJob();
	ASSERT_TRUE(AgentCreateWorktree(data, record).ok);
	AgentCommitSpec escape{ "feat: escape", "", "", "", "not run", { { "../../escaped.txt", "x\n" } } };
	EXPECT_FALSE(AgentMakeCommit(record, escape).ok);
	AgentCommitSpec gitFolder{ "feat: git", "", "", "", "not run", { { ".git/config", "x\n" } } };
	EXPECT_FALSE(AgentMakeCommit(record, gitFolder).ok);
	EXPECT_TRUE(record.commits.empty());
	EXPECT_FALSE(std::filesystem::exists(folder / "escaped.txt"));
}
