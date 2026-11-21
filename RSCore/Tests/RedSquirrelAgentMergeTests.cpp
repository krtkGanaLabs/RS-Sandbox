#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentMerge.h"
#include "RedSquirrelAgentMergeFlow.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelFixtureCache.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPresetLibrary.h"

using namespace redsquirrel;

namespace
{
	const FlowRegistry& Nodes()
	{
		static const FlowRegistry registry = []
		{
			FlowRegistry made;
			RegisterAgentNodes(made);
			return made;
		}();
		return registry;
	}

	// A real temporary repository on branch "main" (a source file with an include block and a function), a data folder next to it, and an agent job
	// with its own worktree.
	class AgentMergeTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_agentmerge_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			repo = folder / "repo";
			data = folder / "data";
			testing_support::FixtureCopy("agentmerge-start", [this](const std::filesystem::path& template_)
				{
					const std::filesystem::path templateRepo = template_ / "repo";
					std::filesystem::create_directories(templateRepo);
					std::filesystem::create_directories(template_ / "data");
					Git(templateRepo, { "init", "-q", "-b", "main" });
					Git(templateRepo, { "config", "user.name", "Test Person" });
					Git(templateRepo, { "config", "user.email", "person@example.com" });
					Git(templateRepo, { "config", "core.autocrlf", "false" });
					Write(templateRepo, "README.txt", "start\n");
					Write(templateRepo, "src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 1;\n}\n");
					Git(templateRepo, { "add", "." });
					Git(templateRepo, { "commit", "-q", "-m", "chore: start" });
				}, folder);
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		std::string Git(const std::filesystem::path& where, const std::vector<std::string>& arguments)
		{
			const AgentGitRun run = AgentGit(where, arguments);
			EXPECT_TRUE(run.ok) << run.Text();
			return run.output;
		}

		static void Write(const std::filesystem::path& where, const std::string& name, const std::string& text)
		{
			std::filesystem::create_directories((where / name).parent_path());
			std::ofstream(where / name, std::ios::binary) << text;
		}

		static std::string Read(const std::filesystem::path& file)
		{
			std::ifstream in(file, std::ios::binary);
			std::ostringstream text;
			text << in.rdbuf();
			return text.str();
		}

		std::string Tip(const std::string& branch) { return Git(repo, { "rev-parse", "refs/heads/" + branch }); }

		// The person keeps working: one commit on the branch they have checked out.
		void PersonCommits(const std::string& name, const std::string& text)
		{
			Write(repo, name, text);
			Git(repo, { "add", "-A" });
			Git(repo, { "commit", "-q", "-m", "feat: person changes " + name });
		}

		AgentJobRecord NewJob()
		{
			AgentJobRecord record;
			record.slug = AgentSlug("Merge job");
			record.id = AgentNewId("merge-test");
			record.repoRoot = ToUtf8(repo);
			record.totalSteps = 2;
			const AgentOutcome made = AgentCreateWorktree(data, record);
			EXPECT_TRUE(made.ok) << made.problem;
			return record;
		}

		void AgentCommits(AgentJobRecord& record, const std::string& name, const std::string& text, const std::string& subject)
		{
			Write(FromUtf8(record.worktree), name, text);
			AgentCommitSpec spec;
			spec.subject = subject;
			spec.body = "Why: a test change.";
			const AgentOutcome committed = AgentCommitWritten(record, spec, { name });
			EXPECT_TRUE(committed.ok) << committed.problem;
		}

		AgentMergeContext Context(const AgentJobRecord& record) const
		{
			AgentMergeContext context;
			context.worktree = FromUtf8(record.worktree);
			context.personRepo = repo;
			context.job = record.Name();
			context.agentBranch = record.branch;
			return context;
		}

		// check + begin, as the flow does
		AgentMergeBegin Begin(const AgentMergeContext& context, AgentMergeCheck& check)
		{
			check = AgentMergeCheckBranches(context);
			EXPECT_TRUE(check.ok) << check.problem;
			return AgentMergeBeginMerge(context, check.mergeBranch, check.targetName, check.targetTip);
		}

		AgentMoveRequest MoveOf(const AgentMergeContext& context, const AgentMergeCheck& check, const std::string& mergeTip)
		{
			AgentMoveRequest request;
			request.personRepo = repo;
			request.targetName = check.targetName;
			request.targetCheckedOut = true;
			request.mergeBranch = check.mergeBranch;
			request.mergeTip = mergeTip;
			request.agentBranch = context.agentBranch;
			request.agentTip = check.agentTip;
			return request;
		}

		// A job with two agent commits that merge cleanly, prepared up to the merge commit.
		struct Prepared
		{
			AgentJobRecord record;
			AgentMergeContext context;
			AgentMergeCheck check;
			std::string mergeTip;
		};
		Prepared CleanMergeReady()
		{
			Prepared prepared;
			prepared.record = NewJob();
			AgentCommits(prepared.record, "src/Stub1.cpp", "int Stub1() { return 1; }\n", "feat(stub): change 1");
			AgentCommits(prepared.record, "src/Stub2.cpp", "int Stub2() { return 2; }\n", "feat(stub): change 2");
			prepared.context = Context(prepared.record);
			const AgentMergeBegin begin = Begin(prepared.context, prepared.check);
			EXPECT_TRUE(begin.ok) << begin.problem;
			EXPECT_TRUE(begin.clean);
			const AgentMergeCommitted committed = AgentMergeCommitMerge(prepared.context, prepared.check.targetName, {});
			EXPECT_TRUE(committed.ok) << committed.problem;
			prepared.mergeTip = committed.sha;
			return prepared;
		}

		std::filesystem::path folder;
		std::filesystem::path repo;
		std::filesystem::path data;
	};
}

// ---- the rules (pure) ----------------------------------------------------------------------------------------------------------

TEST(AgentMergeRules, IdenticalChangeAndWhitespaceAndEveryHunkMustBeCovered)
{
	const std::string text = "keep\n<<<<<<< HEAD\nint a = 1;\n=======\nint a = 1;\n>>>>>>> agent/x\nmiddle\n<<<<<<< HEAD\n\treturn 2;  \n=======\n    return 2;\n>>>>>>> agent/x\ntail\n";
	const AgentMergeTextResult done = AgentMergeResolveText(text);
	ASSERT_TRUE(done.resolved) << done.unresolved;
	EXPECT_EQ(done.rule, "identical-change, whitespace");
	EXPECT_EQ(done.text, "keep\nint a = 1;\nmiddle\n\treturn 2;  \ntail\n");   // the target's side stays
	EXPECT_EQ(done.hunks, 2);

	// One hunk that no rule covers makes the whole file unresolved: no half files.
	const std::string mixed = "<<<<<<< HEAD\nint a = 1;\n=======\nint a = 1;\n>>>>>>> agent/x\n<<<<<<< HEAD\nreturn 2;\n=======\nreturn 3;\n>>>>>>> agent/x\n";
	const AgentMergeTextResult half = AgentMergeResolveText(mixed);
	EXPECT_FALSE(half.resolved);
	EXPECT_TRUE(half.text.empty());
	EXPECT_NE(half.firstHunk.find("<<<<<<< HEAD"), std::string::npos);
	EXPECT_FALSE(AgentMergeResolveText("<<<<<<< HEAD\nx\n").resolved);   // markers that do not pair up
	EXPECT_FALSE(AgentMergeResolveText("no markers at all\n").resolved);
}

TEST(AgentMergeRules, IncludeBlocksAreUnionedInTheOrderOfTheBlockOrNotCovered)
{
	AgentMergeHunk hunk;
	hunk.before = { "#include <alpha>\n" };
	hunk.after = { "#include <delta>\n", "\n" };
	hunk.ours = { "#include <charlie>\n" };
	hunk.theirs = { "#include <beta>\n" };
	const AgentMergeHunkResult union_ = AgentMergeApplyRules(hunk);
	ASSERT_TRUE(union_.covered);
	EXPECT_EQ(union_.rule, "import-order");
	EXPECT_EQ(union_.lines, (std::vector<std::string>{ "#include <beta>\n", "#include <charlie>\n" }));
	// Nothing around the hunk shows how the block is ordered: not covered, even for two includes in a different order.
	hunk.ours = { "#include <b>\n", "#include <a>\n" };
	hunk.theirs = { "#include <a>\n", "#include <b>\n" };
	hunk.before.clear();
	hunk.after.clear();
	EXPECT_FALSE(AgentMergeApplyRules(hunk).covered);
	// No clear order (one line each, nothing around them), a non-include line, a deleted side: not covered.
	hunk.ours = { "#include <b>\n" };
	hunk.theirs = { "#include <a>\n" };
	EXPECT_FALSE(AgentMergeApplyRules(hunk).covered);
	hunk.ours = { "#include <b>\n", "int x;\n" };
	hunk.theirs = { "#include <a>\n", "#include <b>\n" };
	EXPECT_FALSE(AgentMergeApplyRules(hunk).covered);
	hunk.ours = {};
	EXPECT_FALSE(AgentMergeApplyRules(hunk).covered);
}

// ---- the merge in the worktree -----------------------------------------------------------------------------------------------

TEST_F(AgentMergeTest, ACleanMergeMakesOneMergeCommitAndTheConfirmMovesThePersonsBranchByFastForward)
{
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Stub1.cpp", "int Stub1() { return 1; }\n", "feat(stub): change 1");
	AgentCommits(record, "src/Stub2.cpp", "int Stub2() { return 2; }\n", "feat(stub): change 2");
	const AgentMergeContext context = Context(record);
	const AgentUserState before = AgentReadUserState(repo);
	const std::string mainTip = Tip("main");

	AgentMergeCheck check;
	const AgentMergeBegin begin = Begin(context, check);
	ASSERT_TRUE(begin.ok) << begin.problem;
	EXPECT_TRUE(begin.clean);
	EXPECT_EQ(check.targetName, "main");
	EXPECT_EQ(check.agentCommits, 2);
	EXPECT_EQ(check.mergeBranch, "agent/" + record.Name() + "-merge");
	EXPECT_TRUE(AgentMergeIsMerging(context.worktree));   // staged, not committed yet
	const AgentMergeCommitted committed = AgentMergeCommitMerge(context, check.targetName, {});
	ASSERT_TRUE(committed.ok) << committed.problem;
	EXPECT_EQ(committed.subject, "merge(" + record.Name() + "): agent branch into main");
	EXPECT_NE(committed.body.find("- feat(stub): change 1"), std::string::npos);
	EXPECT_NE(committed.body.find("- feat(stub): change 2"), std::string::npos);
	EXPECT_NE(Git(context.worktree, { "log", "-1", "--format=%B" }).find("Agent-Job: " + record.Name()), std::string::npos);

	// Two parents: the target's tip taken at the start, then the agent branch's tip. The person's folder is as before.
	EXPECT_EQ(Git(repo, { "rev-parse", committed.sha + "^1" }), mainTip);
	EXPECT_EQ(Git(repo, { "rev-parse", committed.sha + "^2" }), check.agentTip);
	EXPECT_EQ(AgentReadUserState(repo), before);
	EXPECT_EQ(Tip("main"), mainTip);
	AgentMergeSnapshot snapshot;
	snapshot.user = before;
	snapshot.targetName = check.targetName;
	snapshot.targetTip = check.targetTip;
	snapshot.agentTip = check.agentTip;
	snapshot.mergeBranch = check.mergeBranch;
	const AgentMergeFacts facts = AgentMergeReadFacts(context, snapshot);
	EXPECT_TRUE(facts.branchExists);
	EXPECT_TRUE(facts.nameOk);
	EXPECT_TRUE(facts.isMerge);
	EXPECT_FALSE(facts.merging);
	EXPECT_TRUE(facts.userTipUnchanged);
	EXPECT_TRUE(facts.userCleanUntilConfirm);
	EXPECT_FALSE(facts.userTipIsMergeTip);

	// Confirm: the person's branch is fast-forwarded to the merge tip and nothing else changes; nothing is pushed.
	const AgentMoveResult moved = AgentMoveBranch(MoveOf(context, check, committed.sha));
	ASSERT_TRUE(moved.moved) << moved.refusal;
	EXPECT_EQ(Tip("main"), committed.sha);
	EXPECT_EQ(Git(repo, { "symbolic-ref", "--short", "HEAD" }), "main");
	EXPECT_EQ(Git(repo, { "status", "--porcelain" }), "");
	EXPECT_TRUE(std::filesystem::exists(repo / "src" / "Stub2.cpp"));
	EXPECT_EQ(Git(repo, { "remote" }), "");
	const AgentMergeFacts after = AgentMergeReadFacts(context, snapshot);
	EXPECT_TRUE(after.userTipIsMergeTip);
	EXPECT_TRUE(after.userStatusClean);
}

TEST_F(AgentMergeTest, AConflictNoRuleCoversStopsLeavesThePersonsBranchUntouchedAndAbortWorks)
{
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 2;\n}\n", "feat(stub): shared returns 2");
	PersonCommits("src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 3;\n}\n");   // the person kept working
	const AgentMergeContext context = Context(record);
	const AgentUserState before = AgentReadUserState(repo);
	const std::string personTip = Tip("main");

	AgentMergeCheck check;
	const AgentMergeBegin begin = Begin(context, check);
	ASSERT_TRUE(begin.ok) << begin.problem;
	EXPECT_FALSE(begin.clean);
	ASSERT_EQ(begin.conflicts.size(), 1u);
	EXPECT_EQ(begin.conflicts[0].path, "src/Shared.cpp");
	EXPECT_EQ(begin.conflicts[0].kind, "content");
	EXPECT_NE(begin.conflicts[0].firstHunk.find("return 2;"), std::string::npos);
	EXPECT_NE(begin.conflicts[0].firstHunk.find("return 3;"), std::string::npos);

	const AgentMergeResolve resolve = AgentMergeResolveFile(context, "src/Shared.cpp");
	EXPECT_FALSE(resolve.resolved);
	EXPECT_FALSE(resolve.unresolved.empty());
	EXPECT_NE(Read(context.worktree / "src" / "Shared.cpp").find("<<<<<<<"), std::string::npos);   // as git left it
	const AgentMergeCommitted committed = AgentMergeCommitMerge(context, check.targetName, {});
	EXPECT_FALSE(committed.ok);   // a file is still unmerged
	EXPECT_NE(committed.problem.find("src/Shared.cpp"), std::string::npos);

	// Nothing of the person's was touched; the worktree is mid-merge and the merge branch is kept.
	EXPECT_EQ(AgentReadUserState(repo), before);
	EXPECT_EQ(Tip("main"), personTip);
	EXPECT_TRUE(AgentMergeIsMerging(context.worktree));
	EXPECT_EQ(Git(context.worktree, { "symbolic-ref", "--short", "HEAD" }), check.mergeBranch);

	const AgentOutcome aborted = AgentMergeAbortMerge(context, check.mergeBranch);
	ASSERT_TRUE(aborted.ok) << aborted.problem;
	EXPECT_FALSE(AgentMergeIsMerging(context.worktree));
	EXPECT_EQ(Git(context.worktree, { "symbolic-ref", "--short", "HEAD" }), record.branch);
	EXPECT_EQ(Git(context.worktree, { "status", "--porcelain" }), "");
	EXPECT_FALSE(AgentGit(repo, { "show-ref", "--verify", "--quiet", "refs/heads/" + check.mergeBranch }).ok);
	EXPECT_EQ(AgentReadUserState(repo), before);
}

TEST_F(AgentMergeTest, AWhitespaceOnlyConflictIsResolvedByTheRuleWithTheReasonInTheCommit)
{
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 5;\n}\n", "feat(stub): shared returns 5");
	PersonCommits("src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 5;  \n}\n");   // the same change plus trailing spaces
	const AgentMergeContext context = Context(record);
	AgentMergeCheck check;
	const AgentMergeBegin begin = Begin(context, check);
	ASSERT_TRUE(begin.ok) << begin.problem;
	ASSERT_EQ(begin.conflicts.size(), 1u);

	const AgentMergeResolve resolve = AgentMergeResolveFile(context, "src/Shared.cpp");
	ASSERT_TRUE(resolve.resolved) << resolve.unresolved;
	EXPECT_EQ(resolve.rule, "whitespace");
	EXPECT_EQ(resolve.reason, "only whitespace differs");
	EXPECT_NE(Read(context.worktree / "src" / "Shared.cpp").find("\treturn 5;  \n"), std::string::npos);   // the target's side
	const AgentMergeCommitted committed = AgentMergeCommitMerge(context, check.targetName, { { "src/Shared.cpp", resolve.rule, resolve.reason } });
	ASSERT_TRUE(committed.ok) << committed.problem;
	EXPECT_NE(committed.body.find("src/Shared.cpp: whitespace (only whitespace differs)"), std::string::npos);
	EXPECT_EQ(Git(context.worktree, { "log", "-1", "--format=%P" }).find(' ') != std::string::npos, true);   // two parents
}

TEST_F(AgentMergeTest, TwoIncludesAddedAtTheSamePlaceAreUnionedInTheBlocksOrder)
{
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Shared.cpp", "#include <alpha>\n#include <beta>\n#include <delta>\n\nint Shared()\n{\n\treturn 1;\n}\n", "feat(stub): include beta");
	PersonCommits("src/Shared.cpp", "#include <alpha>\n#include <charlie>\n#include <delta>\n\nint Shared()\n{\n\treturn 1;\n}\n");
	const AgentMergeContext context = Context(record);
	AgentMergeCheck check;
	const AgentMergeBegin begin = Begin(context, check);
	ASSERT_TRUE(begin.ok) << begin.problem;
	ASSERT_EQ(begin.conflicts.size(), 1u);
	const AgentMergeResolve resolve = AgentMergeResolveFile(context, "src/Shared.cpp");
	ASSERT_TRUE(resolve.resolved) << resolve.unresolved;
	EXPECT_EQ(resolve.rule, "import-order");
	EXPECT_EQ(Read(context.worktree / "src" / "Shared.cpp"), "#include <alpha>\n#include <beta>\n#include <charlie>\n#include <delta>\n\nint Shared()\n{\n\treturn 1;\n}\n");
}

TEST_F(AgentMergeTest, TheSameChangeOnBothSidesMergesCleanlyAndDeletedVersusModifiedIsNotResolved)
{
	{
		AgentJobRecord record = NewJob();
		AgentCommits(record, "src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 9;\n}\n", "feat(stub): shared returns 9");
		PersonCommits("src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 9;\n}\n");
		const AgentMergeContext context = Context(record);
		AgentMergeCheck check;
		const AgentMergeBegin begin = Begin(context, check);
		ASSERT_TRUE(begin.ok) << begin.problem;
		EXPECT_TRUE(begin.clean);   // git itself takes an identical change; no conflict is left for a rule
		ASSERT_TRUE(AgentMergeAbortMerge(context, check.mergeBranch).ok);
	}
	AgentJobRecord second = NewJob();
	AgentCommits(second, "src/Shared.cpp", "#include <alpha>\n#include <delta>\n\nint Shared()\n{\n\treturn 7;\n}\n", "feat(stub): shared returns 7");
	Git(repo, { "rm", "-q", "src/Shared.cpp" });
	Git(repo, { "commit", "-q", "-m", "chore: the person removes Shared.cpp" });
	const AgentMergeContext context = Context(second);
	AgentMergeCheck check;
	const AgentMergeBegin begin = Begin(context, check);
	ASSERT_TRUE(begin.ok) << begin.problem;
	ASSERT_EQ(begin.conflicts.size(), 1u);
	EXPECT_EQ(begin.conflicts[0].kind, "deleted by us");
	const AgentMergeResolve resolve = AgentMergeResolveFile(context, "src/Shared.cpp");
	EXPECT_FALSE(resolve.resolved);
	EXPECT_NE(resolve.unresolved.find("no rule covers"), std::string::npos);
}

// ---- the Confirm card's checks -------------------------------------------------------------------------------------------------

TEST_F(AgentMergeTest, UntrackedFilesDoNotBlockTheMove)
{
	const Prepared prepared = CleanMergeReady();
	Write(repo, "notes-untracked.txt", "scratch\n");   // untracked only
	const AgentMoveResult moved = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
	EXPECT_TRUE(moved.moved) << moved.refusal;
	EXPECT_EQ(Tip("main"), prepared.mergeTip);
	EXPECT_TRUE(std::filesystem::exists(repo / "notes-untracked.txt"));   // still there, not touched
}

TEST_F(AgentMergeTest, ATrackedChangeRefusesTheMoveAndAConfirmAfterCleaningWorks)
{
	const Prepared prepared = CleanMergeReady();
	const std::string personTip = Tip("main");
	Write(repo, "README.txt", "start\nchanged by the person\n");   // a tracked file, not committed
	const AgentMoveResult refused = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
	EXPECT_FALSE(refused.moved);
	EXPECT_EQ(refused.refusal.rfind("Your working copy has changes", 0), 0u) << refused.refusal;
	EXPECT_NE(refused.refusal.find("Commit or stash them, then confirm again."), std::string::npos);
	EXPECT_EQ(AgentMoveFirstSentence(refused.refusal), "Your working copy has changes");
	EXPECT_EQ(Tip("main"), personTip);
	EXPECT_NE(Git(repo, { "status", "--porcelain" }).find("README.txt"), std::string::npos);   // the change is still there
	Git(repo, { "checkout", "--", "README.txt" });
	const AgentMoveResult moved = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
	EXPECT_TRUE(moved.moved) << moved.refusal;
	EXPECT_EQ(Tip("main"), prepared.mergeTip);
}

TEST_F(AgentMergeTest, AMoveIsRefusedWhenTheTargetMovedOnOrTheAgentBranchChangedOrTheMergeBranchChanged)
{
	{
		const Prepared prepared = CleanMergeReady();
		PersonCommits("src/Other.cpp", "int Other();\n");   // the person committed in the meantime
		const std::string personTip = Tip("main");
		const AgentMoveResult refused = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
		EXPECT_FALSE(refused.moved);
		EXPECT_EQ(refused.refusal, "Your branch moved on since the merge was prepared. Run the merge again.");
		EXPECT_EQ(Tip("main"), personTip);
	}
	std::filesystem::remove_all(folder);
	SetUp();
	{
		Prepared prepared = CleanMergeReady();
		AgentCommits(prepared.record, "src/Stub3.cpp", "int Stub3() { return 3; }\n", "feat(stub): change 3");   // a commit on the merge branch after the merge was made
		const AgentMoveResult refused = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
		EXPECT_FALSE(refused.moved);
		EXPECT_EQ(refused.refusal, "The merge branch changed after the merge was prepared. Run the merge again.");
	}
	std::filesystem::remove_all(folder);
	SetUp();
	{
		Prepared prepared = CleanMergeReady();
		// The agent branch moves on after the merge was prepared (a Skip or Edit of one of its commits).
		const std::string tree = Git(repo, { "rev-parse", prepared.check.agentTip + "^{tree}" });
		const std::string rewritten = Git(repo, { "commit-tree", tree, "-p", prepared.check.agentTip, "-m", "chore: later change" });
		Git(repo, { "update-ref", "refs/heads/" + prepared.context.agentBranch, rewritten });
		const std::string personTip = Tip("main");
		const AgentMoveResult refused = AgentMoveBranch(MoveOf(prepared.context, prepared.check, prepared.mergeTip));
		EXPECT_FALSE(refused.moved);
		EXPECT_EQ(refused.refusal, "The agent branch changed after the merge was prepared. Run the merge again.");
		EXPECT_EQ(Tip("main"), personTip);
	}
}

TEST_F(AgentMergeTest, ANonFastForwardIsRefusedByGitItselfEvenWhenTheChecksBeforeItPassed)
{
	const Prepared prepared = CleanMergeReady();
	AgentMoveRequest request = MoveOf(prepared.context, prepared.check, prepared.mergeTip);
	request.beforeMove = [this] { PersonCommits("src/Late.cpp", "int Late();\n"); };   // the branch diverges after the checks
	const AgentMoveResult refused = AgentMoveBranch(request);
	EXPECT_FALSE(refused.moved);
	EXPECT_EQ(refused.refusal.rfind("Not a fast-forward", 0), 0u) << refused.refusal;
	EXPECT_NE(Tip("main"), prepared.mergeTip);
	EXPECT_FALSE(std::filesystem::exists(repo / "src" / "Stub1.cpp"));   // nothing of the merge reached the person's files
}

TEST_F(AgentMergeTest, ABranchThatIsNotCheckedOutMovesByGuardedUpdateRefAndTheCheckedOutOneStays)
{
	Git(repo, { "branch", "feature" });
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Stub1.cpp", "int Stub1() { return 1; }\n", "feat(stub): change 1");
	const AgentMergeContext context = Context(record);
	const std::string featureTip = Tip("feature");
	const std::string mainTip = Tip("main");
	const std::string mergeBranch = "agent/" + record.Name() + "-merge";
	const AgentMergeBegin begin = AgentMergeBeginMerge(context, mergeBranch, "feature", featureTip);
	ASSERT_TRUE(begin.ok) << begin.problem;
	const AgentMergeCommitted committed = AgentMergeCommitMerge(context, "feature", {});
	ASSERT_TRUE(committed.ok) << committed.problem;
	AgentMoveRequest request;
	request.personRepo = repo;
	request.targetName = "feature";
	request.targetCheckedOut = false;
	request.mergeBranch = mergeBranch;
	request.mergeTip = committed.sha;
	request.agentBranch = record.branch;
	request.agentTip = Tip(record.branch);
	const AgentMoveResult moved = AgentMoveBranch(request);
	ASSERT_TRUE(moved.moved) << moved.refusal;
	EXPECT_EQ(Tip("feature"), committed.sha);
	EXPECT_EQ(Tip("main"), mainTip);
	EXPECT_EQ(Git(repo, { "symbolic-ref", "--short", "HEAD" }), "main");
}

// ---- the tools -------------------------------------------------------------------------------------------------------------------

TEST_F(AgentMergeTest, TheMergeToolsMergeOnlyThisJobsBranchInTheWorktreeAndNotForReviewJobs)
{
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/Stub1.cpp", "int Stub1() { return 1; }\n", "feat(stub): change 1");
	AgentSandbox sandbox;
	sandbox.root = FromUtf8(record.worktree);
	sandbox.personRepo = repo;
	sandbox.task = true;
	sandbox.agentBranch = record.branch;
	AgentToolSession session(sandbox, AgentToolBackend());
	for (const char* name : { "merge.begin", "merge.resolve", "merge.commit", "merge.abort" })
	{
		const AgentToolSpec* spec = AgentToolFind(name);
		ASSERT_NE(spec, nullptr) << name;
		EXPECT_EQ(spec->cls, AgentToolClass::Change) << name;
		EXPECT_FALSE(spec->review) << name;
	}
	// A branch that is not this job's is refused, and nothing is created.
	const AgentToolResult foreign = session.Call("merge.begin", { { "branch", "main" }, { "target", "main" }, { "target_tip", Tip("main") }, { "merge_branch", "agent/" + record.Name() + "-merge" } });
	EXPECT_TRUE(foreign.result.isError);
	EXPECT_NE(foreign.result.content.find("own branch"), std::string::npos);
	const AgentToolResult badName = session.Call("merge.begin", { { "branch", record.branch }, { "target", "main" }, { "target_tip", Tip("main") }, { "merge_branch", "main2" } });
	EXPECT_TRUE(badName.result.isError);
	EXPECT_FALSE(AgentGit(repo, { "show-ref", "--verify", "--quiet", "refs/heads/main2" }).ok);
	// A path outside the worktree is refused by the sandbox.
	EXPECT_EQ(session.Call("merge.resolve", { { "path", "../escape.txt" } }).outcome, AgentToolOutcome::Refused);
	// The right call works, and a Review job's session refuses every merge tool.
	const AgentToolResult began = session.Call("merge.begin", { { "branch", record.branch }, { "target", "main" }, { "target_tip", Tip("main") }, { "merge_branch", "agent/" + record.Name() + "-merge" } });
	EXPECT_EQ(began.outcome, AgentToolOutcome::Allowed);
	EXPECT_FALSE(began.result.isError) << began.result.content;
	EXPECT_NE(began.result.content.find("\"clean\":true"), std::string::npos);
	AgentSandbox review = sandbox;
	review.task = false;
	AgentToolSession reviewSession(review, AgentToolBackend());
	const AgentToolResult refused = reviewSession.Call("merge.abort", { { "merge_branch", "agent/" + record.Name() + "-merge" } });
	EXPECT_EQ(refused.outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(refused.reason, "review jobs do not change files");
	AgentSandbox noBranch = sandbox;
	noBranch.agentBranch.clear();
	AgentToolSession plain(noBranch, AgentToolBackend());
	EXPECT_TRUE(plain.Call("merge.abort", { { "merge_branch", "agent/x-merge" } }).result.isError);
	// The git sandbox rule stays: merge is still never allowed as a git command.
	EXPECT_EQ(AgentCheckGit({ "merge", "--no-ff", "x" }), "merge is never allowed");
}

// ---- the flow, through a Run flow node ----------------------------------------------------------------------------------------------

namespace
{
	struct FlowRun
	{
		NodeResult result = NodeState::Idle;
		std::map<std::string, std::string> values;
		std::vector<AgentNestedRow> rows;
		std::vector<AgentNestedEvent> events;
		AgentMergeInfo info;
		int confirmsAsked = 0;
	};
}

class AgentMergeFlowTest : public AgentMergeTest
{
protected:
	FlowRun Run(AgentJobRecord& record, int declineFirst = 0, const std::function<void()>& beforeConfirm = nullptr)
	{
		const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, folder / "feedback.json");
		FlowGraph outer(Nodes());
		outer.name = "Task";
		FlowNode* run = outer.Add("NodeSubflow", "Run flow: Merge agent branch");
		run->Property("flow")->value = "Merge agent branch";
		run->Property("inputs")->value = "agent_branch";
		run->Property("outputs")->value = "merge_status\nmerge_branch\nmerge_tip\nmerge_reason\nend_reason";
		outer.Connect(kStartNodeId, kPin1, run->id, kPin1);
		outer.Connect(run->id, kPin1, kEndNodeId, kPin1);

		FlowRun made;
		AgentMergeRunSetup setup;
		setup.context = Context(record);
		setup.backend = AgentMergeStubBackend();
		setup.addRow = [&made](const AgentNestedRow& row, bool) { made.rows.push_back(row); };
		setup.confirm = [&](const AgentMergeCard& card, const std::function<std::string()>& action)
		{
			EXPECT_NE(card.question.find("Move main to"), std::string::npos);
			EXPECT_NE(card.question.find("(fast-forward)"), std::string::npos);
			EXPECT_NE(card.detail.find("StubTests: 1 passed"), std::string::npos) << card.detail;
			if (beforeConfirm)
				beforeConfirm();
			for (;;)
			{
				++made.confirmsAsked;
				if (made.confirmsAsked <= declineFirst)
				{
					EXPECT_FALSE(action().empty());   // refused: the card stays and asks again
					continue;
				}
				return action().empty() ? AgentMergeAnswer::Moved : AgentMergeAnswer::Declined;
			}
		};
		auto merge = std::make_shared<AgentMergeRun>(setup);
		AgentServices services;
		services.merge = merge;
		services.loadFlow = [&library](const std::string& name) -> std::unique_ptr<FlowGraph>
		{
			for (const PresetEntry& entry : library.List())
				if (entry.name == name)
					return library.Load(entry.id);
			return nullptr;
		};
		services.onNested = [&made, merge](const AgentNestedEvent& event)
		{
			made.events.push_back(event);
			if (event.kind == AgentNestedEvent::Kind::Step)
				merge->NoteNested(event.stepsDone, event.stepCap);
		};
		FlowContext context;
		context.services = &services;
		context.values["agent_branch"] = record.branch;
		made.result = RunFlowInline(outer, context);
		made.values = context.values;
		made.info = merge->Info();
		return made;
	}
};

TEST_F(AgentMergeFlowTest, TheRunFlowNodeRunsEightNestedStepsAndTheConfirmMovesYourBranch)
{
	AgentJobRecord record = NewJob();
	for (const AgentTaskStep& step : AgentStubSteps(2))
		ASSERT_TRUE(AgentMakeCommit(record, step.commit).ok);
	const FlowRun flow = Run(record);
	EXPECT_EQ(flow.result.state, NodeState::Done) << flow.result.message;
	EXPECT_EQ(flow.values.at("merge_status"), "merged");
	EXPECT_EQ(flow.values.at("merge_branch"), "agent/" + record.Name() + "-merge");
	EXPECT_EQ(flow.values.at("merge_tip"), Tip("main"));
	EXPECT_TRUE(flow.values.at("end_reason").empty() || flow.values.count("end_reason") == 0);

	std::vector<std::string> names;
	for (const AgentNestedRow& row : flow.rows)
		names.push_back(row.step);
	EXPECT_EQ(names, (std::vector<std::string>{ "Check the branches", "Make merge branch", "Merge", "Resolve with rules", "Commit the merge", "Build", "Targeted tests", "Move your branch", "Confirm move" }));
	ASSERT_FALSE(flow.events.empty());
	EXPECT_EQ(flow.events.front().kind, AgentNestedEvent::Kind::Begin);
	EXPECT_EQ(flow.events.back().kind, AgentNestedEvent::Kind::End);
	EXPECT_EQ(flow.events.back().stepsDone, 8);   // the Move your branch node is the eighth step
	EXPECT_EQ(flow.events.back().stepCap, 12);
	EXPECT_EQ(flow.info.build, "ok");
	EXPECT_EQ(flow.info.tests, "passed");
	EXPECT_EQ(flow.info.testsLine, "StubTests: 1 passed");
	EXPECT_EQ(flow.info.confirm, "moved");
	EXPECT_EQ(flow.info.movedText.rfind("Moved main to", 0), 0u);
	EXPECT_EQ(flow.info.conflicts, 0);
}

TEST_F(AgentMergeFlowTest, ARefusedClickIsARowTheCardStaysAndAnUnresolvableConflictEndsTheParentWithNeedsYou)
{
	{
		AgentJobRecord record = NewJob();
		for (const AgentTaskStep& step : AgentStubSteps(1))
			ASSERT_TRUE(AgentMakeCommit(record, step.commit).ok);
		const FlowRun flow = Run(record, 1, [this] { Write(repo, "README.txt", "start\nchanged\n"); });
		EXPECT_EQ(flow.confirmsAsked, 2);
		EXPECT_EQ(flow.info.confirm, "declined");   // the dirty file stays, so the second ask is refused as well and the test declines
		int refusedRows = 0;
		for (const AgentNestedRow& row : flow.rows)
			refusedRows += (row.step == "Confirm move" && row.outcome == "refused") ? 1 : 0;
		EXPECT_GE(refusedRows, 1);
		EXPECT_EQ(flow.info.refusedReason, "Your working copy has changes");
	}
	std::filesystem::remove_all(folder);
	SetUp();
	AgentJobRecord record = NewJob();
	AgentCommits(record, "src/StubConflict.cpp", "int StubConflict() { return 1; }\n", "feat(stub): conflict");
	PersonCommits("src/StubConflict.cpp", "int StubConflict() { return 2; }\n");
	const AgentUserState before = AgentReadUserState(repo);
	const FlowRun flow = Run(record);
	EXPECT_EQ(flow.result.state, NodeState::Error);
	EXPECT_EQ(flow.values.at("end_reason"), "Needs you: conflict in src/StubConflict.cpp");
	EXPECT_EQ(flow.values.at("merge_status"), "needs you");
	EXPECT_EQ(flow.info.conflicts, 1);
	EXPECT_EQ(flow.info.unresolved, 1);
	EXPECT_EQ(flow.info.resolvedByRules, 0);
	ASSERT_EQ(flow.info.open.size(), 1u);
	EXPECT_EQ(flow.info.open[0].path, "src/StubConflict.cpp");
	EXPECT_EQ(flow.confirmsAsked, 0);
	EXPECT_EQ(flow.info.confirm, "none");
	EXPECT_TRUE(AgentMergeIsMerging(FromUtf8(record.worktree)));
	EXPECT_EQ(AgentReadUserState(repo), before);
}

TEST_F(AgentMergeFlowTest, NothingToMergeEndsWithoutACardAndAFlowThatRunsItselfIsAnError)
{
	AgentJobRecord record = NewJob();
	const FlowRun flow = Run(record);   // the agent branch has no commit of its own
	EXPECT_EQ(flow.result.state, NodeState::Done) << flow.result.message;
	EXPECT_EQ(flow.values.at("merge_status"), "merged");
	EXPECT_EQ(flow.confirmsAsked, 0);
	EXPECT_EQ(flow.info.confirm, "none");

	// The shipped presets lint clean: the Merge flow, and the Task flow that calls it through its Run flow node.
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, folder / "feedback.json");
	LintOptions options;
	options.loadFlow = [&library](const std::string& name) -> std::unique_ptr<FlowGraph>
	{
		for (const PresetEntry& entry : library.List())
			if (entry.name == name)
				return library.Load(entry.id);
		return nullptr;
	};
	for (const char* id : { "agent-merge-branch", "agent-task-step" })
	{
		const std::unique_ptr<FlowGraph> preset = library.Load(id);
		ASSERT_TRUE(preset) << id;
		const LintReport report = LintFlow(*preset, {}, options);
		EXPECT_TRUE(report.Clean()) << id << ": " << report.Text();
	}
	EXPECT_EQ(library.Load("agent-merge-branch")->stepCap, 12);
}

TEST(AgentMergeJournal, NestedRowsKeepTheirParentAndDepthInTheJournalFile)
{
	AgentJobEntry entry;
	entry.n = 3;
	entry.step = "Merge";
	entry.parent = 2;
	entry.depth = 1;
	const AgentJobEntry back = AgentJobEntryFromJson(AgentJobEntryToJson(entry));
	EXPECT_EQ(back.parent, 2);
	EXPECT_EQ(back.depth, 1);
	AgentJobEntry plain;
	plain.n = 1;
	const Json json = AgentJobEntryToJson(plain);
	EXPECT_FALSE(json.contains("parent"));   // the job's own rows are written as before
	EXPECT_EQ(AgentJobEntryFromJson(json).depth, 0);
}
