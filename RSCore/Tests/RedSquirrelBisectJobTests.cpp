#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelBisectJob.h"
#include "RedSquirrelFixtureCache.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_bisectjob_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
			std::filesystem::create_directories(path / "repo");
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};

	const char* const kNoGit = "git is not available";

	// A repository with one commit and the stub range of 10 commits on "stub/bisect-range" in it, built once per process and copied
	// (the range needs a git process per commit); kNoGit as the error when git is not there. The shas of the range stay the same in every copy.
	BisectSeed SeededRepository(const Folder& folder)
	{
		testing_support::FixtureCopy("bisectjob-stub-range-10", [](const std::filesystem::path& template_)
			{
				const std::filesystem::path repo = template_ / "repo";
				std::filesystem::create_directories(repo);
				std::ofstream seedFile(template_ / "seed.txt", std::ios::binary);
				if (!AgentGit(repo, { "init", "-q" }).ok)
				{
					seedFile << "error\n" << kNoGit << "\n";
					return;
				}
				{
					std::ofstream file(repo / "README.md");
					file << "base\n";
				}
				AgentGit(repo, { "add", "--", "README.md" });
				if (!AgentGit(repo, { "-c", "user.name=T", "-c", "user.email=t@example.com", "commit", "-q", "-m", "chore: base" }).ok)
				{
					seedFile << "error\n" << kNoGit << "\n";
					return;
				}
				const BisectSeed made = BisectSeedStubRange(template_ / "data", repo, "HEAD", "stub/bisect-range", 10);
				seedFile << (made.error.empty() ? "ok" : "error") << "\n" << (made.error.empty() ? made.base : made.error) << "\n";
				for (const std::string& sha : made.shas)
					seedFile << sha << "\n";
			}, folder.path);
		std::ifstream seedFile(folder.path / "seed.txt", std::ios::binary);
		BisectSeed seed;
		seed.branch = "stub/bisect-range";
		std::string state;
		std::string line;
		std::getline(seedFile, state);
		std::getline(seedFile, line);
		if (state != "ok")
		{
			seed.error = line;
			return seed;
		}
		seed.base = line;
		while (std::getline(seedFile, line))
			if (!line.empty())
				seed.shas.push_back(line);
		return seed;
	}

	BisectJobHandle RunJob(const Folder& folder, const BisectScript& script, const std::string& good, const std::string& bad, const std::string& test = "Axis.Retrigger")
	{
		BisectJobConfig config;
		config.dataFolder = folder.path / "data";
		config.repoRoot = folder.path / "repo";
		config.repositoryName = "demo";
		config.good = good;
		config.bad = bad;
		config.test = test;
		config.executor = BisectScriptedExecutor(script);
		BisectJobHandle handle = MakeBisectJob(config);
		if (handle.error.empty())
			handle.run->Advance();
		return handle;
	}
}

#define REQUIRE_GIT_SEED(folder, seed) \
	const BisectSeed seed = SeededRepository(folder); \
	if (seed.error == kNoGit) GTEST_SKIP() << kNoGit; \
	ASSERT_EQ(seed.error, "");

TEST(BisectJob, FindsTheFirstBadCommitSkippingTheOneThatDoesNotBuild)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	ASSERT_EQ(seed.shas.size(), 10u);
	const AgentUserState before = AgentReadUserState(folder.path / "repo");
	const BisectJobHandle handle = RunJob(folder, BisectScript{ 7, 5 }, seed.base, "stub/bisect-range");
	ASSERT_EQ(handle.error, "");
	const AgentJobMeta meta = handle.run->Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_EQ(meta.kind, "review");
	EXPECT_EQ(meta.title, "Bisect Axis.Retrigger");
	EXPECT_EQ(meta.budget.tokensUsed, 0);
	EXPECT_EQ(meta.budget.stepsUsed, 5);   // four steps and "Collect findings"

	const std::shared_ptr<const BisectResult> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->end, BisectEnd::FirstBad);
	EXPECT_EQ(result->range.size(), 10u);
	ASSERT_NE(result->FirstBadCommit(), nullptr);
	EXPECT_EQ(result->FirstBadCommit()->sha, seed.shas[6]);
	EXPECT_EQ(result->FirstBadCommit()->subject, "feat(stub): bisect change 7");
	EXPECT_EQ(result->FirstBadCommit()->files, (std::vector<std::string>{ "src/BisectStub.cpp" }));
	EXPECT_EQ(result->steps, 4);
	EXPECT_EQ(result->budget, 6);
	EXPECT_TRUE(result->BudgetOk());
	EXPECT_EQ(result->Skipped(), 1);
	EXPECT_EQ(result->Walk(), "5:skip 6:good 8:bad 7:bad");
	EXPECT_EQ(result->tries.size(), 6u);   // two ends and four probes

	std::vector<std::string> tools;
	for (const AgentJobEntry& row : handle.run->Journal())
		if (row.IsToolCall())
		{
			tools.push_back(row.tool);
			EXPECT_EQ(row.cls, "read");
			EXPECT_EQ(row.outcome, "allowed");
		}
	EXPECT_EQ(tools, (std::vector<std::string>{ "git.log", "bisect.check", "bisect.check", "bisect.check", "bisect.check", "bisect.check", "bisect.check", "bisect.summary" }));

	// Your repository: same branch, same HEAD, same status, no agent branch, and the job's worktree is gone.
	EXPECT_TRUE(handle.UserStateUnchanged());
	EXPECT_TRUE(handle.WorktreeRemoved());
	EXPECT_EQ(AgentReadUserState(folder.path / "repo"), before);
	EXPECT_FALSE(AgentGit(folder.path / "repo", { "show-ref", "--verify", "--quiet", "refs/heads/agent/bisect" }).ok);
	const AgentGitRun worktrees = AgentGit(folder.path / "repo", { "worktree", "list", "--porcelain" });
	EXPECT_EQ(worktrees.output.find("worktree ", 1), std::string::npos) << worktrees.output;   // only your own folder is listed
	EXPECT_NE(BisectJobLoadResult(folder.path / "data", handle.id), nullptr);
}

TEST(BisectJob, StopsWithNeedsYouWhenTheCommitNamedGoodFails)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	const BisectJobHandle handle = RunJob(folder, BisectScript{ 7, 5 }, seed.shas[6], "stub/bisect-range");
	ASSERT_EQ(handle.error, "");
	const std::shared_ptr<const BisectResult> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->end, BisectEnd::GoodNotGood);
	EXPECT_EQ(result->steps, 0);
	EXPECT_EQ(result->problem, BisectGoodNotGoodText("feat(stub): bisect change 7"));
	EXPECT_EQ(result->FirstBadCommit(), nullptr);
	EXPECT_TRUE(handle.WorktreeRemoved());
	EXPECT_TRUE(handle.UserStateUnchanged());
}

TEST(BisectJob, StopsWithNeedsYouWhenTheCommitNamedBadPasses)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	const BisectJobHandle handle = RunJob(folder, BisectScript{ 7, 5 }, seed.base, seed.shas[5]);
	const std::shared_ptr<const BisectResult> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->end, BisectEnd::BadNotBad);
	EXPECT_EQ(result->steps, 0);
	EXPECT_EQ(result->problem, BisectBadNotBadText("feat(stub): bisect change 6"));
}

TEST(BisectJob, ABadRefOrAnEmptyRangeNeedsYouAndMakesNoWorktree)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	const BisectJobHandle missing = RunJob(folder, BisectScript{}, "no-such-ref", "stub/bisect-range");
	ASSERT_NE(missing.Result(), nullptr);
	EXPECT_EQ(missing.Result()->end, BisectEnd::CannotRun);
	const BisectJobHandle reversed = RunJob(folder, BisectScript{}, "stub/bisect-range", seed.base);
	ASSERT_NE(reversed.Result(), nullptr);
	EXPECT_EQ(reversed.Result()->end, BisectEnd::EmptyRange);
	EXPECT_TRUE(reversed.WorktreeRemoved());
}

TEST(BisectJob, TheToolsExecutorStopsWhereBuildAndTestsAreNotConnected)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	BisectJobConfig config;
	config.dataFolder = folder.path / "data";
	config.repoRoot = folder.path / "repo";
	config.good = seed.base;
	config.bad = "stub/bisect-range";
	config.test = "Axis.Retrigger";
	config.executor = BisectToolsExecutor(AgentToolBackend(), config.repoRoot);
	const BisectJobHandle handle = MakeBisectJob(config);
	ASSERT_EQ(handle.error, "");
	handle.run->Advance();
	ASSERT_NE(handle.Result(), nullptr);
	EXPECT_EQ(handle.Result()->end, BisectEnd::CannotRun);
	EXPECT_NE(handle.Result()->problem.find("not connected"), std::string::npos) << handle.Result()->problem;
}

TEST(BisectJob, TheToolsExecutorReadsPassedAndFailedFromTestsRun)
{
	Folder folder;
	REQUIRE_GIT_SEED(folder, seed);
	AgentToolBackend backend;
	backend.bodies["build"] = [](const AgentToolCall&) { return ToolResult{ "ok", false }; };
	backend.bodies["tests.run"] = [](const AgentToolCall& call)
	{
		// The scripted truth, read from the worktree the tool was given.
		return ToolResult{ BisectStubNumber(call.sandbox.root) >= 4 ? "failed: Axis.Retrigger" : "passed: Axis.Retrigger", false };
	};
	BisectJobConfig config;
	config.dataFolder = folder.path / "data";
	config.repoRoot = folder.path / "repo";
	config.good = seed.base;
	config.bad = "stub/bisect-range";
	config.test = "Axis.Retrigger";
	config.executor = BisectToolsExecutor(backend, config.repoRoot);
	const BisectJobHandle handle = MakeBisectJob(config);
	handle.run->Advance();
	ASSERT_NE(handle.Result(), nullptr);
	EXPECT_EQ(handle.Result()->end, BisectEnd::FirstBad);
	EXPECT_EQ(handle.Result()->FirstBadCommit()->subject, "feat(stub): bisect change 4");
	EXPECT_TRUE(handle.Result()->BudgetOk());
}

TEST(BisectJob, RefusesAnEmptyOrUnsafeTestFilter)
{
	BisectJobConfig config;
	config.repoRoot = std::filesystem::temp_directory_path();
	config.good = "a";
	config.bad = "b";
	config.test = "Axis.A; rm -rf /";
	EXPECT_NE(MakeBisectJob(config).error, "");
	config.test = "";
	EXPECT_NE(MakeBisectJob(config).error, "");
	EXPECT_EQ(BisectJobTitle("Axis.A"), "Bisect Axis.A");
}
