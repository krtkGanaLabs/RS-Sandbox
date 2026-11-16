#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>

#include "RedSquirrelTriageDemo.h"
#include "RedSquirrelTriageJob.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_triagejob_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
			std::filesystem::create_directories(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};
}

TEST(TriageJob, ReadsTheSeededNightInSixReadStepsAndKeepsOneFindingPerGroup)
{
	Folder folder;
	TriageDemoCommits commits;
	commits.green = "aaaaaaa000";
	commits.failed = "bbbbbbb111";
	ASSERT_EQ(TriageWriteDemoReports(folder.path / "nightly", commits), "");
	TriageJobConfig config;
	config.dataFolder = folder.path / "data";
	config.storeRoot = folder.path / "nightly";
	config.repositoryName = "demo";
	const TriageJobHandle handle = MakeTriageJob(config);
	ASSERT_EQ(handle.error, "");
	handle.run->Advance();
	const AgentJobMeta meta = handle.run->Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_EQ(meta.kind, "review");
	EXPECT_EQ(meta.title, "Triage Nightly 2026-11-16 02:30");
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
	EXPECT_EQ(tools, (std::vector<std::string>{ "nightly.report", "nightly.log", "triage.group", "nightly.history", "git.log", "triage.draft" }));

	const std::shared_ptr<const TriageResult> result = handle.Result();
	ASSERT_NE(result, nullptr);
	EXPECT_EQ(result->failures, 4);
	ASSERT_EQ(result->groups.size(), 3u);
	EXPECT_EQ(result->FlakyCount(), 1);
	EXPECT_EQ(result->groups[2].FlakyLabel(), "flaky, seen 2 of 5");
	EXPECT_EQ(result->commitsScanned, 0);   // the demo commits are not in a repository: git finds none and the groups have no suspects
	EXPECT_EQ(handle.run->Findings().size(), 3u);

	const std::shared_ptr<const TriageResult> saved = TriageJobLoadResult(config.dataFolder, handle.id);
	ASSERT_NE(saved, nullptr);
	EXPECT_EQ(saved->groups.size(), 3u);
	EXPECT_EQ(saved->groups[0].draft, result->groups[0].draft);
}

TEST(TriageJob, AReportThatPassedOrIsMissingCannotBeTriaged)
{
	Folder folder;
	TriageJobConfig config;
	config.dataFolder = folder.path / "data";
	config.storeRoot = folder.path / "nightly";
	EXPECT_NE(MakeTriageJob(config).error.find("no Nightly report"), std::string::npos);
	TriageDemoCommits commits;
	commits.green = "a";
	commits.failed = "b";
	ASSERT_EQ(TriageWriteDemoReports(config.storeRoot, commits), "");
	EXPECT_EQ(TriageReportProblem(config.storeRoot, 0), "");   // the newest failed
	const std::vector<NightlyReport> kept = NightlyStore(config.storeRoot).Load();
	config.reportSeq = kept[1].seq;   // 11-15 passed
	EXPECT_NE(MakeTriageJob(config).error.find("no failed test"), std::string::npos);
	config.reportSeq = 999;
	EXPECT_NE(MakeTriageJob(config).error.find("number 999"), std::string::npos);
}
