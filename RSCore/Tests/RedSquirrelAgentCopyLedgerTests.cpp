#include <gtest/gtest.h>

#include "RedSquirrelAgentCopyLedger.h"

using namespace redsquirrel;

TEST(AgentCopyLedger, AskedThenArrivedThenWrittenIsOk)
{
	AgentCopyLedger ledger;
	ledger.Begin("k", 0.0);
	EXPECT_EQ(ledger.Last(), "waiting");
	EXPECT_TRUE(ledger.Pending());
	EXPECT_TRUE(ledger.Arrived("k", true, "", 1.0));
	EXPECT_EQ(ledger.Last(), "waiting");
	ledger.Written("k", true);
	EXPECT_EQ(ledger.Last(), "ok");
	EXPECT_FALSE(ledger.Pending());
}

TEST(AgentCopyLedger, FailedCommandNamesTheReason)
{
	AgentCopyLedger ledger;
	ledger.Begin("k", 0.0);
	EXPECT_TRUE(ledger.Arrived("k", false, "Unknown symbol", 1.0));
	EXPECT_EQ(ledger.Last(), "failed:the context command failed: Unknown symbol");
	EXPECT_FALSE(ledger.Pending());
}

TEST(AgentCopyLedger, SecondAnswerForTheSameKeyIsIgnored)
{
	AgentCopyLedger ledger;
	ledger.Begin("k", 0.0);
	EXPECT_TRUE(ledger.Arrived("k", true, "", 1.0));
	ledger.Written("k", true);
	EXPECT_FALSE(ledger.Arrived("k", false, "late", 2.0));
	EXPECT_EQ(ledger.Last(), "ok");
	EXPECT_FALSE(ledger.Arrived("never asked", true, "", 2.0));
}

TEST(AgentCopyLedger, BusyClipboardFailsExplicitly)
{
	AgentCopyLedger ledger;
	ledger.Begin("k", 0.0);
	ledger.Arrived("k", true, "", 1.0);
	ledger.Written("k", false);
	EXPECT_EQ(ledger.Last(), "failed:the clipboard stayed busy");
}

TEST(AgentCopyLedger, UnansweredCopyExpires)
{
	AgentCopyLedger ledger;
	ledger.Begin("a", 0.0);
	ledger.Begin("b", 20.0);
	const auto expired = ledger.Expire(26.0, 25.0);
	ASSERT_EQ(expired.size(), 1u);
	EXPECT_EQ(expired[0], "a");
	EXPECT_EQ(ledger.Find("a")->stage, AgentCopyLedger::Stage::Failed);
	EXPECT_EQ(ledger.Find("b")->stage, AgentCopyLedger::Stage::Asked);
	EXPECT_TRUE(ledger.Expire(27.0, 25.0).empty());   // not twice
}

TEST(AgentCopyLedger, NewBeginReplacesAnOldFailure)
{
	AgentCopyLedger ledger;
	ledger.Begin("k", 0.0);
	ledger.Arrived("k", false, "x", 1.0);
	ledger.Begin("k", 2.0);
	EXPECT_EQ(ledger.Last(), "waiting");
	EXPECT_EQ(ledger.Find("k")->stage, AgentCopyLedger::Stage::Asked);
}

TEST(AgentCopyLedger, SupersededCopyEndsWithoutChangingTheLastResult)
{
	AgentCopyLedger ledger;
	ledger.Begin("old", 0.0);
	ledger.Begin("new", 1.0);
	ledger.Superseded("old");
	EXPECT_EQ(ledger.Find("old")->stage, AgentCopyLedger::Stage::Done);
	EXPECT_EQ(ledger.Last(), "waiting");   // the newer copy still decides
	ledger.Arrived("new", true, "", 2.0);
	ledger.Written("new", true);
	EXPECT_EQ(ledger.Last(), "ok");
	ledger.Superseded("new");   // a finished copy stays finished
	EXPECT_EQ(ledger.Find("new")->stage, AgentCopyLedger::Stage::Done);
	EXPECT_TRUE(ledger.Expire(100.0, 25.0).empty());
}
