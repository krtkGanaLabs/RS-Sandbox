#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include <vector>

#include "RedSquirrelSlowScope.h"

using namespace redsquirrel;

// The click-script freeze watch reads the longest waiting scope of a frame from SlowFrames, not from the log text.
TEST(RedSquirrelSlowScope, LastWaitNamesTheLongestWaitingScopeOfTheFrame)
{
	SlowFrames::Begin();
	{
		const SlowScope work("draw Home");
		std::this_thread::sleep_for(std::chrono::milliseconds(15));
	}
	{
		const SlowScope wait("SELECT x", SlowKind::Wait);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	std::vector<SlowFrames::Entry> slowest;
	SlowFrames::End(slowest);
	const SlowFrames::Entry wait = SlowFrames::LastWait();
	EXPECT_EQ(wait.name, "SELECT x");
	EXPECT_TRUE(wait.waiting);
	EXPECT_GE(wait.milliseconds, 1.0);
}

TEST(RedSquirrelSlowScope, AFrameWithoutWaitingScopesHasNoLastWait)
{
	SlowFrames::Begin();
	{
		const SlowScope work("draw Home");
		std::this_thread::sleep_for(std::chrono::milliseconds(3));
	}
	std::vector<SlowFrames::Entry> slowest;
	SlowFrames::End(slowest);
	EXPECT_TRUE(SlowFrames::LastWait().name.empty());
}
