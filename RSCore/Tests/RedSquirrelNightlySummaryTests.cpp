#include <gtest/gtest.h>

#include <filesystem>

#include "RedSquirrelNightly.h"
#include "RedSquirrelNightlySummary.h"
#include "RedSquirrelTriage.h"
#include "RedSquirrelTriageDemo.h"
#include "RedSquirrelTriageSources.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_nightlysummary_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
			std::filesystem::create_directories(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};

	// A report in memory: suites hold the failed names; seconds per suite.
	NightlyReport Night(const std::string& started, const std::string& commit, std::vector<std::pair<std::string, std::vector<std::string>>> suites, double seconds = 0.4)
	{
		NightlyReport report;
		report.started = started;
		report.commit = commit;
		report.overall = kNightlyPassed;
		for (auto& [name, failedNames] : suites)
		{
			NightlySuiteReport suite;
			suite.name = name;
			suite.passed = 3;
			suite.failed = static_cast<int>(failedNames.size());
			suite.seconds = seconds;
			suite.failedNames = failedNames;
			for (const std::string& test : failedNames)
				report.failed.push_back({ name, test });
			if (!failedNames.empty())
				report.overall = kNightlyFailed;
			report.suites.push_back(std::move(suite));
		}
		return report;
	}

	std::vector<NightlyReport> OlderNewestFirst(std::vector<NightlyReport> oldestFirst)
	{
		int seq = 0;
		for (NightlyReport& report : oldestFirst)
			report.seq = ++seq;
		return std::vector<NightlyReport>(oldestFirst.rbegin(), oldestFirst.rend());
	}

	NightlySummary Summarize(const NightlyReport& report, const std::vector<NightlyReport>& older, std::function<std::vector<TriageCommit>(const std::string&, const std::string&)> commits = {})
	{
		NightlySummaryInput input;
		input.report = report;
		input.olderNewestFirst = older;
		input.commits = std::move(commits);
		return RunNightlySummary(input);
	}

	std::vector<std::string> Names(const std::vector<NightlySummaryTest>& items)
	{
		std::vector<std::string> names;
		for (const NightlySummaryTest& item : items)
			names.push_back(item.test);
		return names;
	}

	using Names_t = std::vector<std::string>;
}

TEST(NightlySummary, AGreenNightSaysGreenAndHasNothingToList)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit", {} } }) });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", {} } }), older);
	EXPECT_EQ(summary.state, NightlySummaryState::Green);
	EXPECT_EQ(summary.Headline(), "Green");
	EXPECT_TRUE(summary.newFailures.empty());
	EXPECT_TRUE(summary.fixed.empty());
	EXPECT_TRUE(summary.stillFailing.empty());
	EXPECT_TRUE(summary.flaky.empty());
}

TEST(NightlySummary, AFailedNightCountsFailuresAndGroups)
{
	NightlyReport report = Night("2026-11-15 02:30", "b", { { "unit-core", { "Axis.Retrigger" } }, { "unit-merge", { "Axis.Retrigger", "Io.Reads" } } });
	const NightlySummary summary = Summarize(report, OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit-core", {} }, { "unit-merge", {} } }) }));
	EXPECT_EQ(summary.state, NightlySummaryState::Failed);
	EXPECT_EQ(summary.failures, 3);
	EXPECT_EQ(summary.groups, 2);   // no logs: the same test failing in two suites has one signature, so it is one group
	EXPECT_EQ(summary.Headline(), "3 failures in 2 groups");
}

TEST(NightlySummary, OneFailureInOneGroupIsSingular)
{
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "b", { { "unit", { "A.B" } } }), OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit", {} } }) }));
	EXPECT_EQ(summary.Headline(), "1 failure in 1 group");
}

TEST(NightlySummary, AStoppedNightOrOneWhereNoSuiteRanDidNotRun)
{
	NightlyReport stopped = Night("2026-11-15 02:30", "b", { { "unit", {} } });
	stopped.overall = kNightlyStopped;
	EXPECT_EQ(Summarize(stopped, {}).Headline(), "Didn't run");
	NightlyReport waiting = Night("2026-11-15 02:30", "b", { { "unit", {} } });
	waiting.suites[0].waiting = true;
	waiting.suites[0].passed = 0;
	const NightlySummary summary = Summarize(waiting, OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit", { "A.B" } } }) }));
	EXPECT_EQ(summary.state, NightlySummaryState::DidNotRun);
	EXPECT_TRUE(summary.fixed.empty());   // nothing is claimed about a night that did not run
	EXPECT_NE(summary.Markdown().find("did not run"), std::string::npos);
	EXPECT_EQ(NightlyReport().suites.size(), 0u);
	EXPECT_FALSE(NightlyReportRan(NightlyReport()));
}

TEST(NightlySummary, NewFixedAndStillFailingAgainstThePreviousNight)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-13 02:30", "a", { { "unit", {} } }), Night("2026-11-14 02:30", "a", { { "unit", { "Old.Stays", "Old.Fixed" } } }) });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", { "Old.Stays", "Brand.New" } } }), older);
	EXPECT_EQ(Names(summary.newFailures), (Names_t{ "Brand.New" }));
	EXPECT_EQ(Names(summary.fixed), (Names_t{ "Old.Fixed" }));
	EXPECT_EQ(Names(summary.stillFailing), (Names_t{ "Old.Stays" }));
	EXPECT_EQ(summary.previousStarted, "2026-11-14 02:30");
	EXPECT_EQ(summary.fixed[0].nights, 1);
	EXPECT_EQ(summary.stillFailing[0].nights, 2);
}

TEST(NightlySummary, AStreakCountsConsecutiveNightsAndStopsAtAPass)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-11 02:30", "a", { { "unit", { "Axis.T" } } }), Night("2026-11-12 02:30", "a", { { "unit", {} } }),
		Night("2026-11-13 02:30", "a", { { "unit", { "Axis.T" } } }), Night("2026-11-14 02:30", "a", { { "unit", { "Axis.T" } } }) });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", { "Axis.T" } } }), older);
	ASSERT_EQ(summary.stillFailing.size(), 1u);
	EXPECT_EQ(summary.stillFailing[0].nights, 3);   // 11-13, 11-14, tonight; the pass on 11-12 stops it
	EXPECT_NE(summary.ChangeLine(summary.stillFailing[0], "still").find("3 nights"), std::string::npos);
}

TEST(NightlySummary, AStoppedNightInTheMiddleNeitherCountsNorBreaksTheStreak)
{
	NightlyReport stopped = Night("2026-11-14 02:30", "a", { { "unit", {} } });
	stopped.overall = kNightlyStopped;
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-12 02:30", "a", { { "unit", { "Axis.T" } } }), Night("2026-11-13 02:30", "a", { { "unit", { "Axis.T" } } }), stopped });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", { "Axis.T" } } }), older);
	ASSERT_EQ(summary.stillFailing.size(), 1u);
	EXPECT_EQ(summary.stillFailing[0].nights, 3);
	EXPECT_EQ(summary.previousStarted, "2026-11-13 02:30");   // the previous night is the newest one that ran
}

TEST(NightlySummary, ATestWhoseSuiteDidNotRunTonightIsNotCalledFixed)
{
	NightlyReport tonight = Night("2026-11-15 02:30", "a", { { "unit", {} }, { "ui", {} } });
	tonight.suites[1].waiting = true;
	tonight.suites[1].passed = 0;
	const NightlySummary summary = Summarize(tonight, OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit", {} }, { "ui", { "Ui.Saves", } } }) }));
	EXPECT_TRUE(summary.fixed.empty());
}

TEST(NightlySummary, WithoutAnEarlierReportThereIsNothingToCompare)
{
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", { "A.B" } } }), {});
	EXPECT_FALSE(summary.hasPrevious);
	EXPECT_TRUE(summary.newFailures.empty());
	EXPECT_NE(summary.Markdown().find("no earlier report to compare"), std::string::npos);
}

TEST(NightlySummary, FlakyUsesTheTriageCheckAndLeavesStreaksOut)
{
	// Io failed on 11-12 and passed on 11-13 and 11-14: flaky, seen 2 of 4. Axis failed on 11-13 and 11-14: a streak, so still failing, not flaky.
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-11 02:30", "a", { { "unit", {} } }), Night("2026-11-12 02:30", "a", { { "unit", { "Io.Reads" } } }),
		Night("2026-11-13 02:30", "a", { { "unit", { "Axis.T" } } }), Night("2026-11-14 02:30", "a", { { "unit", { "Axis.T" } } }) });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", { "Io.Reads", "Axis.T" } } }), older);
	ASSERT_EQ(summary.flaky.size(), 1u);
	EXPECT_EQ(summary.flaky[0].test, "Io.Reads");
	EXPECT_EQ(summary.flaky[0].seen, 2);
	EXPECT_EQ(summary.flaky[0].of, 5);
	EXPECT_EQ(summary.flaky[0].Label(), "flaky, seen 2 of 5");
	EXPECT_EQ(Names(summary.stillFailing), (Names_t{ "Axis.T" }));
}

TEST(NightlySummary, ATestThatFlakedOnRerunIsListedAsFlaky)
{
	NightlyReport tonight = Night("2026-11-15 02:30", "a", { { "unit", {} } });
	tonight.flaky.push_back({ "unit", "Net.Reconnects" });
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-13 02:30", "a", { { "unit", { "Net.Reconnects" } } }), Night("2026-11-14 02:30", "a", { { "unit", {} } }) });
	const NightlySummary summary = Summarize(tonight, older);
	EXPECT_EQ(summary.state, NightlySummaryState::Green);
	ASSERT_EQ(summary.flaky.size(), 1u);
	EXPECT_EQ(summary.flaky[0].test, "Net.Reconnects");
}

TEST(NightlySummary, TimingsNeedDurationsAndSayWhenTheyAreMissing)
{
	NightlyReport tonight = Night("2026-11-15 02:30", "a", { { "unit", {} } }, 0.0);
	const NightlySummary summary = Summarize(tonight, OlderNewestFirst({ Night("2026-11-14 02:30", "a", { { "unit", {} } }, 0.0) }));
	EXPECT_FALSE(summary.hasTimings);
	EXPECT_TRUE(summary.slowest.empty());
	EXPECT_NE(summary.Markdown().find("No timings in these reports"), std::string::npos);
}

TEST(NightlySummary, ASuiteMoreThanTwentyPercentOffTheMedianOfTheLastFiveIsListed)
{
	std::vector<NightlyReport> oldestFirst;
	for (int day = 1; day <= 7; ++day)   // 7 nights: only the newest 5 count; the two oldest are slow and must not matter
		oldestFirst.push_back(Night("2026-11-0" + std::to_string(day) + " 02:30", "a", { { "unit", {} }, { "ui", {} } }, day <= 2 ? 5.0 : 1.0));
	const std::vector<NightlyReport> older = OlderNewestFirst(oldestFirst);
	NightlyReport tonight = Night("2026-11-08 02:30", "a", { { "unit", {} }, { "ui", {} } }, 1.1);
	tonight.suites[0].seconds = 1.5;   // +50 %
	const NightlySummary summary = Summarize(tonight, older);
	ASSERT_TRUE(summary.hasTimings);
	ASSERT_EQ(summary.changes.size(), 1u);   // ui moved 10 %: not listed
	EXPECT_EQ(summary.changes[0].suite, "unit");
	EXPECT_NEAR(summary.changes[0].median, 1.0, 1e-9);
	EXPECT_NEAR(summary.changes[0].percent, 50.0, 1e-9);
	EXPECT_EQ(summary.changes[0].Text(), "unit 1.5 s, +50 % against 1.0 s");
	ASSERT_EQ(summary.slowest.size(), 2u);
	EXPECT_EQ(summary.slowest[0].suite, "unit");
}

TEST(NightlySummary, AFasterSuiteIsAChangeTooAndTinyDifferencesAreNot)
{
	std::vector<NightlyReport> oldestFirst;
	for (int day = 1; day <= 4; ++day)
		oldestFirst.push_back(Night("2026-11-0" + std::to_string(day) + " 02:30", "a", { { "fast", {} }, { "ms", {} } }, 1.0));
	for (NightlyReport& report : oldestFirst)
		report.suites[1].seconds = 0.01;
	NightlyReport tonight = Night("2026-11-05 02:30", "a", { { "fast", {} }, { "ms", {} } }, 0.5);
	tonight.suites[1].seconds = 0.02;   // +100 % but 10 ms: under the 40 ms floor
	const NightlySummary summary = Summarize(tonight, OlderNewestFirst(oldestFirst));
	ASSERT_EQ(summary.changes.size(), 1u);
	EXPECT_EQ(summary.changes[0].suite, "fast");
	EXPECT_EQ(summary.changes[0].Text(), "fast 0.5 s, -50 % against 1.0 s");
}

TEST(NightlySummary, TooFewOlderReportsGiveNoMedian)
{
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "a", { { "unit", {} } }, 9.0),
		OlderNewestFirst({ Night("2026-11-13 02:30", "a", { { "unit", {} } }, 1.0), Night("2026-11-14 02:30", "a", { { "unit", {} } }, 1.0) }));
	EXPECT_TRUE(summary.hasTimings);
	EXPECT_TRUE(summary.changes.empty());
	EXPECT_EQ(NightlyMedian({}), 0.0);
	EXPECT_EQ(NightlyMedian({ 3.0, 1.0, 2.0 }), 2.0);
	EXPECT_EQ(NightlyMedian({ 4.0, 1.0, 2.0, 3.0 }), 2.5);
}

TEST(NightlySummary, CommitsInRangeStartAtTheLastGreenForAFailedNight)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-13 02:30", "aaa1111", { { "unit", {} } }), Night("2026-11-14 02:30", "bbb2222", { { "unit", { "A.B" } } }) });
	std::string seenFrom;
	std::string seenTo;
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "ccc3333", { { "unit", { "A.B" } } }), older, [&](const std::string& from, const std::string& to)
		{
			seenFrom = from;
			seenTo = to;
			return std::vector<TriageCommit>(3);
		});
	EXPECT_EQ(seenFrom, "aaa1111");   // the last green night, not the night before
	EXPECT_EQ(seenTo, "ccc3333");
	EXPECT_EQ(summary.commitsInRange, 3);
	EXPECT_EQ(summary.CommitsText(), "3 commits since the last green night (2026-11-13 02:30)");
}

TEST(NightlySummary, CommitsInRangeStartAtThePreviousNightWhenItPassed)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-14 02:30", "aaa1111", { { "unit", { "A.B" } } }) });
	const NightlySummary same = Summarize(Night("2026-11-15 02:30", "aaa1111", { { "unit", {} } }), older, [](const std::string&, const std::string&) -> std::vector<TriageCommit> { ADD_FAILURE() << "same commit: no git call"; return {}; });
	EXPECT_EQ(same.commitsInRange, 0);
	EXPECT_EQ(same.CommitsText(), "0 commits since the previous night (2026-11-14 02:30)");
	const NightlySummary one = Summarize(Night("2026-11-15 02:30", "bbb2222", { { "unit", {} } }), older, [](const std::string&, const std::string&) { return std::vector<TriageCommit>(1); });
	EXPECT_EQ(one.CommitsText(), "1 commit since the previous night (2026-11-14 02:30)");
}

TEST(NightlySummary, UnknownCommitsAreSaidSo)
{
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "", { { "unit", {} } }), OlderNewestFirst({ Night("2026-11-14 02:30", "", { { "unit", {} } }) }));
	EXPECT_EQ(summary.commitsInRange, -1);
	EXPECT_NE(summary.CommitsText().find("not known"), std::string::npos);
}

TEST(NightlySummary, MarkdownHasTheSectionsAndSurvivesJson)
{
	const std::vector<NightlyReport> older = OlderNewestFirst({ Night("2026-11-13 02:30", "aaa1111", { { "unit", { "Old.Fixed" } } }), Night("2026-11-14 02:30", "aaa1111", { { "unit", { "Old.Fixed", "Old.Stays" } } }) });
	const NightlySummary summary = Summarize(Night("2026-11-15 02:30", "bbb2222", { { "unit", { "Old.Stays", "Brand.New" } } }), older, [](const std::string&, const std::string&) { return std::vector<TriageCommit>(2); });
	const std::string markdown = summary.Markdown();
	for (const char* part : { "# Nightly summary 2026-11-15 02:30", "**2 failures in 2 groups** (Failed, commit bbb2222)", "## Since the previous night (2026-11-14 02:30)", "### New failures (1)",
		"- Brand.New (unit)", "### Fixed (1)", "- Old.Fixed  failed for 2 nights", "### Still failing (1)", "- Old.Stays (unit)  2 nights", "## Flaky", "## Timings", "## Commits" })
		EXPECT_NE(markdown.find(part), std::string::npos) << part;
	const NightlySummary again = NightlySummaryFromJson(NightlySummaryToJson(summary));
	EXPECT_EQ(again.Markdown(), markdown);
	EXPECT_EQ(again.Headline(), summary.Headline());
	EXPECT_TRUE(NightlySummaryFromJson(nlohmann::json()).reportStarted.empty());
}

TEST(NightlySummary, TheSeededFailedNightMatchesTheWalk)
{
	Folder folder;
	TriageDemoCommits commits;
	commits.green = "aaaaaaa000";
	commits.failed = "bbbbbbb111";
	ASSERT_EQ(TriageWriteDemoReports(folder.path, commits), "");
	std::vector<NightlyReport> kept = NightlyStore(folder.path).Load();   // newest first
	ASSERT_EQ(kept.size(), 5u);
	NightlySummaryInput input;
	input.report = kept[0];
	input.olderNewestFirst.assign(kept.begin() + 1, kept.end());
	input.readers = TriageFileReaders(folder.path);
	input.commits = [](const std::string&, const std::string&) { return std::vector<TriageCommit>(3); };
	const NightlySummary summary = RunNightlySummary(input);
	EXPECT_EQ(summary.Headline(), "4 failures in 3 groups");
	EXPECT_EQ(Names(summary.newFailures), (Names_t{ "Axis.RetriggerKeepsTarget", "Io.ReadsBackSmall", "Watcher.CountsStarts" }));
	EXPECT_TRUE(summary.fixed.empty());
	EXPECT_TRUE(summary.stillFailing.empty());
	ASSERT_EQ(summary.flaky.size(), 1u);
	EXPECT_EQ(summary.flaky[0].Label(), "flaky, seen 2 of 5");
	EXPECT_EQ(summary.newFailures[0].suites, (Names_t{ "unit-core", "unit-merge" }));
	EXPECT_EQ(summary.newFailures[0].location, "tests/AxisTests.cpp:12");
	EXPECT_TRUE(summary.hasTimings);
	EXPECT_TRUE(summary.changes.empty());
	EXPECT_EQ(summary.commitsInRange, 3);

	// 11-14 (report 3) passed; Io.ReadsBackSmall failed the night before and is fixed.
	NightlySummaryInput green;
	green.report = kept[2];
	green.olderNewestFirst.assign(kept.begin() + 3, kept.end());
	green.readers = input.readers;
	const NightlySummary fixed = RunNightlySummary(green);
	EXPECT_EQ(fixed.Headline(), "Green");
	EXPECT_EQ(Names(fixed.fixed), (Names_t{ "Io.ReadsBackSmall" }));
	EXPECT_EQ(fixed.commitsInRange, 0);
}

TEST(NightlySummary, TheSevenNightSeedHasAThreeNightStreakAFixAndASlowSuite)
{
	Folder folder;
	TriageDemoCommits commits;
	commits.green = "aaaaaaa000";
	commits.failed = "bbbbbbb111";
	ASSERT_EQ(TriageWriteDemoReports(folder.path, commits, true), "");
	std::vector<NightlyReport> kept = NightlyStore(folder.path).Load();
	ASSERT_EQ(kept.size(), 7u);
	NightlySummaryInput input;
	input.report = kept[0];
	input.olderNewestFirst.assign(kept.begin() + 1, kept.end());
	input.readers = TriageFileReaders(folder.path);
	input.commits = [](const std::string&, const std::string&) { return std::vector<TriageCommit>(3); };
	const NightlySummary summary = RunNightlySummary(input);
	EXPECT_EQ(summary.reportStarted, "2026-11-18 02:30");
	EXPECT_EQ(summary.Headline(), "3 failures in 3 groups");
	EXPECT_EQ(Names(summary.newFailures), (Names_t{ "Io.ReadsBackSmall", "Net.Reconnects" }));
	EXPECT_EQ(Names(summary.fixed), (Names_t{ "Watcher.CountsStarts" }));
	EXPECT_EQ(summary.fixed[0].nights, 2);
	EXPECT_EQ(Names(summary.stillFailing), (Names_t{ "Axis.RetriggerKeepsTarget" }));
	EXPECT_EQ(summary.stillFailing[0].nights, 3);
	ASSERT_EQ(summary.flaky.size(), 1u);
	EXPECT_EQ(summary.flaky[0].test, "Io.ReadsBackSmall");
	EXPECT_EQ(summary.flaky[0].Label(), "flaky, seen 3 of 7");
	ASSERT_EQ(summary.changes.size(), 1u);
	EXPECT_EQ(summary.changes[0].Text(), "unit-merge 0.9 s, +125 % against 0.4 s");
	EXPECT_EQ(summary.commitsInRange, 3);
}
