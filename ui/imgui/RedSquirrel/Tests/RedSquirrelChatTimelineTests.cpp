#include <gtest/gtest.h>

#include "RedSquirrelChatTimeline.h"

using namespace redsquirrel;

TEST(RedSquirrelChatTimeline, NodesMapToPhases)
{
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("plan"), Phase::Planning);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("step 2"), Phase::Building);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("await_approval"), Phase::Review);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("tool_loop"), Phase::Thinking);
}

TEST(RedSquirrelChatTimeline, ReplyStreamsThenFinishesAsDone)
{
	RedSquirrelChatTimeline timeline;
	timeline.AddUserMessage("where is Retry?");
	timeline.BeginReply("anthropic:claude-sonnet-5-5");
	EXPECT_TRUE(timeline.IsBusy());
	timeline.OnStage("tool_loop", "find_symbol");
	timeline.OnStage("tool_loop", "read_file");      // same phase: detail updates, no new mark
	timeline.OnToken("In retry");
	timeline.OnAnswer("In retry.cpp:12");
	const ChatEntry& reply = timeline.Entries().back();
	EXPECT_FALSE(timeline.IsBusy());
	EXPECT_EQ(reply.text, std::string("In retry.cpp:12"));
	ASSERT_EQ(reply.phases.size(), 2u);
	EXPECT_EQ(reply.phases[0].detail, std::string("read_file"));
	EXPECT_EQ(reply.phases[1].phase, Phase::Done);
}

TEST(RedSquirrelChatTimeline, BuildRunShowsPhasesInOrderAndWaitsForDecision)
{
	RedSquirrelChatTimeline timeline;
	timeline.AddUserMessage("add a timeout");
	timeline.BeginReply("m");
	timeline.OnStage("plan", "");
	EXPECT_EQ(*timeline.CurrentPhase(), Phase::Planning);
	timeline.OnDecision({ DecisionKind::Plan, "", "add timeout", "{}" });
	const ChatEntry& reply = timeline.Entries().back();
	ASSERT_TRUE(reply.decision.has_value());
	EXPECT_EQ(reply.phases.back().phase, Phase::Review);
	EXPECT_FALSE(timeline.IsBusy());
	timeline.ResolveDecision();
	EXPECT_FALSE(timeline.Entries().back().decision.has_value());
}

TEST(RedSquirrelChatTimeline, ErrorsAreShownAndEndTheRun)
{
	RedSquirrelChatTimeline timeline;
	timeline.BeginReply("m");
	timeline.OnError("ANTHROPIC_API_KEY is not set");
	const ChatEntry& reply = timeline.Entries().back();
	EXPECT_TRUE(reply.failed);
	EXPECT_EQ(reply.phases.back().phase, Phase::Failed);
	EXPECT_FALSE(timeline.IsBusy());
}

TEST(RedSquirrelChatTimeline, CancelKeepsWhatStreamedAndEndsTheRun)
{
	RedSquirrelChatTimeline timeline;
	timeline.AddUserMessage("explain");
	timeline.BeginReply("m");
	timeline.OnStage("tool_loop", "Reading code");
	timeline.OnToken("Half an ans");
	timeline.OnCancelled();
	const ChatEntry& reply = timeline.Entries().back();
	EXPECT_TRUE(reply.cancelled);
	EXPECT_FALSE(reply.failed);
	EXPECT_EQ(reply.text, "Half an ans");
	EXPECT_TRUE(reply.phases.back().finished);
	EXPECT_FALSE(timeline.IsBusy());
}

TEST(RedSquirrelChatTimeline, NoticesAreNotRepliesAndDoNotStartARun)
{
	RedSquirrelChatTimeline timeline;
	timeline.AddNotice("Undid: fix(core): set y to 2");
	EXPECT_TRUE(timeline.Entries().back().notice);
	EXPECT_FALSE(timeline.IsBusy());
	timeline.OnToken("ignored");
	EXPECT_EQ(timeline.Entries().back().text, "Undid: fix(core): set y to 2");
}

TEST(RedSquirrelChatTimeline, SavedHistoryLoadsAsFinishedEntries)
{
	RedSquirrelChatTimeline timeline;
	timeline.AddUserMessage("old question");
	timeline.AddFinishedReply("old answer", "");
	EXPECT_FALSE(timeline.IsBusy());
	timeline.OnToken("ignored");
	EXPECT_EQ(timeline.Entries().back().text, "old answer");
	timeline.Clear();
	EXPECT_TRUE(timeline.Entries().empty());
}

TEST(RedSquirrelChatTimeline, AnswersKeepTheirCitations)
{
	RedSquirrelChatTimeline timeline;
	timeline.BeginReply("m");
	timeline.OnAnswer("It is in Axis.cpp", { { "src/Axis.cpp", 42 }, { "src/Axis.h", 0 } });
	ASSERT_EQ(timeline.Entries().back().citations.size(), 2u);
	EXPECT_EQ(timeline.Entries().back().citations[0].line, 42);
}

TEST(RedSquirrelChatTimeline, TheStartingContextStaysOnTheReply)
{
	RedSquirrelChatTimeline timeline;
	timeline.OnContext({ { "src/Axis.cpp", 40 } }, 300);
	EXPECT_TRUE(timeline.Entries().empty());
	timeline.BeginReply("m");
	timeline.OnContext({ { "src/Axis.cpp", 40 }, { "src/Axis.h", 1 } }, 300);
	timeline.OnAnswer("Done");
	EXPECT_EQ(timeline.Entries().back().contextFiles.size(), 2u);
	EXPECT_EQ(timeline.Entries().back().contextTokens, 300);
}

TEST(RedSquirrelChatTimeline, EventsWithoutAnActiveReplyAreIgnored)
{
	RedSquirrelChatTimeline timeline;
	timeline.OnToken("stray");
	timeline.OnStage("plan", "");
	EXPECT_TRUE(timeline.Entries().empty());
}

TEST(RedSquirrelChatTimeline, APictureIsFilledInWhenItArrives)
{
	RedSquirrelChatTimeline timeline;
	const size_t index = timeline.AddPicture("Drawing impact of Axis::Home...");
	EXPECT_TRUE(timeline.Entries()[index].isPicture);
	EXPECT_FALSE(timeline.Entries()[index].picture.has_value());
	ExplainView view;
	view.kind = "impact";
	view.title = "Who depends on Axis::Home";
	timeline.SetPicture(index, view);
	EXPECT_EQ(timeline.Entries()[index].text, "Who depends on Axis::Home");
	ASSERT_TRUE(timeline.Entries()[index].picture.has_value());
	const size_t failed = timeline.AddPicture("Drawing calls of Nothing...");
	timeline.SetPictureFailed(failed, "No symbol called Nothing");
	EXPECT_TRUE(timeline.Entries()[failed].failed);
	timeline.SetPicture(99, view);   // out of range: ignored
}
