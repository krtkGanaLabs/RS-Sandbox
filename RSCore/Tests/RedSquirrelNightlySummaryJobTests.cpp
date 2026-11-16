#include <gtest/gtest.h>

#include <filesystem>

#include "RedSquirrelNightlySummaryJob.h"
#include "RedSquirrelTriageDemo.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_summaryjob_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
			std::filesystem::create_directories(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};
}

TEST(NightlySummaryJob, ReadsTheSeededNightInSixReadStepsAndKeepsTheResult)
{
	Folder folder;
	TriageDemoCommits commits;
	commits.green = "aaaaaaa000";
	commits.failed = "bbbbbbb111";
	ASSERT_EQ(TriageWriteDemoReports(folder.path / "nightly", commits), "");
	NightlySummaryJobConfig config;
	config.dataFolder = folder.path / "data";
	config.storeRoot = folder.path / "nightly";
	config.repositoryName = "demo";
	const NightlySummaryJobHandle handle = MakeNightlySummaryJob(config);
	ASSERT_EQ(handle.error, "");
	handle.run->Advance();
	const AgentJobMeta meta = handle.run->Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_EQ(meta.kind, "review");
	EXPECT_EQ(meta.title, "Nightly summary 2026-11-16 02:30");
	EXPECT_EQ(meta.budget.tokensUsed, 0);
	EXPECT_EQ(meta.budget.stepsUsed, 7);   // six steps and "Collect findings": within the Review budget of 8

	std::vector<std::string> tools;
	for (const AgentJobEntry& row : handle.run->Journal())
	{
		EXPECT_EQ(row.model, "rules") << row.step;
		if (row.IsToolCall())
		{
			tools.push_back(row.tool);
			EXPECT_EQ(row.cls, "read");
			EXPECT_EQ(row.outcome, "allowed");
		}
	}
	EXPECT_EQ(tools, (std::vector<std::string>{ "nightly.report", "triage.group", "nightly.history", "nightly.timings", "git.log", "summary.write" }));

	const std::shared_ptr<const NightlySummary> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->Headline(), "4 failures in 3 groups");
	EXPECT_EQ(result->newFailures.size(), 3u);
	EXPECT_EQ(result->FlakyCount(), 1);
	EXPECT_EQ(result->commitsInRange, -1);   // no repository: the commits are not known

	const std::shared_ptr<const NightlySummary> saved = NightlySummaryJobLoadResult(config.dataFolder, handle.id);
	ASSERT_NE(saved, nullptr);
	EXPECT_EQ(saved->Markdown(), result->Markdown());
}

TEST(NightlySummaryJob, APassedReportCanBeSummarizedAndAMissingOneCannot)
{
	Folder folder;
	NightlySummaryJobConfig config;
	config.dataFolder = folder.path / "data";
	config.storeRoot = folder.path / "nightly";
	EXPECT_NE(MakeNightlySummaryJob(config).error.find("no Nightly report"), std::string::npos);
	TriageDemoCommits commits;
	commits.green = "a";
	commits.failed = "b";
	ASSERT_EQ(TriageWriteDemoReports(config.storeRoot, commits), "");
	config.reportSeq = 3;   // 11-14 passed
	const NightlySummaryJobHandle handle = MakeNightlySummaryJob(config);
	ASSERT_EQ(handle.error, "");
	handle.run->Advance();
	const std::shared_ptr<const NightlySummary> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->Headline(), "Green");
	EXPECT_EQ(result->fixed.size(), 1u);
	EXPECT_EQ(result->commitsInRange, 0);   // the same commit as the night before
	config.reportSeq = 999;
	EXPECT_NE(MakeNightlySummaryJob(config).error.find("number 999"), std::string::npos);
}
