#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "RedSquirrelActivityLog.h"
#include "RedSquirrelGitCommands.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	class GitTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_git";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "motion");
			Git({ "init", "-q", "-b", "main" });
			Git({ "config", "user.name", "Test" });
			Git({ "config", "user.email", "test@example.com" });
			Write("motion/Axis.cpp", "void Move(int target)\n{\n\tDrive(target);\n}\n");
			Git({ "add", "." });
			Git({ "commit", "-q", "-m", "chore: start" });
		}

		void TearDown() override { std::filesystem::remove_all(folder); }

		std::string Git(const std::vector<std::string>& arguments)
		{
			const ProcessResult result = RunProcess("git", arguments, folder / "repo");
			EXPECT_TRUE(result.Succeeded()) << result.errors;
			return result.output;
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		std::string Read(const std::string& relPath)
		{
			std::ifstream stream(folder / "repo" / relPath, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		const std::string clampDiff =
			"fix(motion): clamp the move target\n"
			"```diff\n"
			"--- a/motion/Axis.cpp\n"
			"+++ b/motion/Axis.cpp\n"
			"@@ -1,4 +1,4 @@\n"
			" void Move(int target)\n"
			" {\n"
			"-\tDrive(target);\n"
			"+\tDrive(Clamp(target));\n"
			" }\n"
			"```\n";

		std::filesystem::path folder;
	};
}

TEST(RedSquirrelProcess, OutputErrorsInputAndAMissingProgram)
{
	const ProcessResult echoed = RunProcess("git", { "hash-object", "--stdin" }, std::filesystem::temp_directory_path(), "hello\n");
	EXPECT_TRUE(echoed.Succeeded());
	EXPECT_EQ(echoed.output, "ce013625030ba8dba906f756967f9e9ca394464a\n");
	const ProcessResult failed = RunProcess("git", { "no-such-command" }, std::filesystem::temp_directory_path());
	EXPECT_FALSE(failed.Succeeded());
	EXPECT_FALSE(failed.errors.empty());
	EXPECT_FALSE(RunProcess("redsquirrel-no-such-program", {}, {}).Succeeded());
}

TEST(RedSquirrelGit, DiffsAreReadAndMessagesFollowTheTeamFormat)
{
	const ParsedDiff diff = ParseDiff("Clamp it\n```diff\n--- a/a.cpp\n+++ b/a.cpp\n@@ -1 +1 @@\n-x\n+y\n--- /dev/null\n+++ b/new.h\n```\n");
	EXPECT_EQ(diff.summary, "Clamp it");
	EXPECT_EQ(diff.files, (std::vector<std::string>{ "a.cpp", "new.h" }));
	EXPECT_EQ(diff.patch.find("```"), std::string::npos);
	EXPECT_EQ(CommitMessage("fix(motion): clamp the target", { "a.cpp" }), "fix(motion): clamp the target");
	EXPECT_EQ(CommitMessage("Clamp it", { "a.cpp" }), "chore: apply reviewed change to a.cpp");
	EXPECT_EQ(CommitMessage("", { "a.cpp", "b.cpp" }), "chore: apply reviewed change to 2 files");
	EXPECT_EQ(Slug("Fix the Home() move!"), "fix-the-home-move");
	EXPECT_EQ(Slug("???"), "change");
}

TEST_F(GitTest, AnApprovedDiffIsOneCommitOnAGeneratedBranchAndCanBeUndone)
{
	GitWorkspace workspace(folder / "repo");
	EXPECT_TRUE(workspace.IsRepository());
	const AppliedChange change = workspace.Apply(clampDiff);
	ASSERT_EQ(change.error, "");
	EXPECT_EQ(change.branch, "llmgen/fix-motion-clamp-the-move-target");
	EXPECT_EQ(change.message, "fix(motion): clamp the move target");
	EXPECT_EQ(workspace.CurrentBranch(), change.branch);
	EXPECT_NE(Read("motion/Axis.cpp").find("Drive(Clamp(target));"), std::string::npos);
	EXPECT_TRUE(workspace.Uncommitted().empty());
	EXPECT_EQ(Git({ "log", "-1", "--format=%s" }), "fix(motion): clamp the move target\n");
	EXPECT_EQ(Git({ "log", "-1", "--format=%s", "main" }), "chore: start\n");   // main is untouched

	const AppliedChange undone = workspace.Undo();
	ASSERT_EQ(undone.error, "");
	EXPECT_EQ(undone.message, "fix(motion): clamp the move target");
	EXPECT_EQ(Read("motion/Axis.cpp").find("Clamp"), std::string::npos);
	EXPECT_NE(workspace.Undo().error, "");   // only main's commit is left
	const AppliedChange redone = workspace.Redo(undone.commit);
	ASSERT_EQ(redone.error, "");
	EXPECT_NE(Read("motion/Axis.cpp").find("Clamp"), std::string::npos);
}

TEST_F(GitTest, ThePersonsOwnWorkAndPathsOutsideAreNeverTouched)
{
	GitWorkspace workspace(folder / "repo");
	Write("motion/Axis.cpp", "// my own edit\n");
	EXPECT_NE(workspace.Apply(clampDiff).error.find("Uncommitted changes in motion/Axis.cpp"), std::string::npos);
	EXPECT_EQ(Read("motion/Axis.cpp"), "// my own edit\n");
	EXPECT_EQ(workspace.CurrentBranch(), "main");
	Git({ "checkout", "--", "motion/Axis.cpp" });

	EXPECT_NE(workspace.Apply("--- a/../outside.cpp\n+++ b/../outside.cpp\n@@ -1 +1 @@\n-a\n+b\n").error.find("outside the repository"), std::string::npos);
	EXPECT_NE(workspace.Apply("Nothing to see").error.find("no diff"), std::string::npos);
	const std::string stale = "--- a/motion/Axis.cpp\n+++ b/motion/Axis.cpp\n@@ -1,3 +1,3 @@\n void Stop()\n-{\n+{ \n }\n";
	EXPECT_NE(workspace.Apply(stale).error.find("does not fit the code"), std::string::npos);
	EXPECT_EQ(workspace.CurrentBranch(), "main");   // a refused diff makes no branch
	EXPECT_NE(workspace.Undo().error.find("only move llmgen/"), std::string::npos);
}

TEST_F(GitTest, OnlyAPersonOrAnApprovedFlowMayApply)
{
	CommandRegistry commands(CommandScope{ "repo", folder / "repo" }, std::make_shared<ActivityLog>(folder / "activity"));
	AddGitCommands(commands, folder / "repo");
	EXPECT_NE(commands.Run("git_status", Json::object(), { "mcp:claude", CommandTier::Change, {}, {} }).text.find("On main, 0 uncommitted"), std::string::npos);
	EXPECT_NE(commands.Run("apply_diff", { { "diff", clampDiff } }, { "mcp:claude", CommandTier::Change, {}, {} }).error, "");
	EXPECT_EQ(Read("motion/Axis.cpp").find("Clamp"), std::string::npos);
	const CommandResult applied = commands.Run("apply_diff", { { "diff", clampDiff } }, { "flow", CommandTier::Approve, {}, {} });
	ASSERT_EQ(applied.error, "");
	EXPECT_EQ(applied.data["branch"], "llmgen/fix-motion-clamp-the-move-target");
}
