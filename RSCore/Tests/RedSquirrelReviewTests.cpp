#include <gtest/gtest.h>

#include <fstream>

#include "RSCore.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelGitRunCache.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelReviewBrief.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include "RedSquirrelGitRunCache.h"

using namespace redsquirrel;

namespace
{
	void Git(const std::filesystem::path& root, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, root);
		ASSERT_TRUE(result.Succeeded()) << result.errors;
	}

	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}
}

// The same git question asked twice at once runs once (the page's load and Copy to agent's packet); afterwards nothing is kept.
TEST(RedSquirrelReview, AnIdenticalGitQuestionAlreadyRunningIsJoinedNotStartedTwice)
{
	std::atomic<int> runs{ 0 };
	std::atomic<bool> started{ false };
	const std::vector<std::string> question = { "-c", "core.pager=", "diff", "main", "feature" };
	const auto slow = [&]
	{
		++runs;
		started.store(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
		return GitAnswer{ true, "the diff" };
	};
	GitAnswer first;
	std::thread leader([&] { first = JoinRunning("c:/repo", question, slow); });
	while (!started.load())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	const GitAnswer second = JoinRunning("c:/repo", question, slow);   // joins: waits for the running one
	leader.join();
	EXPECT_EQ(runs.load(), 1);
	EXPECT_TRUE(second.ok);
	EXPECT_EQ(second.text, "the diff");
	EXPECT_EQ(first.text, "the diff");
	// Nothing is kept: a question asked after it ended runs again, and another repository is another question.
	JoinRunning("c:/repo", question, slow);
	EXPECT_EQ(runs.load(), 2);
	started.store(false);
	std::thread other([&] { JoinRunning("c:/other", question, slow); });
	while (!started.load())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	JoinRunning("c:/repo", question, slow);
	other.join();
	EXPECT_EQ(runs.load(), 4);
}

TEST(RedSquirrelReview, ChangedLinesFollowTheHunksOfOneFile)
{
	const std::string diff = "+++ b/a.cpp\n@@ -3,0 +4,2 @@\n+x\n+y\n@@ -9 +11 @@\n-z\n+w\n+++ b/other.cpp\n@@ -1 +1 @@\n";
	EXPECT_EQ(ChangedLines(diff, "a.cpp"), (std::vector<std::pair<int, int>>{ { 4, 5 }, { 11, 11 } }));
	EXPECT_EQ(ChangedLines("+++ b/a.cpp\n@@ -5,2 +4,0 @@\n", "a.cpp"), (std::vector<std::pair<int, int>>{ { 4, 4 } }));   // removed lines
}

TEST(RedSquirrelReview, ABranchBecomesAChecklistOfTouchedFunctionsAndTheirCallers)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "motion" / "Axis.cpp", "void Move(int target)\n{\n}\n\nvoid Home()\n{\n\tMove(0);\n}\n\nvoid Park()\n{\n\tMove(5);\n}\n");
	Write(repo / ".redsquirrel" / "review.md", "Every move must check its limits.\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Write(repo / "motion" / "Axis.cpp", "void Move(int target)\n{\n\tClamp(target);\n}\n\nvoid Home()\n{\n\tMove(0);\n}\n\nvoid Park()\n{\n\tMove(5);\n}\n");
	Git(repo, { "commit", "-q", "-am", "fix(motion): clamp the target" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
		GraphQueries graph(core.GetDatabase(), 0.4);
		const ReviewReport report = BuildReview(graph, repository.id, repo);
		ASSERT_EQ(report.error, "");
		EXPECT_EQ(report.base, "main");
		EXPECT_EQ(report.branch, "feature");
		ASSERT_EQ(report.files.size(), 1u);
		EXPECT_EQ(report.files[0].added, 1);
		ASSERT_EQ(report.files[0].functions.size(), 1u);   // Move only; Home and Park are not changed
		EXPECT_EQ(report.files[0].functions[0].name, "Move");
		EXPECT_EQ(report.files[0].functions[0].callers.size(), 2u);   // Home and Park to check
		const std::string markdown = ReviewToMarkdown(report);
		EXPECT_NE(markdown.find("- [ ] `Move` (motion/Axis.cpp:1)"), std::string::npos);
		EXPECT_NE(markdown.find("still right for `Home`"), std::string::npos);
		EXPECT_NE(markdown.find("Every move must check its limits."), std::string::npos);
		EXPECT_NE(markdown.find("```rs-report\n{\"base\":\"main\""), std::string::npos);
		EXPECT_NE(BuildReview(graph, repository.id, repo, "no-such-branch").error, "");
	}
	RSCore::Instance().Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelReview, AFetchedBranchIsReviewedWithoutCheckingItOut)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review_head";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "Axis.cpp", "void Move(int target)\n{\n}\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Write(repo / "Axis.cpp", "void Move(int target)\n{\n}\n\nvoid Stop()\n{\n\tMove(0);\n}\n");
	Git(repo, { "commit", "-q", "-am", "feat: stop" });
	Git(repo, { "switch", "-q", "main" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
		GraphQueries graph(core.GetDatabase(), 0.4);
		const ReviewReport report = BuildReview(graph, repository.id, repo, "main", 8, "feature");
		ASSERT_EQ(report.error, "");
		EXPECT_EQ(report.branch, "feature");
		ASSERT_EQ(report.files.size(), 1u);
		ASSERT_EQ(report.files[0].functions.size(), 1u);   // Stop exists only on feature, read from there
		EXPECT_EQ(report.files[0].functions[0].name, "Stop");
		EXPECT_NE(BuildReview(graph, repository.id, repo, "main", 8, "-x").error, "");
	}
	RSCore::Instance().Stop();
	std::filesystem::remove_all(folder);
}

// The checks a reviewer looks at first, found without a model: a changed signature whose callers sit in
// files the change leaves alone, a new thread with no lock, no test touched.
TEST(RedSquirrelReview, ChecksFindAChangedSignatureANewThreadAndNoTest)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review_checks";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "Axis.cpp", "void Move(int target)\n{\n}\n\nvoid Start()\n{\n}\n");
	Write(repo / "Home.cpp", "void Move(int target);\n\nvoid Home()\n{\n\tMove(0);\n}\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Write(repo / "Axis.cpp", "void Move(int target, bool fast)\n{\n}\n\nvoid Start()\n{\n\tstd::thread worker([] {});\n\tworker.detach();\n}\n");
	Git(repo, { "commit", "-q", "-am", "feat(axis): move fast" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
		GraphQueries graph(core.GetDatabase(), 0.4);
		const ReviewReport report = BuildReview(graph, repository.id, repo);
		ASSERT_EQ(report.error, "");
		ASSERT_EQ(report.commits.size(), 1u);
		EXPECT_EQ(report.commits[0], "feat(axis): move fast");
		const auto has = [&](const std::string& words) {
			return std::any_of(report.checks.begin(), report.checks.end(), [&](const ReviewCheck& check) { return check.text.find(words) != std::string::npos; });
		};
		EXPECT_TRUE(has("Signature of `Move` changed; 1 caller in a file this change does not touch: Home.cpp:5"));
		EXPECT_TRUE(has("New thread in `Start`; check: no lock seen"));
		EXPECT_TRUE(has("No test touched."));
		EXPECT_FALSE(report.files[0].patch.empty());

		const std::string brief = ReviewBrief(report, { false, true });
		EXPECT_NE(brief.find("## Found by checks"), std::string::npos);
		EXPECT_NE(brief.find("```mermaid\nflowchart LR"), std::string::npos);
		EXPECT_NE(brief.find("## What to send back"), std::string::npos);
		EXPECT_EQ(brief.find("```diff"), std::string::npos);   // Small leaves the diff out
		const std::string full = ReviewBrief(report, { true, false });
		EXPECT_NE(full.find("```diff"), std::string::npos);
		EXPECT_EQ(full.find("## What to send back"), std::string::npos);
		EXPECT_NE(ReviewPage(report).find("## To look at"), std::string::npos);
		// For a reader who has never seen the code: what the repository is, and how to read the brief.
		ReviewReport described = report;
		described.about = "**demo** a small motion library";
		const std::string withAbout = ReviewBrief(described, { false, true });
		EXPECT_NE(withAbout.find("## The repository\n\n**demo** a small motion library"), std::string::npos);
		EXPECT_NE(withAbout.find("How to read this:"), std::string::npos);
	}
	RSCore::Instance().Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelReview, ThePullRequestFromTheStoredCopyGoesIntoTheBriefAndTheReviewFile)
{
	using namespace redsquirrel;
	ReviewReport report;
	report.branch = "story/1145";
	report.head = "abc1234";
	report.base = "master";
	report.pullRequest = "## Merge: PR 1174 Ensure max is not 0\n\n- [ ] Required reviewer: no vote yet\n";
	EXPECT_NE(ReviewBrief(report, { false, true }).find("## Merge: PR 1174"), std::string::npos);
	EXPECT_NE(ReviewToMarkdown(report).find("## Merge: PR 1174"), std::string::npos);
	report.pullRequest.clear();
	EXPECT_EQ(ReviewBrief(report, { false, true }).find("## Merge:"), std::string::npos) << "nothing when the copy has no PR for the branch";
}

// A local master that is one commit behind origin/master must not make that commit part of the branch.
TEST(RedSquirrelReview, TheRemoteTrackingBaseWinsOverAStaleLocalBranch)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review_remote";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "Axis.cpp", "void Move(int target)\n{\n}\n");
	Git(repo, { "init", "-q", "-b", "master" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Write(repo / "Axis.cpp", "void Move(int target)\n{\n\tClamp(target);\n}\n");
	Git(repo, { "commit", "-q", "-am", "Merged PR 1173" });
	Git(repo, { "update-ref", "refs/remotes/origin/master", "HEAD" });
	Git(repo, { "switch", "-q", "-c", "feature" });
	Git(repo, { "branch", "-q", "-f", "master", "HEAD~1" });   // the local master is behind

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore::Instance().Start(settings);
	{
		RSCore& core = RSCore::Instance();
		const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
		IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
		GraphQueries graph(core.GetDatabase(), 0.4);
		for (const std::string& given : { std::string(), std::string("master") })
		{
			const ReviewReport none = BuildReview(graph, repository.id, repo, given);
			ASSERT_EQ(none.error, "");
			EXPECT_EQ(none.base, "origin/master");
			EXPECT_FALSE(none.baseSha.empty());
			EXPECT_TRUE(none.commits.empty());
			EXPECT_TRUE(none.files.empty());
		}
		EXPECT_EQ(GitStatus(repo).Read().base, "origin/master");

		Write(repo / "Axis.cpp", "void Move(int target)\n{\n\tClamp(target);\n\tLog(target);\n}\n");
		Git(repo, { "commit", "-q", "-am", "feat(motion): log the target" });
		const ReviewReport own = BuildReview(graph, repository.id, repo, "master");
		ASSERT_EQ(own.error, "");
		ASSERT_EQ(own.commits.size(), 1u);
		EXPECT_EQ(own.commits[0], "feat(motion): log the target");
		EXPECT_EQ(own.files.size(), 1u);
	}
	RSCore::Instance().Stop();
	std::filesystem::remove_all(folder);
}

// A function-level finding is the branch's only when the function is new or the change took it over the limit.
TEST(RedSquirrelReview, FunctionFindingsOfTheBaseAreNotTheBranchsOwn)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review_function_findings";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	const auto function = [](const std::string& name, int lines)
	{
		std::string text = "void " + name + "()\n{\n";
		for (int line = 0; line < lines; ++line)
			text += "\tStep();\n";
		return text + "}\n\n";
	};
	Write(repo / "Axis.cpp", function("Big", 90) + function("Mid", 70));
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	const std::vector<std::string> checks = StaticChecksUpTo(3);
	const std::set<std::string> keys = FunctionFindingsAtBase(repo, "main", "Axis.cpp", checks, nullptr);
	EXPECT_EQ(keys.count("long-function|Axis.cpp|Big"), 1u);   // over the limit before the branch
	EXPECT_EQ(keys.count("long-function|Axis.cpp|Mid"), 0u);   // would be the branch's if it crossed
	EXPECT_TRUE(FunctionFindingsAtBase(repo, "main", "New.cpp", checks, nullptr).empty());   // a new file: every function is new
	EXPECT_TRUE(IsFunctionFinding("complexity"));
	EXPECT_FALSE(IsFunctionFinding("deep-nesting"));
	std::filesystem::remove_all(folder);
}

// Many files of a revision come in one short-lived cat-file process, byte for byte as `git show` prints them.
TEST(RedSquirrelReview, ShowFilesAtReadsRevisionFilesInOneProcessAndLeavesNothingOpen)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_review_show_files";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "src" / "A.cpp", "void A()\r\n{\r\n}\r\n");
	Write(repo / "src" / "B.cpp", "void B()\n{\n}\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "config", "core.autocrlf", "false" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });

	const std::shared_ptr<GitService> service = GitServiceFor(repo);
	const std::uint64_t before = service->SpawnCount();
	GitRunCache cache;
	const std::map<std::string, ShownFile> shown = ShowFilesAt(repo, { { "HEAD", "src/A.cpp" }, { "main", "src/B.cpp" }, { "HEAD", "src/None.cpp" }, { "HEAD", "src/A.cpp" } }, &cache);
	ASSERT_EQ(shown.size(), 3u);   // the duplicate is one
	ASSERT_TRUE(shown.at("HEAD:src/A.cpp").ok);
	EXPECT_EQ(shown.at("HEAD:src/A.cpp").text, "void A()\r\n{\r\n}\r\n");   // CRLF kept
	EXPECT_EQ(shown.at("main:src/B.cpp").text, "void B()\n{\n}\n");
	EXPECT_FALSE(shown.at("HEAD:src/None.cpp").ok);
	EXPECT_EQ(service->SpawnCount() - before, 1u);   // one process for the three
	EXPECT_EQ(service->CatFileStartCount(), 0u);
	// The answers wait in the run cache under the key of the plain `git show`: asking again reads nothing.
	EXPECT_TRUE(cache.Has({ "-c", "core.pager=", "-c", "core.quotePath=false", "show", "HEAD:src/A.cpp" }));
	EXPECT_TRUE(ShowFilesAt(repo, { { "HEAD", "src/A.cpp" }, { "main", "src/B.cpp" } }, &cache).empty());
	EXPECT_EQ(service->SpawnCount() - before, 1u);
	// Git is the oracle.
	const ProcessResult oracle = RunProcess("git", { "show", "main:src/B.cpp" }, repo);
	EXPECT_EQ(shown.at("main:src/B.cpp").text, oracle.output);
	// Nothing stays open: the temp repository can be removed (a long-lived process held it on Windows).
	std::error_code error;
	std::filesystem::remove_all(folder, error);
	EXPECT_FALSE(error) << error.message();
	EXPECT_FALSE(std::filesystem::exists(folder));
}
