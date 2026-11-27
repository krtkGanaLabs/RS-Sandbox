#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>

#include "RedSquirrelActivityLog.h"
#include "RedSquirrelGitCommands.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelMcpServer.h"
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

		void TearDown() override
		{
			GitReleaseRepository(folder / "repo");   // a live cat-file process would block the deletion on Windows
			std::filesystem::remove_all(folder);
		}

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

TEST(RedSquirrelProcess, ACancelFlagStopsTheProgramAtOnce)
{
	std::atomic<bool> cancel{ false };
	std::thread canceller([&cancel] {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		cancel = true;
	});
	const auto started = std::chrono::steady_clock::now();
#ifdef _WIN32
	const ProcessResult result = RunProcess("ping", { "-n", "6", "127.0.0.1" }, {}, {}, std::chrono::seconds(30), {}, &cancel);
#else
	const ProcessResult result = RunProcess("sleep", { "5" }, {}, {}, std::chrono::seconds(30), {}, &cancel);
#endif
	const auto elapsed = std::chrono::steady_clock::now() - started;
	canceller.join();
	EXPECT_LT(elapsed, std::chrono::seconds(1));
	EXPECT_FALSE(result.Succeeded());
	EXPECT_FALSE(result.timedOut);
}

TEST(RedSquirrelProcess, ANullOrUnsetCancelFlagChangesNothing)
{
	std::atomic<bool> cancel{ false };
	const ProcessResult echoed = RunProcess("git", { "hash-object", "--stdin" }, std::filesystem::temp_directory_path(), "hello\n",
		std::chrono::seconds(30), {}, &cancel);
	EXPECT_TRUE(echoed.Succeeded());
	EXPECT_EQ(echoed.output, "ce013625030ba8dba906f756967f9e9ca394464a\n");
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

TEST_F(GitTest, ASubfolderOfARepositoryIsNotARepositoryRoot)
{
	EXPECT_TRUE(GitWorkspace(folder / "repo").IsRepository());
	EXPECT_FALSE(GitWorkspace(folder / "repo" / "motion").IsRepository());   // would show the enclosing repository's history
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

TEST_F(GitTest, AnApprovedDiffRunsThePreCommitHook)
{
	Write(".git/hooks/pre-commit", "#!/bin/sh\necho ran > .git/hook-ran\nexit 0\n");
	GitWorkspace workspace(folder / "repo");
	ASSERT_EQ(workspace.Apply(clampDiff).error, "");
	EXPECT_NE(Read(".git/hook-ran"), "");   // the commit was not made with --no-verify
}

TEST_F(GitTest, AFailingPreCommitHookIsReportedAndLeavesTheTreeAsItWas)
{
	Write(".git/hooks/pre-commit", "#!/bin/sh\necho ran > .git/hook-ran\necho hook refused >&2\nexit 1\n");
	GitWorkspace workspace(folder / "repo");
	const AppliedChange change = workspace.Apply(clampDiff);
	EXPECT_NE(change.error, "");   // a refused commit is an error, never a success
	EXPECT_NE(Read(".git/hook-ran"), "");
	EXPECT_TRUE(change.commit.empty());
	EXPECT_EQ(Read("motion/Axis.cpp").find("Clamp"), std::string::npos);
	EXPECT_TRUE(workspace.Uncommitted().empty());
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

TEST(GitCommands, FetchUsesTheNetworkAndPrunesRefsSoItIsNotOfferedAsReadOnly)
{
	CommandRegistry commands(CommandScope{ "repo", {} }, nullptr);
	AddGitCommands(commands, std::filesystem::path());
	const Command* fetch = commands.Find("fetch");
	ASSERT_NE(fetch, nullptr);
	EXPECT_EQ(fetch->tier, CommandTier::Change);
	const CommandResult refused = commands.Run("fetch", Json::object(), { "agent:test", CommandTier::Navigate, {}, {} });
	EXPECT_NE(refused.error.find("needs 'change' rights"), std::string::npos) << "a caller that may only read cannot fetch";

	// Hosts take readOnlyHint at its word and run such a tool without asking.
	McpServer server(commands);
	server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", "claude-code" } } } } } });
	const Json listed = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/list" } });
	bool found = false;
	for (const Json& tool : listed["result"]["tools"])
	{
		if (tool["name"] == "fetch")
		{
			found = true;
			EXPECT_EQ(tool["annotations"]["readOnlyHint"], false);
			EXPECT_EQ(tool["annotations"]["idempotentHint"], false);
		}
		else if (tool["name"] == "git_status" || tool["name"] == "list_branches" || tool["name"] == "branch_grep")
			EXPECT_EQ(tool["annotations"]["readOnlyHint"], true) << tool["name"];
	}
	EXPECT_TRUE(found);
	// Whatever changes refs or the network is not Navigate.
	for (const Command* command : commands.List("git"))
		if (command->name == "fetch" || command->name == "create_branch" || command->name == "apply_diff")
			EXPECT_NE(command->tier, CommandTier::Navigate) << command->name;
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

TEST_F(GitTest, BranchesAreSearchedReadAndComparedWithoutSwitching)
{
	Git({ "switch", "-q", "-c", "feature" });
	Write("motion/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n");
	Git({ "commit", "-q", "-am", "fix(motion): clamp" });
	Git({ "switch", "-q", "main" });   // the person works on main; feature is not checked out

	CommandRegistry commands(CommandScope{ "repo", folder / "repo" }, std::make_shared<ActivityLog>(folder / "activity"));
	AddGitCommands(commands, folder / "repo");
	const CommandCaller caller{ "mcp:claude", CommandTier::Navigate, {}, {} };
	EXPECT_EQ(commands.Run("branch_grep", { { "pattern", "Clamp" }, { "ref", "feature" } }, caller).text, "motion/Axis.cpp:3:\tDrive(Clamp(target));\n");
	EXPECT_EQ(commands.Run("branch_grep", { { "pattern", "Clamp" } }, caller).text, "No matches");   // main has no Clamp
	EXPECT_NE(commands.Run("branch_diff", { { "base", "main" }, { "head", "feature" } }, caller).text.find("+\tDrive(Clamp(target));"), std::string::npos);
	EXPECT_NE(commands.Run("branch_diff", { { "base", "main" }, { "head", "feature" }, { "stat", true } }, caller).text.find("1 file changed"), std::string::npos);
	EXPECT_EQ(commands.Run("branch_file", { { "path", "motion/Axis.cpp" }, { "ref", "feature" }, { "start_line", 3 }, { "end_line", 3 } }, caller).text,
		"3: \tDrive(Clamp(target));\n");
	EXPECT_NE(commands.Run("branch_grep", { { "pattern", "x" }, { "ref", "--output=/tmp/x" } }, caller).error, "");   // no options through refs
	EXPECT_NE(commands.Run("branch_file", { { "path", "../secret" }, { "ref", "feature" } }, caller).error, "");
	EXPECT_EQ(GitWorkspace(folder / "repo").CurrentBranch(), "main");
}

TEST_F(GitTest, AChangeCanBeLeftUncommittedForTheIdesOwnDiff)
{
	Write("notes.txt", "my own notes\n");
	Git({ "add", "notes.txt" });
	Git({ "commit", "-q", "-m", "chore: notes" });
	Write("notes.txt", "my own notes, being edited\n");   // the person's edit in another file does not block

	CommandRegistry commands(CommandScope{ "repo", folder / "repo" }, std::make_shared<ActivityLog>(folder / "activity"));
	AddGitCommands(commands, folder / "repo", [] { return std::string("working_tree"); });
	const CommandCaller flow{ "flow", CommandTier::Approve, {}, {} };
	const std::string before = Git({ "rev-parse", "HEAD" });
	const CommandResult applied = commands.Run("apply_diff", { { "diff", clampDiff } }, flow);
	ASSERT_EQ(applied.error, "");
	EXPECT_EQ(applied.data["mode"], "working_tree");
	EXPECT_EQ(applied.data["branch"], "main");
	EXPECT_NE(applied.text.find("Git Changes"), std::string::npos);
	EXPECT_EQ(Git({ "rev-parse", "HEAD" }), before);   // nothing committed
	EXPECT_NE(Read("motion/Axis.cpp").find("Drive(Clamp(target));"), std::string::npos);
	EXPECT_EQ(Read("notes.txt"), "my own notes, being edited\n");

	const CommandResult again = commands.Run("apply_diff", { { "diff", clampDiff } }, flow);   // Axis.cpp is now uncommitted
	EXPECT_NE(again.error.find("uncommitted edits in motion/Axis.cpp"), std::string::npos);
}

TEST_F(GitTest, ABranchDiffNeverStartsADiffDriverFromTheLocalConfig)
{
	const std::filesystem::path marker = folder / "driver_ran.txt";
	Write(".gitattributes", "*.cpp diff=evil\n");
	Git({ "config", "diff.evil.command", "echo ran > \"" + marker.generic_string() + "\"" });
	Git({ "config", "diff.evil.textconv", "echo converted >" });
	Git({ "switch", "-q", "-c", "feature" });
	Write("motion/Axis.cpp", "void Move(int target)\n{\n\tDrive(Clamp(target));\n}\n");
	Git({ "commit", "-q", "-am", "fix(motion): clamp" });
	Git({ "switch", "-q", "main" });

	CommandRegistry commands(CommandScope{ "repo", folder / "repo" }, std::make_shared<ActivityLog>(folder / "activity"));
	AddGitCommands(commands, folder / "repo");
	const CommandCaller caller{ "mcp:claude", CommandTier::Navigate, {}, {} };
	const CommandResult diff = commands.Run("branch_diff", { { "base", "main" }, { "head", "feature" } }, caller);
	EXPECT_NE(diff.text.find("+\tDrive(Clamp(target));"), std::string::npos) << diff.text;
	EXPECT_FALSE(std::filesystem::exists(marker));
}
