#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelNightly.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTriage.h"
#include "RedSquirrelTriageDemo.h"
#include "RedSquirrelTriageEval.h"
#include "RedSquirrelTriageSources.h"

using namespace redsquirrel;

namespace
{
	struct Folder
	{
		Folder()
		{
			path = std::filesystem::temp_directory_path() / ("redsquirrel_triage_" + std::to_string(counter++));
			std::filesystem::remove_all(path);
			std::filesystem::create_directories(path);
		}
		~Folder() { std::filesystem::remove_all(path); }
		static inline int counter = 0;
		std::filesystem::path path;
	};

	const char* const kAxisLog =
		"[ RUN      ] Axis.Moves\n[       OK ] Axis.Moves (1 ms)\n"
		"[ RUN      ] Axis.RetriggerKeepsTarget\n"
		"tests/AxisTests.cpp:12: Failure\n"
		"Expected equality of these values:\n"
		"  Target()\n"
		"    Which is: 12\n"
		"  0\n"
		"    at src/Axis.cpp:7 in Retrigger\n"
		"[  FAILED  ] Axis.RetriggerKeepsTarget (14 ms)\n";

	TriageGroup GroupOf(const std::string& test, const std::string& file, int line, std::vector<std::string> stackFiles = {})
	{
		TriageGroup group;
		group.test = test;
		group.file = file;
		group.line = line;
		group.suites = { "unit-core" };
		for (const std::string& stackFile : stackFiles)
			group.stack.push_back({ stackFile, 1, "" });
		group.signature = TriageSignature(test, file, line, "m");
		return group;
	}

	TriageCommit CommitOf(const std::string& sha, const std::string& subject, std::vector<std::string> files)
	{
		return { sha, subject, "someone", std::move(files) };
	}

	TriageReaders ReadersOf(std::map<std::string, std::string> logs)
	{
		TriageReaders readers;
		readers.readLog = [logs](const NightlyReport&, const std::string& relative) -> std::string
		{
			const auto found = logs.find(relative);
			return (found == logs.end() ? std::string() : found->second);
		};
		return readers;
	}
}

TEST(TriageLog, FindsTheFailedBlockWithLocationMessageAndStack)
{
	const std::vector<TriageLogBlock> blocks = TriageParseLog(kAxisLog);
	ASSERT_EQ(blocks.size(), 1u);   // the passed block is not a failure
	EXPECT_EQ(blocks[0].test, "Axis.RetriggerKeepsTarget");
	EXPECT_EQ(blocks[0].file, "tests/AxisTests.cpp");
	EXPECT_EQ(blocks[0].line, 12);
	EXPECT_NE(blocks[0].message.find("Which is: 12"), std::string::npos);
	EXPECT_EQ(blocks[0].message.find("at src/Axis.cpp"), std::string::npos);   // the stack lines are not part of the message
	ASSERT_EQ(blocks[0].stack.size(), 1u);
	EXPECT_EQ(blocks[0].stack[0].file, "src/Axis.cpp");
	EXPECT_EQ(blocks[0].stack[0].line, 7);
	EXPECT_EQ(blocks[0].stack[0].function, "Retrigger");
}

TEST(TriageLog, ContextBeforeTheBlockStopsAtTheBlockBefore)
{
	const std::string log = "[  FAILED  ] Earlier.Test (1 ms)\nconnecting to the fixture\nreading the file\n[ RUN      ] Io.Reads\nsrc/Io.cpp:5: Failure\nboom\n[  FAILED  ] Io.Reads (2 ms)\n";
	const std::vector<TriageLogBlock> blocks = TriageParseLog(log);
	ASSERT_EQ(blocks.size(), 1u);
	ASSERT_GE(blocks[0].lines.size(), 2u);
	EXPECT_EQ(blocks[0].lines[0], "connecting to the fixture");
	EXPECT_EQ(blocks[0].lines[1], "reading the file");
	for (const std::string& line : blocks[0].lines)
		EXPECT_EQ(line.find("Earlier.Test"), std::string::npos);
}

TEST(TriageLog, ReadsTheVisualStudioAssertForm)
{
	const std::vector<TriageLogBlock> blocks = TriageParseLog("[ RUN      ] Foo.Bar\nC:\\src\\FooTests.cpp(88): error: Expected: 1\n[  FAILED  ] Foo.Bar (3 ms)\n");
	ASSERT_EQ(blocks.size(), 1u);
	EXPECT_EQ(blocks[0].file, "C:\\src\\FooTests.cpp");
	EXPECT_EQ(blocks[0].line, 88);
}

TEST(TriageLog, ABlockThatNeverEndsIsNotAFailure)
{
	EXPECT_TRUE(TriageParseLog("[ RUN      ] Foo.Bar\nsrc/Foo.cpp:3: Failure\nthe run crashed here\n").empty());
}

TEST(TriageSignature, StripsNumbersHexPathsAndTimes)
{
	EXPECT_EQ(TriageNormalizeMessage("Which is: 12"), "Which is: #");
	EXPECT_EQ(TriageNormalizeMessage("at 0x7ffd12aa4c10 and 0x00007ff6bb190e20"), "at <hex> and <hex>");
	EXPECT_EQ(TriageNormalizeMessage("cannot open C:\\build\\a1\\out\\x.log now"), "cannot open <path> now");
	EXPECT_EQ(TriageNormalizeMessage("see src/Axis.cpp:12, then"), "see <path>, then");
	EXPECT_EQ(TriageNormalizeMessage("at 2026-11-15 21:14:09 took 1523 ms"), "at <time> <time> took # ms");
	EXPECT_EQ(TriageNormalizeMessage("a\n  b\t\tc"), "a b c");
}

TEST(TriageSignature, ParameterizedInstanceNumbersAreNotPartOfTheName)
{
	EXPECT_EQ(TriageNormalizeTest("Sizes/Grid.Fits/3"), "Sizes/Grid.Fits/#");
	EXPECT_EQ(TriageNormalizeTest("Sizes/Grid.Fits/7"), "Sizes/Grid.Fits/#");
	EXPECT_EQ(TriageNormalizeTest("Axis.Moves"), "Axis.Moves");
}

TEST(TriageSignature, SameForOtherNumbersDifferentForOtherPlacesOrMessages)
{
	const std::string base = TriageSignature("Axis.X", "tests/AxisTests.cpp", 12, "Which is: 12");
	EXPECT_EQ(base, TriageSignature("Axis.X", "tests/AxisTests.cpp", 12, "Which is: 7"));
	EXPECT_NE(base, TriageSignature("Axis.X", "tests/AxisTests.cpp", 13, "Which is: 12"));
	EXPECT_NE(base, TriageSignature("Axis.Y", "tests/AxisTests.cpp", 12, "Which is: 12"));
	EXPECT_NE(base, TriageSignature("Axis.X", "tests/AxisTests.cpp", 12, "Which was: 12"));
}

TEST(TriageCollect, ReadsTheEvidenceOfEachFailedTestFromItsSuiteLog)
{
	NightlyReport report;
	report.started = "2026-11-16 02:30";
	NightlySuiteReport suite;
	suite.name = "unit-core";
	suite.part = "unit";
	suite.log = "logs/unit-core.log";
	report.suites = { suite };
	report.failed = { { "unit-core", "Axis.RetriggerKeepsTarget" } };
	TriageReaders readers = ReadersOf({ { "logs/unit-core.log", kAxisLog } });
	readers.screenshots = [](const NightlyReport&, const std::string& test) { return std::vector<std::string>{ "screens/" + test + ".png" }; };
	const std::vector<TriageFailure> failures = TriageCollect(report, readers);
	ASSERT_EQ(failures.size(), 1u);
	EXPECT_EQ(failures[0].Location(), "tests/AxisTests.cpp:12");
	EXPECT_EQ(failures[0].part, "unit");
	EXPECT_EQ(failures[0].stack.size(), 1u);
	EXPECT_FALSE(failures[0].logLines.empty());
	ASSERT_EQ(failures[0].screenshots.size(), 1u);
	EXPECT_EQ(failures[0].screenshots[0], "screens/Axis.RetriggerKeepsTarget.png");
}

TEST(TriageCollect, ATestWithNoLogBlockStillCountsWithoutALocation)
{
	NightlyReport report;
	NightlySuiteReport suite;
	suite.name = "unit-core";
	report.suites = { suite };
	report.failed = { { "unit-core", "Net.Connects" } };
	const std::vector<TriageFailure> failures = TriageCollect(report, ReadersOf({}));
	ASSERT_EQ(failures.size(), 1u);
	EXPECT_TRUE(failures[0].Location().empty());
	EXPECT_TRUE(failures[0].message.empty());
}

TEST(TriageGroup, FailuresWithOneSignatureAreOneGroupOtherMessagesAreOthers)
{
	std::vector<TriageFailure> failures(3);
	failures[0] = { "unit-core", "Axis.X", "unit", "tests/A.cpp", 12, "Which is: 12", {}, {}, {} };
	failures[1] = { "unit-merge", "Axis.X", "unit", "tests/A.cpp", 12, "Which is: 7", {}, {}, {} };
	failures[2] = { "unit-merge", "Axis.X", "unit", "tests/A.cpp", 12, "something else", {}, {}, {} };
	const std::vector<TriageGroup> groups = TriageGroupFailures(failures);
	ASSERT_EQ(groups.size(), 2u);
	EXPECT_EQ(groups[0].Failures(), 2);   // more failures first
	EXPECT_EQ(groups[0].suites, (std::vector<std::string>{ "unit-core", "unit-merge" }));
	EXPECT_EQ(groups[1].Failures(), 1);
}

TEST(TriageGroup, TheSameSuiteTwiceCountsOnce)
{
	std::vector<TriageFailure> failures(2);
	failures[0] = { "unit-core", "Axis.X", "unit", "tests/A.cpp", 12, "m", {}, {}, {} };
	failures[1] = failures[0];
	const std::vector<TriageGroup> groups = TriageGroupFailures(failures);
	ASSERT_EQ(groups.size(), 1u);
	EXPECT_EQ(groups[0].Failures(), 1);
}

namespace
{
	// Older reports (newest first) with one suite "unit-core" that ran; `failedIn[i]` names the message the test failed with in report i ("" = passed).
	std::vector<NightlyReport> Older(const std::string& test, const std::vector<std::string>& failedIn, std::map<std::string, std::string>& logs, bool suiteRan = true)
	{
		std::vector<NightlyReport> reports;
		for (std::size_t index = 0; index < failedIn.size(); ++index)
		{
			NightlyReport report;
			report.seq = static_cast<int>(50 - index);
			report.started = "2026-11-" + std::to_string(15 - index) + " 02:30";
			report.overall = failedIn[index].empty() ? kNightlyPassed : kNightlyFailed;
			report.commit = "aaaaaaa";
			NightlySuiteReport suite;
			suite.name = "unit-core";
			suite.log = "logs/" + std::to_string(index) + ".log";
			suite.waiting = !suiteRan;
			suite.passed = suiteRan ? 3 : 0;
			if (!failedIn[index].empty())
			{
				suite.failedNames = { test };
				suite.failed = 1;
				logs[suite.log] = "[ RUN      ] " + test + "\ntests/T.cpp:5: Failure\n" + failedIn[index] + "\n[  FAILED  ] " + test + " (1 ms)\n";
			}
			report.suites.push_back(suite);
			reports.push_back(std::move(report));
		}
		return reports;
	}

	// The history of Older(...), read with the logs it wrote (the logs are filled first: argument order must not decide).
	std::vector<TriageHistoryRun> HistoryOf(const std::string& test, const std::vector<std::string>& failedIn, bool suiteRan = true)
	{
		std::map<std::string, std::string> logs;
		const std::vector<NightlyReport> older = Older(test, failedIn, logs, suiteRan);
		return TriageHistory(older, ReadersOf(logs));
	}

	TriageGroup CurrentGroup(const std::string& test)
	{
		TriageGroup group;
		group.test = test;
		group.file = "tests/T.cpp";
		group.line = 5;
		group.message = "value 9";
		group.suites = { "unit-core" };
		group.signature = TriageSignature(test, group.file, group.line, group.message);
		return group;
	}
}

TEST(TriageFlaky, FailedBeforeWithTheSameSignatureAndPassedInOthersIsFlakySeenKOfN)
{
	std::vector<TriageGroup> groups = { CurrentGroup("T.Flaky") };
	TriageMarkFlaky(groups, HistoryOf("T.Flaky", { "", "", "value 3", "" }));
	EXPECT_TRUE(groups[0].flaky);
	EXPECT_EQ(groups[0].flakySeen, 2);
	EXPECT_EQ(groups[0].flakyOf, 5);
	EXPECT_EQ(groups[0].FlakyLabel(), "flaky, seen 2 of 5");
}

TEST(TriageFlaky, AlwaysFailingNewOrFailingWithAnotherMessageIsNotFlaky)
{
	{
		std::vector<TriageGroup> groups = { CurrentGroup("T.Always") };
		TriageMarkFlaky(groups, HistoryOf("T.Always", { "value 1", "value 2", "value 3" }));
		EXPECT_FALSE(groups[0].flaky);   // never passed
		EXPECT_TRUE(groups[0].FlakyLabel().empty());
	}
	{
		std::vector<TriageGroup> groups = { CurrentGroup("T.New") };
		TriageMarkFlaky(groups, HistoryOf("T.New", { "", "", "" }));
		EXPECT_FALSE(groups[0].flaky);   // never failed before
	}
	{
		std::vector<TriageGroup> groups = { CurrentGroup("T.Other") };
		TriageMarkFlaky(groups, HistoryOf("T.Other", { "", "another message", "" }));
		EXPECT_FALSE(groups[0].flaky);   // an older failure with another signature is a different failure
	}
}

TEST(TriageFlaky, OnlyTheWindowCountsAndASuiteThatDidNotRunIsNeitherPassNorFail)
{
	std::vector<TriageGroup> groups = { CurrentGroup("T.Old") };
	// The failure is 4 older reports back; a window of 3 (this report and two older ones) does not see it.
	TriageMarkFlaky(groups, HistoryOf("T.Old", { "", "", "", "value 3" }), 3);
	EXPECT_FALSE(groups[0].flaky);
	std::vector<TriageGroup> skipped = { CurrentGroup("T.Skipped") };
	TriageMarkFlaky(skipped, HistoryOf("T.Skipped", { "", "" }, false));
	EXPECT_FALSE(skipped[0].flaky);
	EXPECT_EQ(skipped[0].flakyOf, 1);
}

TEST(TriageFlaky, FlakyGroupsSortAfterTheOthers)
{
	std::vector<TriageGroup> groups = { CurrentGroup("A.Flaky"), CurrentGroup("B.Plain") };
	groups[0].flaky = true;
	TriageSortGroups(groups);
	EXPECT_EQ(groups[0].test, "B.Plain");
	EXPECT_EQ(groups[1].test, "A.Flaky");
}

TEST(TriageSuspects, LastGreenIsTheNewestGreenWithACommit)
{
	std::vector<TriageHistoryRun> history(3);
	history[0].green = false;
	history[0].commit = "c3";
	history[1].green = true;   // no commit recorded
	history[2].green = true;
	history[2].commit = "c1";
	const TriageHistoryRun* green = TriageLastGreen(history);
	ASSERT_NE(green, nullptr);
	EXPECT_EQ(green->commit, "c1");
	history[2].green = false;
	EXPECT_EQ(TriageLastGreen(history), nullptr);
}

TEST(TriageSuspects, RankByTheFilesTheyTouchAndDropTheOthers)
{
	const TriageGroup group = GroupOf("Watcher.CountsStarts", "tests/WatcherTests.cpp", 9, { "src/Watcher.cpp", "src/RetriggerState.h" });
	const std::vector<TriageCommit> commits = { CommitOf("5555555", "chore: bump", { "VERSION" }), CommitOf("4444444", "state", { "src/RetriggerState.h" }),
		CommitOf("3333333", "watch", { "src/Watcher.cpp" }), CommitOf("2222222", "test", { "tests/WatcherTests.cpp" }) };
	const std::vector<TriageSuspect> suspects = TriageRankSuspects(group, commits);
	ASSERT_EQ(suspects.size(), 3u);
	EXPECT_EQ(suspects[0].subject, "test");    // the assert file: 5
	EXPECT_EQ(suspects[0].score, 5);
	EXPECT_EQ(suspects[1].subject, "watch");   // the top stack frame: 4
	EXPECT_EQ(suspects[1].score, 4);
	EXPECT_EQ(suspects[2].subject, "state");   // another frame: 2
	EXPECT_EQ(suspects[2].score, 2);
	EXPECT_NE(suspects[1].reason.find("top stack frame"), std::string::npos);
	EXPECT_EQ(TriageRankSuspects(group, commits, 1).size(), 1u);
}

TEST(TriageSuspects, ScoresAddAndTiesGoToTheNewerCommit)
{
	const TriageGroup group = GroupOf("Axis.Moves", "src/Axis.cpp", 7, { "src/Axis.h" });
	const std::vector<TriageCommit> commits = { CommitOf("b", "newer", { "src/Axis.h" }), CommitOf("a", "older", { "src/Axis.h" }), CommitOf("c", "both", { "src/Axis.cpp", "src/Axis.h" }) };
	const std::vector<TriageSuspect> suspects = TriageRankSuspects(group, commits);
	ASSERT_EQ(suspects.size(), 3u);
	EXPECT_EQ(suspects[0].subject, "both");   // 5 + 4
	EXPECT_EQ(suspects[0].score, 9);
	EXPECT_EQ(suspects[1].subject, "newer");  // tie: the one listed first (newest first in git log)
	EXPECT_EQ(suspects[2].subject, "older");
}

TEST(TriageSuspects, AFixtureNamedTestFileCountsAndAbsoluteFramePathsMatch)
{
	TriageGroup group = GroupOf("Axis.Moves", "", 0, { "C:\\build\\repo\\src\\Axis.cpp" });
	const std::vector<TriageCommit> commits = { CommitOf("1", "touches the frame", { "src/Axis.cpp" }), CommitOf("2", "touches the test", { "tests/AxisTests.cpp" }),
		CommitOf("3", "touches an unrelated test", { "tests/CalcTests.cpp" }) };
	const std::vector<TriageSuspect> suspects = TriageRankSuspects(group, commits);
	ASSERT_EQ(suspects.size(), 2u);
	EXPECT_EQ(suspects[0].subject, "touches the frame");
	EXPECT_EQ(suspects[1].subject, "touches the test");
	EXPECT_EQ(suspects[1].score, 3);
}

TEST(TriageDraft, TheBugReportHasTheEvidenceTheSuspectsAndTheRerunCommand)
{
	TriageGroup group = GroupOf("Axis.Moves", "tests/AxisTests.cpp", 12, { "src/Axis.cpp" });
	group.stack[0].line = 7;
	group.stack[0].function = "Retrigger";
	group.suites = { "unit-core", "unit-merge" };
	group.part = "unit";
	group.message = "Expected: 1\n  Actual: 2";
	group.logLines = { "tests/AxisTests.cpp:12: Failure", "Expected: 1" };
	group.screenshots = { "screens/Axis.Moves.png" };
	group.suspects = { { "abcdef0123", "feat(axis): retrigger", 4, "changes src/Axis.cpp, the top stack frame", { "src/Axis.cpp" } } };
	TriageContext context;
	context.reportStarted = "2026-11-16 02:30";
	context.commit = "bbbbbbb1234";
	context.greenStarted = "2026-11-15 02:30";
	context.greenCommit = "aaaaaaa1234";
	const std::string text = TriageBugReport(group, context);
	EXPECT_EQ(text.rfind("# Axis.Moves fails in tests/AxisTests.cpp:12", 0), 0u);
	for (const char* part : { "- Assert: tests/AxisTests.cpp:12", "Stack (top): src/Axis.cpp:7 in Retrigger", "unit-core, unit-merge (2 failures)", "commit bbbbbbb",
			"Last green: 2026-11-15 02:30, commit aaaaaaa", "## Expected vs actual", "Actual: 2", "## Evidence", "Screenshot: screens/Axis.Moves.png", "## Suspect commits",
			"1. `abcdef0` feat(axis): retrigger (changes src/Axis.cpp, the top stack frame)", "## How to rerun", "`RSCoreTests --gtest_filter=Axis.Moves`" })
		EXPECT_NE(text.find(part), std::string::npos) << part;
	group.suspects.clear();
	EXPECT_NE(TriageBugReport(group, context).find("No commit in range touches these files."), std::string::npos);
}

TEST(TriageDraft, TheRerunCommandFollowsThePartOfTheSuite)
{
	TriageGroup group = GroupOf("Axis.Moves", "", 0);
	group.part = "unit";
	EXPECT_EQ(TriageRerunCommand(group), "RSCoreTests --gtest_filter=Axis.Moves");
	group.part = "ui";
	group.suites = { "prreview" };
	EXPECT_EQ(TriageRerunCommand(group), "RedSquirrelApp --script tests\\ui\\prreview.rsui");
	group.part = "testbench";
	EXPECT_NE(TriageRerunCommand(group).find("Tests > Nightly"), std::string::npos);
}

TEST(TriageSources, ParsesGitLogRecordsWithTheirFiles)
{
	const std::string output = std::string("\x1e") + "aaa\x1f" + "Ann\x1f" + "feat(a): one\nsrc/A.cpp\nsrc/A.h\n\n\x1e" + "bbb\x1f" + "Bob\x1f" + "fix: two\n\nsrc/B.cpp\n";
	const std::vector<TriageCommit> commits = TriageParseGitLog(output);
	ASSERT_EQ(commits.size(), 2u);
	EXPECT_EQ(commits[0].sha, "aaa");
	EXPECT_EQ(commits[0].author, "Ann");
	EXPECT_EQ(commits[0].subject, "feat(a): one");
	EXPECT_EQ(commits[0].files, (std::vector<std::string>{ "src/A.cpp", "src/A.h" }));
	EXPECT_EQ(commits[1].files, (std::vector<std::string>{ "src/B.cpp" }));
}

TEST(TriageSources, ListsTheCommitsBetweenTwoRevisionsOfARealRepository)
{
	Folder folder;
	const auto git = [&](const std::vector<std::string>& arguments) { return RunProcess("git", arguments, folder.path, std::string(), std::chrono::seconds(20)); };
	if (!git({ "--version" }).Succeeded())
		GTEST_SKIP() << "git is not available";
	ASSERT_TRUE(git({ "init", "-q" }).Succeeded());
	const auto commit = [&](const std::string& file, const std::string& subject)
	{
		std::ofstream(folder.path / file) << subject;
		ASSERT_TRUE(git({ "add", "." }).Succeeded());
		ASSERT_TRUE(git({ "-c", "user.name=T", "-c", "user.email=t@example.com", "commit", "-q", "-m", subject }).Succeeded());
	};
	commit("a.txt", "first");
	const std::string green = TriageGitRevision(folder.path, "HEAD");
	EXPECT_EQ(green.size(), 40u);
	commit("b.txt", "second");
	commit("c.txt", "third");
	const std::string failed = TriageGitRevision(folder.path, "HEAD");
	const std::vector<TriageCommit> commits = TriageGitCommits(folder.path, green, failed);
	ASSERT_EQ(commits.size(), 2u);
	EXPECT_EQ(commits[0].subject, "third");   // newest first
	EXPECT_EQ(commits[0].files, (std::vector<std::string>{ "c.txt" }));
	EXPECT_EQ(commits[1].subject, "second");
	EXPECT_TRUE(TriageGitCommits(folder.path, "no-such-revision", failed).empty());
}

TEST(TriageJson, NightlyReportKeepsItsCommitAndTheResultRoundTrips)
{
	NightlyReport report;
	report.started = "2026-11-16 02:30";
	report.commit = "abc123";
	EXPECT_EQ(NightlyReportFromJson(NightlyReportToJson(report)).commit, "abc123");
	report.commit.clear();
	EXPECT_FALSE(NightlyReportToJson(report).contains("commit"));   // an old report file reads the same as before

	TriageResult result;
	result.reportStarted = "2026-11-16 02:30";
	result.failures = 2;
	TriageGroup group = GroupOf("Axis.Moves", "tests/AxisTests.cpp", 12, { "src/Axis.cpp" });
	group.flaky = true;
	group.flakySeen = 2;
	group.flakyOf = 5;
	group.suspects = { { "abc", "subject", 4, "reason", { "src/Axis.cpp" } } };
	group.draft = "# text";
	result.groups = { group };
	const TriageResult back = TriageResultFromJson(TriageResultToJson(result));
	ASSERT_EQ(back.groups.size(), 1u);
	EXPECT_EQ(back.groups[0].FlakyLabel(), "flaky, seen 2 of 5");
	EXPECT_EQ(back.groups[0].suspects[0].subject, "subject");
	EXPECT_EQ(back.groups[0].draft, "# text");
	EXPECT_EQ(back.Summary(), "2 failures in 1 group, 1 known flaky");
}

TEST(TriageDemo, TheSeededFailedNightMakesThreeGroupsOneFlakyAndRankedSuspects)
{
	Folder folder;
	TriageDemoCommits commits;
	commits.green = "aaaaaaa000";
	commits.failed = "bbbbbbb111";
	ASSERT_EQ(TriageWriteDemoReports(folder.path, commits), "");
	const NightlyStore store(folder.path);
	const std::vector<NightlyReport> kept = store.Load();   // newest first
	ASSERT_EQ(kept.size(), 5u);
	EXPECT_EQ(kept[0].started, "2026-11-16 02:30");
	EXPECT_EQ(kept[0].FailedCount(), 4);

	TriageInput input;
	input.report = kept[0];
	input.olderNewestFirst.assign(kept.begin() + 1, kept.end());
	input.readers = TriageFileReaders(folder.path);
	input.commits = [](const std::string& from, const std::string& to)
	{
		EXPECT_EQ(from, "aaaaaaa000");
		EXPECT_EQ(to, "bbbbbbb111");
		return std::vector<TriageCommit>{ CommitOf("3333333", "feat(axis): retrigger state", { "src/RetriggerState.h" }), CommitOf("2222222", "feat(axis): watch the retrigger", { "src/Watcher.cpp" }),
			CommitOf("1111111", "feat(axis): retrigger the move", { "src/Axis.cpp" }) };
	};
	const TriageResult result = RunTriage(input);
	EXPECT_EQ(result.failures, 4);
	EXPECT_EQ(result.commitsScanned, 3);
	EXPECT_EQ(result.greenStarted, "2026-11-15 02:30");
	ASSERT_EQ(result.groups.size(), 3u);
	EXPECT_EQ(result.FlakyCount(), 1);
	EXPECT_EQ(result.groups[0].test, "Axis.RetriggerKeepsTarget");
	EXPECT_EQ(result.groups[0].Failures(), 2);
	ASSERT_EQ(result.groups[0].suspects.size(), 1u);
	EXPECT_EQ(result.groups[0].suspects[0].subject, "feat(axis): retrigger the move");
	EXPECT_EQ(result.groups[1].test, "Watcher.CountsStarts");
	ASSERT_EQ(result.groups[1].suspects.size(), 2u);
	EXPECT_EQ(result.groups[1].suspects[0].subject, "feat(axis): watch the retrigger");
	ASSERT_EQ(result.groups[1].screenshots.size(), 1u);
	EXPECT_EQ(result.groups[2].test, "Io.ReadsBackSmall");
	EXPECT_EQ(result.groups[2].FlakyLabel(), "flaky, seen 2 of 5");
	EXPECT_TRUE(result.groups[2].suspects.empty());
	EXPECT_NE(result.groups[1].draft.find("Watcher.CountsStarts fails in tests/WatcherTests.cpp:9"), std::string::npos);
	EXPECT_EQ(result.Summary(), "4 failures in 3 groups, 1 known flaky");
}

TEST(TriageEval, EveryShippedCaseIsScoredPerfectly)
{
	std::string error;
	const std::vector<TriageCase> cases = ReadTriageCases(REDSQUIRREL_TRIAGE, error);
	ASSERT_EQ(error, "");
	EXPECT_GE(cases.size(), 5u);
	const TriageEvalRun run = RunTriageEval(cases);
	for (const TriageRow& row : run.rows)
	{
		EXPECT_EQ(row.missed.size(), 0u) << row.id;
		EXPECT_EQ(row.invented, 0) << row.id;
		EXPECT_EQ(row.wrong, 0) << row.id << (row.wrongLabels.empty() ? "" : " " + row.wrongLabels.front());
		EXPECT_EQ(row.suspectsHit, row.suspectsExpected) << row.id;
	}
	EXPECT_EQ(run.Found(), run.Expected());
	EXPECT_GT(run.SuspectsExpected(), 0);
	EXPECT_EQ(run.Score().rfind("Score ", 0), 0u);
}

TEST(TriageEval, TheScorerCountsMissedInventedAndWrongLabels)
{
	std::string error;
	const std::vector<TriageCase> cases = ReadTriageCases(REDSQUIRREL_TRIAGE, error);
	ASSERT_FALSE(cases.empty());
	TriageCase triageCase = cases[0];   // T01: one group of two failures, top suspect "retrigger the move"
	TriageResult result = RunTriage(triageCase.input);
	ASSERT_EQ(result.groups.size(), 1u);
	EXPECT_EQ(ScoreTriage(triageCase, result).found, 1);

	TriageResult wrong = result;
	wrong.groups[0].suites = { "unit-core" };   // the failure count differs
	wrong.groups[0].flaky = true;
	const TriageRow wrongRow = ScoreTriage(triageCase, wrong);
	EXPECT_EQ(wrongRow.found, 1);
	EXPECT_EQ(wrongRow.wrong, 2);

	TriageResult extra = result;
	extra.groups.push_back(GroupOf("Made.Up", "x.cpp", 1));
	EXPECT_EQ(ScoreTriage(triageCase, extra).invented, 1);

	TriageResult none = result;
	none.groups.clear();
	const TriageRow missed = ScoreTriage(triageCase, none);
	EXPECT_EQ(missed.missed.size(), 1u);
	EXPECT_EQ(missed.found, 0);

	TriageResult otherSuspect = result;
	otherSuspect.groups[0].suspects.clear();
	const TriageRow noSuspect = ScoreTriage(triageCase, otherSuspect);
	EXPECT_EQ(noSuspect.suspectsExpected, 1);
	EXPECT_EQ(noSuspect.suspectsHit, 0);
}

TEST(TriageEval, ACaseFileThatIsMissingOrBrokenSaysSo)
{
	Folder folder;
	std::string error;
	EXPECT_TRUE(ReadTriageCases(folder.path / "none.json", error).empty());
	EXPECT_NE(error.find("No triage case file"), std::string::npos);
	std::ofstream(folder.path / "bad.json") << "{ \"cases\": 3 }";
	EXPECT_TRUE(ReadTriageCases(folder.path / "bad.json", error).empty());
	EXPECT_NE(error.find("not a triage case file"), std::string::npos);
}
