// FROZEN acceptance tests for the focus (docs/design/RedSquirrel_Focus.md). Helpers must not edit this file.
// Git itself is the oracle: expected values come from plain git commands, never from RedSquirrel code.
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <sstream>

#include "RedSquirrelFocus.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	std::string GitText(const std::filesystem::path& root, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, root);
		EXPECT_TRUE(result.Succeeded()) << result.errors;
		return result.output;
	}
	void Git(const std::filesystem::path& root, const std::vector<std::string>& arguments) { GitText(root, arguments); }
	std::vector<std::string> Lines(const std::string& text)
	{
		std::vector<std::string> lines;
		std::istringstream stream(text);
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (!line.empty())
				lines.push_back(line);
		}
		return lines;
	}
	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}
	void Commit(const std::filesystem::path& repo, const std::string& file, const std::string& text, const std::string& message)
	{
		Write(repo / file, text);
		Git(repo, { "add", "." });
		Git(repo, { "commit", "-q", "-m", message });
	}

	// Shaped like the real repository: origin/master one squash commit ahead of local master;
	// "story/1114-mine" checked out with 2 own commits; "bugfix/1174-empty" made from origin/master with none;
	// "story/1031-old" with 1 own commit from the old master; 30 more branches.
	std::filesystem::path MakeRepo(const std::string& name)
	{
		const std::filesystem::path repo = std::filesystem::temp_directory_path() / ("redsquirrel_focus_" + name);
		std::filesystem::remove_all(repo);
		std::filesystem::create_directories(repo);
		Git(repo, { "init", "-q", "-b", "master" });
		Git(repo, { "config", "user.name", "Test" });
		Git(repo, { "config", "user.email", "test@example.com" });
		Commit(repo, "src/Axis.cpp", "void Move(int target)\n{\n}\n", "chore: start");
		Git(repo, { "switch", "-q", "-c", "story/1031-old" });
		Commit(repo, "src/Old.cpp", "int Old() { return 1; }\n", "feat(old): add Old");
		Git(repo, { "switch", "-q", "master" });
		Commit(repo, "src/Calc.cpp", "void Calc()\n{\n\tErase();\n}\n", "Merged PR 1173: Remove Erase button");
		Git(repo, { "update-ref", "refs/remotes/origin/master", "HEAD" });
		Git(repo, { "branch", "-q", "bugfix/1174-empty", "origin/master" });
		Git(repo, { "switch", "-q", "-c", "story/1114-mine", "origin/master" });
		Commit(repo, "src/Axis.cpp", "void Move(int target)\n{\n\tRetrigger(target);\n}\n", "feat(axis): retrigger");
		Commit(repo, "tests/AxisTests.cpp", "TEST(Axis, Retrigger) {}\n", "test(axis): retrigger");
		for (int index = 0; index < 30; ++index)
			Git(repo, { "branch", "-q", "story/9" + std::to_string(index) + "-filler", "master" });
		Git(repo, { "branch", "-q", "-f", "master", "master~1" });   // local master is now stale (behind origin/master)
		return repo;
	}

	std::vector<std::string> OracleFiles(const std::filesystem::path& repo, const std::string& base, const std::string& branch)
	{
		std::vector<std::string> files = Lines(GitText(repo, { "diff", "--name-only", base + "..." + branch }));
		std::sort(files.begin(), files.end());
		return files;
	}
	std::vector<std::string> OracleSubjects(const std::filesystem::path& repo, const std::string& base, const std::string& branch)
	{
		return Lines(GitText(repo, { "log", "--format=%s", base + ".." + branch }));
	}
	std::vector<std::string> Subjects(const FocusData& data)
	{
		std::vector<std::string> subjects;
		for (const FocusCommit& commit : data.commits)
			subjects.push_back(commit.subject);
		return subjects;
	}
}

TEST(RedSquirrelFocus, OpeningARepositoryStartsWithNothingSelected)
{
	const std::filesystem::path repo = MakeRepo("open");
	FocusState focus(repo);
	EXPECT_EQ(focus.Current().kind, FocusKind::Repo);
	EXPECT_EQ(focus.Current().repoName, repo.filename().string());
	EXPECT_TRUE(focus.Current().branch.empty());
	EXPECT_TRUE(focus.Current().files.empty());
	EXPECT_EQ(focus.Current().version, 1u);
}

TEST(RedSquirrelFocus, TheBaseIsTheRemoteTrackingBranchWhenItExists)
{
	const std::filesystem::path repo = MakeRepo("base");
	EXPECT_EQ(ResolveFocusBase(repo, "master"), "origin/master");
	Git(repo, { "update-ref", "-d", "refs/remotes/origin/master" });
	EXPECT_EQ(ResolveFocusBase(repo, "master"), "master");
	EXPECT_EQ(ResolveFocusBase(repo, "no-such-branch"), "");
}

TEST(RedSquirrelFocus, TheCheckedOutBranchShowsExactlyItsOwnCommitsAndFiles)
{
	const std::filesystem::path repo = MakeRepo("mine");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("story/1114-mine"));
	const FocusData& data = focus.Current();
	EXPECT_EQ(data.kind, FocusKind::Branch);
	EXPECT_EQ(data.branch, "story/1114-mine");
	EXPECT_TRUE(data.checkedOut);
	EXPECT_EQ(data.base, "origin/master");
	EXPECT_EQ(data.files, OracleFiles(repo, "origin/master", "story/1114-mine"));
	EXPECT_EQ(Subjects(data), OracleSubjects(repo, "origin/master", "story/1114-mine"));
	EXPECT_EQ(data.commits.size(), 2u);
	EXPECT_EQ(data.workItemId, 1114);
	EXPECT_EQ(data.baseSha, Lines(GitText(repo, { "rev-parse", "--short", "origin/master" })).front());
	EXPECT_EQ(data.branchSha, Lines(GitText(repo, { "rev-parse", "--short", "story/1114-mine" })).front());
}

TEST(RedSquirrelFocus, ABranchWithoutOwnCommitsHasNoneEvenWhenTheLocalMasterIsStale)
{
	const std::filesystem::path repo = MakeRepo("empty");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("bugfix/1174-empty"));
	const FocusData& data = focus.Current();
	EXPECT_TRUE(data.commits.empty());   // "Merged PR 1173" is in origin/master, so it is not the branch's own
	EXPECT_TRUE(data.files.empty());
	EXPECT_FALSE(data.checkedOut);
	EXPECT_EQ(data.workItemId, 1174);
}

TEST(RedSquirrelFocus, AnOlderBranchListsOnlyItsOwnCommit)
{
	const std::filesystem::path repo = MakeRepo("old");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("story/1031-old"));
	EXPECT_EQ(focus.Current().files, OracleFiles(repo, "origin/master", "story/1031-old"));
	EXPECT_EQ(Subjects(focus.Current()), OracleSubjects(repo, "origin/master", "story/1031-old"));
	EXPECT_EQ(focus.Current().commits.size(), 1u);
}

TEST(RedSquirrelFocus, APullRequestFocusIsItsSourceBranchAgainstItsTarget)
{
	const std::filesystem::path repo = MakeRepo("pr");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectPullRequest(1201, "story/1114-mine", "master"));
	const FocusData& data = focus.Current();
	EXPECT_EQ(data.kind, FocusKind::PullRequest);
	EXPECT_EQ(data.pullRequest, 1201);
	EXPECT_EQ(data.branch, "story/1114-mine");
	EXPECT_EQ(data.base, "origin/master");
	EXPECT_EQ(data.files, OracleFiles(repo, "origin/master", "story/1114-mine"));
}

TEST(RedSquirrelFocus, SelectingAMissingBranchKeepsTheFocus)
{
	const std::filesystem::path repo = MakeRepo("missing");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("story/1114-mine"));
	const std::uint64_t version = focus.Current().version;
	EXPECT_FALSE(focus.SelectBranch("story/does-not-exist"));
	EXPECT_FALSE(focus.SelectPullRequest(7, "story/does-not-exist", "master"));
	EXPECT_EQ(focus.Current().branch, "story/1114-mine");
	EXPECT_EQ(focus.Current().version, version);
}

TEST(RedSquirrelFocus, ClearGoesBackToTheRepository)
{
	const std::filesystem::path repo = MakeRepo("clear");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectPullRequest(1201, "story/1114-mine", "master"));
	const std::uint64_t version = focus.Current().version;
	focus.Clear();
	EXPECT_EQ(focus.Current().kind, FocusKind::Repo);
	EXPECT_TRUE(focus.Current().branch.empty());
	EXPECT_EQ(focus.Current().pullRequest, 0);
	EXPECT_TRUE(focus.Current().files.empty());
	EXPECT_GT(focus.Current().version, version);
}

TEST(RedSquirrelFocus, RefreshPicksUpANewCommitAndOnlyThenChangesTheVersion)
{
	const std::filesystem::path repo = MakeRepo("refresh");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("story/1114-mine"));
	const std::uint64_t version = focus.Current().version;
	EXPECT_FALSE(focus.Refresh());
	EXPECT_EQ(focus.Current().version, version);
	Commit(repo, "src/Drive.cpp", "void Run() {}\n", "feat(drive): run");
	EXPECT_TRUE(focus.Refresh());
	EXPECT_GT(focus.Current().version, version);
	EXPECT_EQ(focus.Current().commits.size(), 3u);
	EXPECT_EQ(focus.Current().files, OracleFiles(repo, "origin/master", "story/1114-mine"));
}

TEST(RedSquirrelFocus, RefreshNoticesACheckoutDoneOutsideTheApp)
{
	const std::filesystem::path repo = MakeRepo("checkout");
	FocusState focus(repo);
	ASSERT_TRUE(focus.SelectBranch("bugfix/1174-empty"));
	EXPECT_FALSE(focus.Current().checkedOut);
	Git(repo, { "switch", "-q", "bugfix/1174-empty" });
	EXPECT_TRUE(focus.Refresh());
	EXPECT_TRUE(focus.Current().checkedOut);
	EXPECT_EQ(focus.Current().branch, "bugfix/1174-empty");   // a checkout never changes the focus
}

TEST(RedSquirrelFocus, TheSameSelectionGivesTheSameData)
{
	const std::filesystem::path repo = MakeRepo("same");
	FocusState first(repo);
	FocusState second(repo);
	ASSERT_TRUE(first.SelectBranch("story/1114-mine"));
	ASSERT_TRUE(second.SelectBranch("story/1114-mine"));
	EXPECT_EQ(first.Current().files, second.Current().files);
	EXPECT_EQ(Subjects(first.Current()), Subjects(second.Current()));
	EXPECT_EQ(first.Current().baseSha, second.Current().baseSha);
	EXPECT_EQ(first.Current().mergeBase, second.Current().mergeBase);
}

TEST(RedSquirrelFocus, TheWorkItemComesFromTheBranchName)
{
	EXPECT_EQ(WorkItemFromBranch("bugfix/1174-nodeprocess-does-not-update"), 1174);
	EXPECT_EQ(WorkItemFromBranch("story/68-axis"), 68);
	EXPECT_EQ(WorkItemFromBranch("origin/story/1114-mine"), 1114);
	EXPECT_EQ(WorkItemFromBranch("master"), 0);
	EXPECT_EQ(WorkItemFromBranch("feature/redsquirrel-hook"), 0);
	EXPECT_EQ(WorkItemFromBranch("MultiAxisRetrigger_Backup"), 0);
}
