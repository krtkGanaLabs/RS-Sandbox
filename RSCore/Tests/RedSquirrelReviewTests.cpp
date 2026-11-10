#include <gtest/gtest.h>

#include <fstream>

#include "RSCore.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelReviewBrief.h"
#include <algorithm>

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
