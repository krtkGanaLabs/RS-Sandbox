#include <gtest/gtest.h>

#include "RedSquirrelWaiting.h"

using namespace redsquirrel;

namespace
{
	WaitingFacts Facts(double elapsed)
	{
		WaitingFacts facts;
		facts.what = "Reading your branches";
		facts.elapsed = elapsed;
		return facts;
	}
}

TEST(Waiting, PhasesFollowTheTime)
{
	EXPECT_EQ(WaitingPhaseFor(0.0), WaitingPhase::Quick);
	EXPECT_EQ(WaitingPhaseFor(1.9), WaitingPhase::Quick);
	EXPECT_EQ(WaitingPhaseFor(2.0), WaitingPhase::Caption);
	EXPECT_EQ(WaitingPhaseFor(19.9), WaitingPhase::Caption);
	EXPECT_EQ(WaitingPhaseFor(20.0), WaitingPhase::Slow);
	EXPECT_EQ(WaitingPhaseFor(600.0), WaitingPhase::Slow);
}

TEST(Waiting, ARepeatedWaitIsQuietFirstThenSaysWhatItWaitsFor)
{
	EXPECT_TRUE(DescribeWaiting(Facts(1.0)).caption.empty());
	const WaitingText caption = DescribeWaiting(Facts(5.4));
	EXPECT_EQ(caption.caption, "Reading your branches...  \xC2\xB7  5 s");
	EXPECT_FALSE(caption.offerRetry);
	EXPECT_TRUE(caption.title.empty());
}

TEST(Waiting, RetryComesAfterTwentySecondsAndNotBefore)
{
	EXPECT_FALSE(DescribeWaiting(Facts(19.99)).offerRetry);
	const WaitingText slow = DescribeWaiting(Facts(20.0));
	EXPECT_TRUE(slow.offerRetry);
	EXPECT_EQ(slow.title, "Still waiting: reading your branches");
	EXPECT_EQ(slow.reason, "It is taking longer than usual");
}

TEST(Waiting, TheReasonNamesTheBlockerWithItsProgress)
{
	WaitingFacts facts = Facts(30.0);
	facts.blocker = "the index";
	facts.done = 63;
	facts.total = 100;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Waiting for the index 63 %");
	facts.total = 0;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Waiting for the index");
}

TEST(Waiting, AQueuedJobSaysHowManyAreAhead)
{
	WaitingFacts facts = Facts(25.0);
	facts.queued = true;
	facts.ahead = 3;
	facts.blocker = "the index";
	EXPECT_EQ(DescribeWaiting(facts).reason, "Waiting for a free worker (3 ahead)");
	facts.ahead = 0;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Waiting for a free worker");
	facts.ahead = -1;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Waiting for a free worker");
}

TEST(Waiting, AReasonTheCallerKnowsWins)
{
	WaitingFacts facts = Facts(25.0);
	facts.reason = "Azure DevOps not answering";
	facts.queued = true;
	facts.ahead = 2;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Azure DevOps not answering");
}

TEST(Waiting, AStalledJobAndKnownProgressHaveTheirOwnWords)
{
	WaitingFacts facts = Facts(40.0);
	facts.stalled = true;
	EXPECT_EQ(DescribeWaiting(facts).reason, "It has not reported anything for a while");
	facts.stalled = false;
	facts.done = 1;
	facts.total = 4;
	EXPECT_EQ(DescribeWaiting(facts).reason, "Working 25 %");
}

TEST(Waiting, ProgressIsShownInTheCaptionOnlyWhileItIsKnown)
{
	WaitingFacts facts = Facts(10.0);
	facts.done = 5;
	facts.total = 10;
	EXPECT_EQ(DescribeWaiting(facts).caption, "Reading your branches... 50 %  \xC2\xB7  10 s");
	EXPECT_EQ(WaitingPercent(15, 10), " 100 %");
	EXPECT_EQ(WaitingPercent(-3, 10), " 0 %");
	EXPECT_EQ(WaitingPercent(3, 0), "");
}

TEST(Waiting, ElapsedTimeIsWrittenInSecondsAndMinutes)
{
	EXPECT_EQ(FormatWaitingElapsed(0.4), "0 s");
	EXPECT_EQ(FormatWaitingElapsed(59.9), "59 s");
	EXPECT_EQ(FormatWaitingElapsed(65.0), "1 min 5 s");
}

TEST(Waiting, QueuePositionCountsBetterLanesAndOlderJobs)
{
	const std::vector<WaitingQueueEntry> active = {
		{ 1, 1, 100.0, false },   // runs
		{ 2, 2, 90.0, true },     // background, oldest, but a worse lane
		{ 3, 1, 101.0, true },    // normal, older
		{ 4, 1, 102.0, true },    // the one asked about
		{ 5, 0, 110.0, true },    // interactive: before it, though younger
		{ 6, 1, 103.0, true },    // younger
	};
	EXPECT_EQ(WaitingAhead(active, 4), 2);
	EXPECT_EQ(WaitingAhead(active, 5), 0);
	EXPECT_EQ(WaitingAhead(active, 2), 4);
	EXPECT_EQ(WaitingAhead(active, 1), 0);    // running
	EXPECT_EQ(WaitingAhead(active, 99), -1);  // unknown or finished
}
