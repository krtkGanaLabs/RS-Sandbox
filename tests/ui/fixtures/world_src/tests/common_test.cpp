// Tests of the common module
#include <gtest/gtest.h>
#include "../common/Config.h"
#include "../common/WorkQueue.h"
#include "../common/Units.h"

using namespace mach;

TEST(Config, ParsesALine)
{
	Config config;
	ASSERT_TRUE(config.Parse("speed=12.5"));
	EXPECT_DOUBLE_EQ(config.GetNumber("speed", 0.0), 12.5);
}

TEST(Config, FallbackForMissingKeys)
{
	Config config;
	EXPECT_DOUBLE_EQ(config.GetNumber("missing", 3.0), 3.0);
}

TEST(WorkQueue, RunsJobsInOrder)
{
	WorkQueue queue;
	int last = 0;
	queue.Push([&last] { last = 1; });
	queue.Push([&last] { last = 2; });
	queue.Drain();
	EXPECT_EQ(last, 2);
}

TEST(Units, RoundTrip)
{
	Units units;
	EXPECT_NEAR(units.ToMillimetres(units.ToPulses(12.5)), 12.5, 0.001);
}
