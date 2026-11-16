#include <gtest/gtest.h>

#include <algorithm>
#include <functional>

#include "RedSquirrelBisect.h"

using namespace redsquirrel;

namespace
{
	// Runs the walk against an oracle: bad from index `badFrom` on (0-based), the indexes in `noBuild` are skipped.
	BisectWalk RunWalk(int size, int badFrom, const std::vector<int>& noBuild, std::vector<std::pair<int, BisectVerdict>>* order = nullptr)
	{
		BisectWalk walk(size);
		while (const std::optional<int> next = walk.Next())
		{
			BisectVerdict verdict = (*next >= badFrom ? BisectVerdict::Bad : BisectVerdict::Good);
			if (std::find(noBuild.begin(), noBuild.end(), *next) != noBuild.end())
				verdict = BisectVerdict::Skip;
			if (order != nullptr)
				order->push_back({ *next, verdict });
			walk.Record(*next, verdict);
		}
		return walk;
	}

	BisectResult SampleResult()
	{
		BisectResult result;
		result.good = "aaaaaaa0000000";
		result.bad = "ccccccc0000000";
		result.test = "Axis.RetriggerKeepsTarget";
		for (int number = 1; number <= 3; ++number)
		{
			BisectCommit commit;
			commit.sha = std::string(7, static_cast<char>('a' + number)) + "000";
			commit.subject = "feat(stub): change " + std::to_string(number);
			commit.author = "Ada";
			commit.date = "2026-11-1" + std::to_string(number) + "T10:00:00+01:00";
			commit.files = { "src/Stub" + std::to_string(number) + ".cpp" };
			result.range.push_back(commit);
		}
		return result;
	}
}

TEST(Bisect, BudgetIsCeilLogTwoPlusTwo)
{
	EXPECT_EQ(BisectStepBudget(0), 0);
	EXPECT_EQ(BisectStepBudget(1), 2);
	EXPECT_EQ(BisectStepBudget(2), 3);
	EXPECT_EQ(BisectStepBudget(3), 4);
	EXPECT_EQ(BisectStepBudget(8), 5);
	EXPECT_EQ(BisectStepBudget(9), 6);
	EXPECT_EQ(BisectStepBudget(10), 6);
	EXPECT_EQ(BisectStepBudget(1000), 12);
}

TEST(Bisect, RevListIsReversedToOldestFirst)
{
	const std::vector<std::string> shas = BisectParseRevList("ccc\nbbb\r\n\n  aaa  \n");
	EXPECT_EQ(shas, (std::vector<std::string>{ "aaa", "bbb", "ccc" }));
	EXPECT_TRUE(BisectParseRevList("").empty());
}

TEST(Bisect, CommitLineSplitsTheFourFields)
{
	BisectCommit commit;
	ASSERT_TRUE(BisectParseCommitLine("1a2b3c4d\x1f" "Ada Lovelace\x1f" "2026-11-12T09:30:00+01:00\x1f" "fix(axis): keep the target", commit));
	EXPECT_EQ(commit.sha, "1a2b3c4d");
	EXPECT_EQ(commit.author, "Ada Lovelace");
	EXPECT_EQ(commit.date, "2026-11-12T09:30:00+01:00");
	EXPECT_EQ(commit.subject, "fix(axis): keep the target");
	EXPECT_FALSE(BisectParseCommitLine("", commit));
}

TEST(Bisect, GitLogGivesCommitsWithFilesInTheOrderGitPrintedThem)
{
	const std::string output = std::string("\x1e") + "aaa\x1f" + "Ada\x1f" + "2026-11-12T09:00:00+01:00\x1f" + "feat(a): one\n\nsrc/A.cpp\nsrc/A.h\n"
		+ "\x1e" + "bbb\x1f" + "Bo\x1f" + "2026-11-13T09:00:00+01:00\x1f" + "fix(b): two\n\n";
	const std::vector<BisectCommit> commits = BisectParseGitLog(output);
	ASSERT_EQ(commits.size(), 2u);
	EXPECT_EQ(commits[0].sha, "aaa");
	EXPECT_EQ(commits[0].files, (std::vector<std::string>{ "src/A.cpp", "src/A.h" }));
	EXPECT_EQ(commits[1].subject, "fix(b): two");
	EXPECT_TRUE(commits[1].files.empty());
	EXPECT_TRUE(BisectParseGitLog("").empty());
}

TEST(Bisect, FilterRejectsShellCharacters)
{
	EXPECT_EQ(BisectFilterProblem("Axis.RetriggerKeepsTarget"), "");
	EXPECT_EQ(BisectFilterProblem("Axis.*:-Axis.Slow"), "");
	EXPECT_EQ(BisectFilterProblem("Suite/Test.Name/3"), "");
	EXPECT_NE(BisectFilterProblem(""), "");
	EXPECT_NE(BisectFilterProblem("Axis.A; rm -rf"), "");
	EXPECT_NE(BisectFilterProblem("Axis.\"A\""), "");
}

TEST(Bisect, FindsTheFirstBadCommitAtEveryPositionWithinTheBudget)
{
	for (int size = 1; size <= 40; ++size)
		for (int badFrom = 0; badFrom < size; ++badFrom)
		{
			const BisectWalk walk = RunWalk(size, badFrom, {});
			ASSERT_EQ(walk.State(), BisectState::Found) << size << "/" << badFrom;
			EXPECT_EQ(walk.FirstBad(), badFrom) << size << "/" << badFrom;
			EXPECT_LE(walk.Steps(), walk.Budget()) << size << "/" << badFrom;
		}
}

TEST(Bisect, TheSeededWalkOfTenCommits)
{
	// The click walk: commits 1..10, bad from 7, commit 5 does not build -> probe 5 (skip), 6 good, 8 bad, 7 bad.
	std::vector<std::pair<int, BisectVerdict>> order;
	const BisectWalk walk = RunWalk(10, 6, { 4 }, &order);
	ASSERT_EQ(order.size(), 4u);
	EXPECT_EQ(order[0], (std::pair<int, BisectVerdict>{ 4, BisectVerdict::Skip }));
	EXPECT_EQ(order[1], (std::pair<int, BisectVerdict>{ 5, BisectVerdict::Good }));
	EXPECT_EQ(order[2], (std::pair<int, BisectVerdict>{ 7, BisectVerdict::Bad }));
	EXPECT_EQ(order[3], (std::pair<int, BisectVerdict>{ 6, BisectVerdict::Bad }));
	EXPECT_EQ(walk.State(), BisectState::Found);
	EXPECT_EQ(walk.FirstBad(), 6);
	EXPECT_EQ(walk.Skipped(), 1);
	EXPECT_EQ(walk.Budget(), 6);
}

TEST(Bisect, ASkippedMiddleTriesTheNearestNeighbourAndNeverTheSameAgain)
{
	BisectWalk walk(10);
	EXPECT_EQ(*walk.Next(), 4);
	walk.Record(4, BisectVerdict::Skip);
	EXPECT_EQ(*walk.Next(), 5);   // mid + 1 first
	walk.Record(5, BisectVerdict::Skip);
	EXPECT_EQ(*walk.Next(), 3);   // then mid - 1
	walk.Record(3, BisectVerdict::Skip);
	EXPECT_EQ(*walk.Next(), 6);
}

TEST(Bisect, OnlySkippedCommitsLeftIsAmbiguousAndListsTheCandidates)
{
	// Commits 0..5; 3 and 4 do not build; the first bad one is 5 or 4 or 3 (bad from 3 really).
	const BisectWalk walk = RunWalk(6, 3, { 3, 4 });
	EXPECT_EQ(walk.State(), BisectState::Ambiguous);
	EXPECT_EQ(walk.FirstBad(), 5);
	EXPECT_EQ(walk.Candidates(), (std::vector<int>{ 3, 4, 5 }));
	EXPECT_EQ(walk.Skipped(), 2);
}

TEST(Bisect, ASkipOutsideTheFinalWindowDoesNotMakeItAmbiguous)
{
	// 2 does not build but the first bad one (4) is found with good known at 3: the skipped commit lies below the newest good one.
	const BisectWalk walk = RunWalk(8, 4, { 2 });
	EXPECT_EQ(walk.State(), BisectState::Found);
	EXPECT_EQ(walk.FirstBad(), 4);
	EXPECT_TRUE(walk.Candidates().empty());
}

TEST(Bisect, StopsWhenTheBudgetIsUsedUp)
{
	BisectWalk walk(100);
	const int budget = walk.Budget();
	for (int step = 0; step < budget; ++step)
	{
		ASSERT_TRUE(walk.Next().has_value());
		walk.Record(*walk.Next(), BisectVerdict::Skip);   // nothing ever builds
	}
	EXPECT_EQ(walk.State(), BisectState::BudgetReached);
	EXPECT_FALSE(walk.Next().has_value());
	EXPECT_EQ(walk.FirstBad(), -1);
}

TEST(Bisect, ASingleCommitRangeIsTheFirstBadCommitWithoutProbes)
{
	const BisectWalk walk(1);
	EXPECT_EQ(walk.State(), BisectState::Found);
	EXPECT_EQ(walk.FirstBad(), 0);
	EXPECT_EQ(walk.Steps(), 0);
	EXPECT_FALSE(walk.Next().has_value());
}

TEST(Bisect, RecordIgnoresIndexesOutsideTheOpenWindow)
{
	BisectWalk walk(10);
	walk.Record(5, BisectVerdict::Good);
	walk.Record(2, BisectVerdict::Bad);   // below the newest good one: ignored
	walk.Record(9, BisectVerdict::Bad);   // the bad end itself: ignored
	EXPECT_EQ(walk.Steps(), 1);
	EXPECT_EQ(walk.NewestGood(), 5);
	EXPECT_EQ(walk.OldestBad(), 9);
}

TEST(Bisect, EndNamesAndWhichOnesNeedThePerson)
{
	EXPECT_STREQ(BisectEndName(BisectEnd::FirstBad), "first-bad");
	EXPECT_STREQ(BisectEndName(BisectEnd::GoodNotGood), "needs-you");
	EXPECT_STREQ(BisectEndName(BisectEnd::BudgetReached), "budget");
	EXPECT_TRUE(BisectNeedsYou(BisectEnd::GoodNotGood));
	EXPECT_TRUE(BisectNeedsYou(BisectEnd::BadNotBad));
	EXPECT_TRUE(BisectNeedsYou(BisectEnd::EndDoesNotBuild));
	EXPECT_TRUE(BisectNeedsYou(BisectEnd::CannotRun));
	EXPECT_FALSE(BisectNeedsYou(BisectEnd::FirstBad));
	EXPECT_FALSE(BisectNeedsYou(BisectEnd::Ambiguous));
	EXPECT_FALSE(BisectNeedsYou(BisectEnd::Stopped));
}

TEST(Bisect, FinishFillsTheResultFromAFoundWalk)
{
	BisectResult result = SampleResult();
	BisectWalk walk(3);
	walk.Record(1, BisectVerdict::Bad);
	walk.Record(0, BisectVerdict::Good);
	BisectFinish(result, walk);
	EXPECT_EQ(result.end, BisectEnd::FirstBad);
	EXPECT_EQ(result.firstBadIndex, 1);
	EXPECT_EQ(result.steps, 2);
	EXPECT_EQ(result.budget, 4);
	EXPECT_TRUE(result.BudgetOk());
	ASSERT_NE(result.FirstBadCommit(), nullptr);
	EXPECT_EQ(result.FirstBadCommit()->subject, "feat(stub): change 2");
}

TEST(Bisect, WalkTextListsProbesByPosition)
{
	BisectResult result = SampleResult();
	result.tries.push_back({ "good end", -1, result.good, "base", BisectVerdict::Good, "ok", "passed", 5 });
	result.tries.push_back({ "bad end", 2, result.bad, "c3", BisectVerdict::Bad, "ok", "failed", 5 });
	result.tries.push_back({ "probe", 1, "x", "c2", BisectVerdict::Skip, "failed", "not run", 5 });
	result.tries.push_back({ "probe", 0, "y", "c1", BisectVerdict::Good, "ok", "passed", 5 });
	EXPECT_EQ(result.Walk(), "2:skip 1:good");
	EXPECT_EQ(result.Skipped(), 1);
}

TEST(Bisect, StopTextsNameTheCommit)
{
	EXPECT_EQ(BisectGoodNotGoodText("feat: x"), "The test fails at the commit you named good (feat: x), so there is no passing commit to start from.");
	EXPECT_EQ(BisectBadNotBadText("feat: y"), "The test passes at the commit you named bad (feat: y), so there is nothing to find.");
	BisectResult result = SampleResult();
	result.end = BisectEnd::GoodNotGood;
	result.problem = BisectGoodNotGoodText("feat: x");
	EXPECT_EQ(BisectHeadline(result), "Needs you: " + result.problem);
}

TEST(Bisect, WhyNamesTheParentThatPassed)
{
	BisectResult result = SampleResult();
	result.end = BisectEnd::FirstBad;
	result.firstBadIndex = 1;
	result.tries.push_back({ "probe", 0, result.range[0].sha, "feat(stub): change 1", BisectVerdict::Good, "ok", "passed", 1 });
	EXPECT_EQ(BisectWhy(result), "The test passed at the parent " + result.range[0].sha.substr(0, 7) + " and failed here.");
	EXPECT_EQ(BisectHeadline(result), "First bad commit: " + result.range[1].sha.substr(0, 7) + " feat(stub): change 2");
}

TEST(Bisect, SummaryMarkdownHasHeadlineWhyFilesAndTable)
{
	BisectResult result = SampleResult();
	result.end = BisectEnd::FirstBad;
	result.firstBadIndex = 1;
	result.steps = 1;
	result.budget = 4;
	result.tries.push_back({ "good end", -1, result.good, "base | tip", BisectVerdict::Good, "ok", "passed", 3 });
	result.tries.push_back({ "probe", 0, result.range[0].sha, result.range[0].subject, BisectVerdict::Good, "ok", "passed", 3 });
	result.tries.push_back({ "probe", 2, result.range[2].sha, result.range[2].subject, BisectVerdict::Skip, "failed", "not run", 3 });
	const std::string text = BisectSummaryMarkdown(result);
	EXPECT_NE(text.find("## First bad commit: " + result.range[1].sha.substr(0, 7) + " feat(stub): change 2"), std::string::npos);
	EXPECT_NE(text.find("`Axis.RetriggerKeepsTarget`"), std::string::npos);
	EXPECT_NE(text.find("The test passed at the parent"), std::string::npos);
	EXPECT_NE(text.find("`src/Stub2.cpp`"), std::string::npos);
	EXPECT_NE(text.find("## Bisect table"), std::string::npos);
	EXPECT_NE(text.find("| skip |"), std::string::npos);
	EXPECT_NE(text.find("base \\| tip"), std::string::npos);   // a pipe in a subject does not break the table
	EXPECT_NE(text.find("Ada"), std::string::npos);
}

TEST(Bisect, JsonRoundTripKeepsTheResult)
{
	BisectResult result = SampleResult();
	result.end = BisectEnd::Ambiguous;
	result.firstBadIndex = 2;
	result.candidates = { 1, 2 };
	result.steps = 3;
	result.budget = 4;
	result.problem = "none";
	result.tries.push_back({ "probe", 1, result.range[1].sha, "s", BisectVerdict::Skip, "failed", "not run", 12 });
	const BisectResult back = BisectResultFromJson(BisectResultToJson(result));
	EXPECT_EQ(back.end, BisectEnd::Ambiguous);
	EXPECT_EQ(back.candidates, result.candidates);
	EXPECT_EQ(back.range.size(), 3u);
	EXPECT_EQ(back.range[2].files, result.range[2].files);
	ASSERT_EQ(back.tries.size(), 1u);
	EXPECT_EQ(back.tries[0].verdict, BisectVerdict::Skip);
	EXPECT_EQ(back.tries[0].millis, 12);
	EXPECT_EQ(back.test, result.test);
}
