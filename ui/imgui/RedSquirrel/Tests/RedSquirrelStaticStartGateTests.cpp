#include <gtest/gtest.h>

#include "RedSquirrelStaticStartGate.h"

using namespace redsquirrel;

TEST(StaticStartGate, WaitsWhileTheBranchIsBeingReadAndTheScopeIsTheDefault)
{
	EXPECT_TRUE(StaticStartMustWait(0, false, true, false));    // Repository, not picked by anyone: git has not answered
	EXPECT_TRUE(StaticStartMustWait(1, false, true, false));    // Branch with no file list yet
	EXPECT_TRUE(StaticStartMustWait(1, true, true, false));
}

TEST(StaticStartGate, StartsAtOnceWhenGitHasAnsweredOrThereIsNothingToWaitFor)
{
	EXPECT_FALSE(StaticStartMustWait(0, false, true, true));    // read finished (empty or not)
	EXPECT_FALSE(StaticStartMustWait(1, false, true, true));
	EXPECT_FALSE(StaticStartMustWait(0, false, false, false));  // no branch checked out
	EXPECT_FALSE(StaticStartMustWait(1, false, false, false));
}

TEST(StaticStartGate, AScopePickedOnPurposeDoesNotWait)
{
	EXPECT_FALSE(StaticStartMustWait(0, true, true, false));    // Repository chosen by the person or a script
	EXPECT_FALSE(StaticStartMustWait(2, false, true, false));   // Path
	EXPECT_FALSE(StaticStartMustWait(2, true, true, false));
}
