#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include "RedSquirrelNightly.h"
#include "RedSquirrelNightlyDemo.h"

using namespace redsquirrel;

namespace
{
	NightlyTime At(const char* text)
	{
		const std::optional<NightlyTime> time = ParseNightlyTime(text);
		EXPECT_TRUE(time.has_value()) << text;
		return time.value_or(NightlyTime{});
	}

	NightlySchedule WeekdaysAt0230()
	{
		NightlySchedule schedule;
		schedule.enabled = true;
		schedule.minuteOfDay = 150;
		schedule.days = *ParseNightlyDays("Mon,Tue,Wed,Thu,Fri");
		return schedule;
	}

	// A suite whose tests pass or fail as the table says; flaky ones fail on the first run only.
	NightlySuite Suite(const std::string& name, std::vector<std::pair<std::string, int>> tests)   // 0 pass, 1 fail, 2 flaky
	{
		NightlySuite suite;
		suite.name = name;
		suite.tier = "fast";
		auto first = std::make_shared<bool>(true);
		suite.run = [tests, first](const std::vector<std::string>& only, const std::atomic<bool>&)
		{
			std::vector<NightlyTest> results;
			for (const auto& [test, kind] : tests)
			{
				if (!only.empty() && std::find(only.begin(), only.end(), test) == only.end())
					continue;
				results.push_back({ test, (kind == 1 || (kind == 2 && *first)) ? NightlyTestState::Failed : NightlyTestState::Passed });
			}
			if (only.empty())
				*first = false;
			return results;
		};
		return suite;
	}

	struct TempFolder
	{
		std::filesystem::path path = std::filesystem::temp_directory_path() / "redsquirrel_nightly_tests";
		TempFolder() { std::filesystem::remove_all(path); }
		~TempFolder() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
	};
}

TEST(NightlySchedule, CalendarArithmeticAndWeekdays)
{
	EXPECT_EQ(NightlyWeekday(At("2026-11-15T21:00")), 6) << "a Sunday";
	EXPECT_EQ(NightlyWeekday(At("2026-11-16 02:30")), 0) << "the Monday after";
	EXPECT_EQ(NightlyWeekday(At("1970-01-01T00:00")), 3) << "a Thursday";
	EXPECT_EQ(NightlyWeekday(At("2024-02-29T12:00")), 3);
	EXPECT_EQ(FormatNightlyTime(NightlyFromMinutes(NightlyMinutes(At("2026-12-31T23:59")) + 1)), "2027-01-01 00:00");
	EXPECT_EQ(FormatNightlyDay(At("2026-11-16T02:30")), "Mon 16 Nov 02:30");
	EXPECT_FALSE(ParseNightlyTime("2026-11-31T10:00").has_value());
	EXPECT_FALSE(ParseNightlyTime("tomorrow").has_value());
	EXPECT_EQ(ParseTimeOfDay("2:30").value_or(-1), 150);
	EXPECT_FALSE(ParseTimeOfDay("25:00").has_value());
	EXPECT_FALSE(ParseTimeOfDay("02:30pm").has_value());
	EXPECT_EQ(FormatTimeOfDay(150), "02:30");
	EXPECT_EQ(FormatNightlyDays(*ParseNightlyDays("fri, mon")), "Mon,Fri");
	EXPECT_FALSE(ParseNightlyDays("Mon,Funday").has_value());
	EXPECT_FALSE(ParseNightlyDays("").has_value());
}

TEST(NightlySchedule, NextRunSkipsTheWeekend)
{
	const NightlySchedule schedule = WeekdaysAt0230();
	EXPECT_EQ(FormatNightlyTime(*NightlyNextRun(schedule, At("2026-11-15T21:00"))), "2026-11-16 02:30") << "Sunday evening -> Monday";
	EXPECT_EQ(FormatNightlyTime(*NightlyNextRun(schedule, At("2026-11-16T02:29"))), "2026-11-16 02:30");
	EXPECT_EQ(FormatNightlyTime(*NightlyNextRun(schedule, At("2026-11-16T02:30"))), "2026-11-17 02:30") << "strictly after now";
	EXPECT_EQ(FormatNightlyTime(*NightlyNextRun(schedule, At("2026-11-20T03:00"))), "2026-11-23 02:30") << "Friday -> Monday, not Saturday";
	NightlySchedule sunday = schedule;
	sunday.days = *ParseNightlyDays("Sun");
	EXPECT_EQ(FormatNightlyTime(*NightlyNextRun(sunday, At("2026-11-15T21:00"))), "2026-11-22 02:30");
	NightlySchedule off = schedule;
	off.enabled = false;
	EXPECT_FALSE(NightlyNextRun(off, At("2026-11-15T21:00")).has_value());
	NightlySchedule none = schedule;
	none.days = 0;
	EXPECT_FALSE(NightlyNextRun(none, At("2026-11-15T21:00")).has_value());
}

TEST(NightlySchedule, LastDueLooksBackOverTheWeekend)
{
	const NightlySchedule schedule = WeekdaysAt0230();
	EXPECT_EQ(FormatNightlyTime(*NightlyLastDue(schedule, At("2026-11-16T08:00"))), "2026-11-16 02:30");
	EXPECT_EQ(FormatNightlyTime(*NightlyLastDue(schedule, At("2026-11-15T21:00"))), "2026-11-13 02:30") << "Friday";
	EXPECT_EQ(FormatNightlyTime(*NightlyLastDue(schedule, At("2026-11-16T02:30"))), "2026-11-16 02:30") << "at the due time itself";
}

TEST(NightlySchedule, CatchUpHappensOnceAndOnlyWhenMissed)
{
	NightlySchedule schedule = WeekdaysAt0230();
	schedule.since = At("2026-11-15T21:00");
	const std::optional<NightlyTime> lastRun = At("2026-11-15T21:05");
	// The app was closed at Monday 02:30 and starts at 08:00: one catch-up for that time.
	const std::optional<NightlyTime> missed = NightlyCatchUp(schedule, At("2026-11-16T08:00"), lastRun);
	ASSERT_TRUE(missed.has_value());
	EXPECT_EQ(FormatNightlyTime(*missed), "2026-11-16 02:30");
	// Several nights missed (Mon to Wed): still one due time to catch up on, not three.
	const std::optional<NightlyTime> many = NightlyCatchUp(schedule, At("2026-11-18T08:00"), lastRun);
	ASSERT_TRUE(many.has_value());
	EXPECT_EQ(FormatNightlyTime(*many), "2026-11-18 02:30");
	// After the catch-up run no run is due again.
	EXPECT_FALSE(NightlyCatchUp(schedule, At("2026-11-16T08:30"), At("2026-11-16T08:00")).has_value());
	// Not missed: still before the first due time, switched on after the due time, or off.
	EXPECT_FALSE(NightlyCatchUp(schedule, At("2026-11-16T01:00"), lastRun).has_value());
	NightlySchedule late = schedule;
	late.since = At("2026-11-16T07:00");
	EXPECT_FALSE(NightlyCatchUp(late, At("2026-11-16T08:00"), std::nullopt).has_value());
	NightlySchedule off = schedule;
	off.enabled = false;
	EXPECT_FALSE(NightlyCatchUp(off, At("2026-11-16T08:00"), lastRun).has_value());
	// A run now (not a due run) after the due time also counts as "a run has happened since".
	EXPECT_FALSE(NightlyCatchUp(schedule, At("2026-11-16T08:00"), At("2026-11-16T03:00")).has_value());
}

TEST(NightlyReport, FlakyIsFailedThenPassedAndNeverACleanPass)
{
	NightlyPlan plan;
	plan.suites.push_back(Suite("core", { { "A", 0 }, { "B", 0 } }));
	plan.suites.push_back(Suite("io", { { "ReadsBack", 2 }, { "Writes", 0 } }));
	std::atomic<bool> cancel{ false };
	std::vector<std::string> titles;
	const NightlyReport report = RunNightly(plan, nullptr, cancel, [&titles](int, int total, const std::string& title) { EXPECT_EQ(total, 5); titles.push_back(title); });
	EXPECT_EQ(report.overall, kNightlyPassed) << "a flaky test does not fail the night";
	EXPECT_EQ(report.FlakyCount(), 1);
	ASSERT_EQ(report.flaky.size(), 1u);
	EXPECT_EQ(report.flaky[0].name, "ReadsBack");
	EXPECT_EQ(report.FailedCount(), 0);
	ASSERT_EQ(report.suites.size(), 2u);
	EXPECT_EQ(report.suites[1].passed, 1) << "the flaky test is not counted as passed";
	EXPECT_EQ(report.suites[1].flaky, 1);
	EXPECT_EQ(titles, (std::vector<std::string>{ "Run suites", "Morning report" }));
	EXPECT_EQ(report.steps.size(), 5u);
	EXPECT_EQ(report.steps[0].state, "off");
	EXPECT_EQ(report.steps.back().title, "Morning report");
}

TEST(NightlyReport, NewFailuresAgainstTheNightBefore)
{
	NightlyPlan plan;
	plan.suites.push_back(Suite("ui", { { "Opens", 0 }, { "SavesLayout", 1 }, { "Closes", 1 } }));
	std::atomic<bool> cancel{ false };
	const NightlyReport first = RunNightly(plan, nullptr, cancel, nullptr);
	EXPECT_EQ(first.overall, kNightlyFailed);
	EXPECT_EQ(first.FailedCount(), 2);
	EXPECT_EQ(first.newFailures.size(), 2u) << "without an earlier report everything is new";

	NightlyPlan second;
	second.suites.push_back(Suite("ui", { { "Opens", 1 }, { "SavesLayout", 1 }, { "Closes", 0 } }));
	const NightlyReport next = RunNightly(second, &first, cancel, nullptr);
	ASSERT_EQ(next.newFailures.size(), 1u);
	EXPECT_EQ(next.newFailures[0].name, "Opens") << "SavesLayout failed last night too";
	EXPECT_EQ(next.FailedCount(), 2);
}

TEST(NightlyReport, SuiteNotApprovedWaitsAndDoesNotRun)
{
	NightlyPlan plan;
	plan.suites.push_back(Suite("bench", { { "Moves", 1 } }));
	plan.suites[0].approved = false;
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, nullptr, cancel, nullptr);
	ASSERT_EQ(report.suites.size(), 1u);
	EXPECT_TRUE(report.suites[0].waiting);
	EXPECT_EQ(report.FailedCount(), 0);
	EXPECT_NE(NightlyReportToMarkdown(report).find("waiting for approval"), std::string::npos);
}

TEST(NightlyReport, SlowStepsUseTheTwentyPercentAndFortyMillisecondRule)
{
	EXPECT_TRUE(NightlyIsSlower(1.0, 0.5));
	EXPECT_FALSE(NightlyIsSlower(0.55, 0.5)) << "10% slower";
	EXPECT_FALSE(NightlyIsSlower(0.02, 0.01)) << "twice as slow but only 10 ms";
	EXPECT_FALSE(NightlyIsSlower(1.0, 0.0)) << "no baseline";
	NightlyReport before;
	before.suites.push_back({});
	before.suites[0].name = "core";
	before.suites[0].seconds = 0.001;
	NightlyPlan plan;
	NightlySuite slow = Suite("core", { { "A", 0 } });
	const auto inner = slow.run;
	slow.run = [inner](const std::vector<std::string>& only, const std::atomic<bool>& cancel)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		return inner(only, cancel);
	};
	plan.suites.push_back(slow);
	std::atomic<bool> cancel{ false };
	const NightlyReport report = RunNightly(plan, &before, cancel, nullptr);
	ASSERT_FALSE(report.slowSteps.empty());
	EXPECT_EQ(report.slowSteps[0].name.rfind("Suite core", 0), 0u);
}

TEST(NightlyReport, CancelSkipsTheRestButTheMorningReportStillRuns)
{
	NightlyPlan plan;
	std::atomic<bool> cancel{ false };
	NightlySuite stopper = Suite("one", { { "A", 0 } });
	const auto inner = stopper.run;
	stopper.run = [inner, &cancel](const std::vector<std::string>& only, const std::atomic<bool>& flag)
	{
		cancel = true;   // the person pressed Cancel while this suite worked
		return inner(only, flag);
	};
	plan.suites.push_back(stopper);
	plan.suites.push_back(Suite("two", { { "B", 0 } }));
	plan.staticAnalysis = [](const std::atomic<bool>&) { ADD_FAILURE() << "skipped after Cancel"; return NightlyStepOutcome{}; };
	std::vector<std::string> titles;
	const NightlyReport report = RunNightly(plan, nullptr, cancel, [&titles](int, int, const std::string& title) { titles.push_back(title); });
	EXPECT_EQ(report.overall, kNightlyStopped);
	ASSERT_EQ(report.suites.size(), 1u) << "the second suite never started";
	EXPECT_EQ(report.steps[1].state, "stopped");
	EXPECT_EQ(report.steps[2].state, "skipped");
	EXPECT_EQ(report.steps[4].title, "Morning report");
	EXPECT_EQ(report.steps[4].state, "passed");
	EXPECT_EQ(titles.back(), "Morning report");
	EXPECT_NE(NightlyReportToMarkdown(report).find("Stopped by you"), std::string::npos);
}

TEST(NightlyReport, BaselineSkipsAStoppedReport)
{
	std::vector<NightlyReport> reports(3);
	reports[0].overall = kNightlyStopped;
	reports[1].overall = kNightlyFailed;
	reports[1].seq = 2;
	reports[2].overall = kNightlyPassed;
	const NightlyReport* baseline = NightlyBaseline(reports);
	ASSERT_NE(baseline, nullptr);
	EXPECT_EQ(baseline->seq, 2);
	EXPECT_EQ(NightlyBaseline({}), nullptr);
}

TEST(NightlyReport, JsonRoundTripAndStore)
{
	NightlyPlan plan;
	plan.suites.push_back(Suite("ui", { { "Opens", 0 }, { "SavesLayout", 1 } }));
	plan.suites.push_back(Suite("io", { { "ReadsBack", 2 } }));
	plan.freezes = [] { return std::vector<std::string>{ "Run suites: 3 s on stub-ui" }; };
	plan.screenshots = [] { return std::vector<std::string>{ "home-card.png" }; };
	std::atomic<bool> cancel{ false };
	NightlyReport report = RunNightly(plan, nullptr, cancel, nullptr);
	report.started = "2026-11-15 21:00";
	report.manual = true;
	report.caughtUp = true;
	const NightlyReport back = NightlyReportFromJson(NightlyReportToJson(report));
	EXPECT_EQ(back.overall, report.overall);
	EXPECT_EQ(back.started, "2026-11-15 21:00");
	EXPECT_TRUE(back.manual);
	EXPECT_TRUE(back.caughtUp);
	ASSERT_EQ(back.suites.size(), 2u);
	EXPECT_EQ(back.suites[0].failedNames, (std::vector<std::string>{ "SavesLayout" }));
	EXPECT_EQ(back.suites[1].flakyNames, (std::vector<std::string>{ "ReadsBack" }));
	ASSERT_EQ(back.failed.size(), 1u);
	EXPECT_EQ(back.failed[0].suite, "ui");
	EXPECT_EQ(back.newFailures.size(), 1u);
	EXPECT_EQ(back.flaky.size(), 1u);
	EXPECT_EQ(back.freezes, report.freezes);
	EXPECT_EQ(back.screenshots, report.screenshots);
	EXPECT_EQ(back.steps.size(), report.steps.size());
	EXPECT_EQ(NightlyReportFromJson(nlohmann::json::parse("[]")).overall, "") << "junk reads as an empty report";

	// The store: two files per report, newest first, the same minute twice gets its own folder, the oldest go.
	TempFolder temp;
	const NightlyStore store(temp.path, 2);
	NightlyReport one = report, two = report, three = report;
	const std::filesystem::path first = store.Save(one);
	ASSERT_FALSE(first.empty());
	EXPECT_TRUE(std::filesystem::exists(first / "report.md"));
	EXPECT_TRUE(std::filesystem::exists(first / "report.json"));
	const std::filesystem::path second = store.Save(two);
	EXPECT_NE(first, second);
	store.Save(three);
	const std::vector<NightlyReport> kept = store.Load();
	ASSERT_EQ(kept.size(), 2u);
	EXPECT_EQ(kept[0].seq, 3);
	EXPECT_EQ(kept[1].seq, 2);
	EXPECT_FALSE(std::filesystem::exists(first));
}

TEST(NightlyDemo, FiveStubSuitesWithOneFailureAndOneFlakyTestEveryRun)
{
	std::atomic<bool> cancel{ false };
	for (int night = 0; night < 2; ++night)
	{
		NightlyPlan plan = NightlyDemoPlan([] { return 0.0; });
		const NightlyReport report = RunNightly(plan, nullptr, cancel, nullptr);
		ASSERT_EQ(report.suites.size(), 5u);
		EXPECT_EQ(report.FailedCount(), 1);
		EXPECT_EQ(report.failed[0].name, "StubUi.SavesLayout");
		EXPECT_EQ(report.FlakyCount(), 1);
		EXPECT_EQ(report.flaky[0].name, "StubIo.ReadsBackSmall");
		EXPECT_EQ(report.overall, kNightlyFailed);
	}
}

TEST(NightlyDemo, SlowModeStopsWithinAFewHundredMilliseconds)
{
	std::atomic<bool> cancel{ false };
	NightlyPlan plan = NightlyDemoPlan([] { return 2.0; });
	std::thread person([&cancel] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); cancel = true; });
	const auto start = std::chrono::steady_clock::now();
	const NightlyReport report = RunNightly(plan, nullptr, cancel, nullptr);
	person.join();
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 1.0);
	EXPECT_EQ(report.overall, kNightlyStopped);
}
