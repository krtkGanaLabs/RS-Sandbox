#include <gtest/gtest.h>

#include <fstream>

#include "RSCore.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"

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
