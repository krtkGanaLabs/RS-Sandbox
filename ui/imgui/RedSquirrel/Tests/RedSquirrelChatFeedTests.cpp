#include <gtest/gtest.h>

#include "RedSquirrelChatFeed.h"
#include "RedSquirrelDiffModel.h"

using namespace redsquirrel;

namespace
{
	ChatEvent Event(ChatEventKind kind, std::string nodeName = {}, std::string text = {}, NodeState state = NodeState::Running)
	{
		ChatEvent event;
		event.conversationId = "chat-1";
		event.kind = kind;
		event.nodeName = std::move(nodeName);
		event.text = std::move(text);
		event.state = state;
		return event;
	}
}

TEST(RedSquirrelChatFeed, FlowStepsBecomePhasesAndTextStreams)
{
	RedSquirrelChatTimeline timeline;
	RedSquirrelChatFeed feed(timeline);
	timeline.AddUserMessage("Clamp the target");
	timeline.BeginReply("Build");

	EXPECT_FALSE(feed.Apply(Event(ChatEventKind::Started)));
	feed.Apply(Event(ChatEventKind::Step, "Plan"));
	EXPECT_EQ(timeline.CurrentPhase(), Phase::Planning);
	ChatEvent tool = Event(ChatEventKind::ToolCall, {}, "callers {\"symbol\":\"Move\"}");
	tool.detail = "Axis::Home  motion/Axis.cpp:5";
	feed.Apply(tool);
	EXPECT_EQ(timeline.Entries().back().phases.back().detail, "callers {\"symbol\":\"Move\"} -> Axis::Home  motion/Axis.cpp:5");
	EXPECT_TRUE(feed.Apply(Event(ChatEventKind::Text, {}, "1. Clamp")));
	EXPECT_EQ(timeline.Entries().back().text, "1. Clamp");
	feed.Apply(Event(ChatEventKind::Step, "Plan", {}, NodeState::Done));   // only running steps add a pill

	EXPECT_TRUE(feed.Apply(Event(ChatEventKind::Waiting, "Approve plan", "1. Clamp the target in Move")));
	ASSERT_TRUE(timeline.Entries().back().decision.has_value());
	EXPECT_EQ(timeline.Entries().back().decision->kind, DecisionKind::Plan);
	EXPECT_EQ(timeline.Entries().back().decision->text, "1. Clamp the target in Move");
	EXPECT_TRUE(RedSquirrelChatFeed::EndsWork(ChatEventKind::Waiting));
	EXPECT_FALSE(RedSquirrelChatFeed::EndsWork(ChatEventKind::Text));
}

TEST(RedSquirrelChatFeed, AChangeWaitsAsADiffAndTheAnswerEndsTheReply)
{
	RedSquirrelChatTimeline timeline;
	RedSquirrelChatFeed feed(timeline);
	timeline.BeginReply("Build");
	feed.Apply(Event(ChatEventKind::Step, "Change"));
	EXPECT_EQ(timeline.CurrentPhase(), Phase::Building);
	feed.Apply(Event(ChatEventKind::Waiting, "Approve change", "Clamp\n--- a/x.cpp\n+++ b/x.cpp\n@@ -1 +1 @@\n-a\n+b\n"));
	EXPECT_EQ(timeline.Entries().back().decision->kind, DecisionKind::Change);

	timeline.ResolveDecision();
	timeline.BeginReply("Build");
	EXPECT_TRUE(feed.Apply(Event(ChatEventKind::Finished, {}, "Approved:\nClamp")));
	EXPECT_FALSE(timeline.IsBusy());
	EXPECT_EQ(timeline.Entries().back().text, "Approved:\nClamp");
}

TEST(RedSquirrelChatFeed, ErrorsAndCancelEndTheReply)
{
	RedSquirrelChatTimeline timeline;
	RedSquirrelChatFeed feed(timeline);
	timeline.BeginReply("Ask");
	feed.Apply(Event(ChatEventKind::Paused, {}, "The model server answered 401: invalid key"));
	EXPECT_TRUE(timeline.Entries().back().failed);
	EXPECT_FALSE(timeline.IsBusy());

	timeline.BeginReply("Ask");
	feed.Apply(Event(ChatEventKind::Cancelled));
	EXPECT_TRUE(timeline.Entries().back().cancelled);
}

TEST(RedSquirrelChatFeed, TheTraceKeepsTheTokensOfEachStep)
{
	RedSquirrelChatTimeline timeline;
	RedSquirrelChatFeed feed(timeline);
	timeline.BeginReply("Build");
	ChatEvent started = Event(ChatEventKind::Started);
	started.run = 7;
	started.detail = "Build";
	feed.Apply(started);
	ChatEvent finished = Event(ChatEventKind::Finished, {}, "Done");
	finished.run = 7;
	finished.usage = { 900, 120, 0, 400 };
	finished.nodeTokens = { { 3, "Plan", { 600, 80, 0, 400 }, 2 }, { 5, "Change", { 300, 40, 0, 0 }, 1 } };
	feed.Apply(finished);
	const RunTrace* trace = feed.Trace("7");
	ASSERT_NE(trace, nullptr);
	EXPECT_EQ(trace->usage.input, 900);
	ASSERT_EQ(trace->nodeTokens.size(), 2u);
	EXPECT_EQ(trace->nodeTokens[0].name, "Plan");
	EXPECT_EQ(trace->nodeTokens[0].calls, 2);
	EXPECT_EQ(trace->nodeTokens[1].usage.output, 40);
}

TEST(RedSquirrelChatFeed, NewFlowNodeNamesMapToPhases)
{
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("Plan"), Phase::Planning);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("Change"), Phase::Building);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("Approve change"), Phase::Review);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("Answer"), Phase::Thinking);
	EXPECT_EQ(RedSquirrelChatTimeline::PhaseForNode("await_plan"), Phase::Review);   // older runs still read
}

TEST(RedSquirrelDiffModel, AnAgentsDiffIsSplitPerFile)
{
	const std::vector<DiffFile> files = FilesFromUnified(
		"Clamp targets in both axes\n"
		"--- a/motion/Axis.cpp\n+++ b/motion/Axis.cpp\n@@ -5,1 +5,1 @@\n-    Move(0);\n+    Move(Clamp(0));\n"
		"--- a/motion/Axis.h\n+++ b/motion/Axis.h\n@@ -3,1 +3,2 @@\n     void Home();\n+    int Clamp(int target);\n");
	ASSERT_EQ(files.size(), 2u);
	EXPECT_EQ(files[0].relPath, "motion/Axis.cpp");
	EXPECT_EQ(files[0].added, 1);
	EXPECT_EQ(files[0].removed, 1);
	EXPECT_EQ(files[1].relPath, "motion/Axis.h");
	EXPECT_EQ(files[1].added, 1);
	EXPECT_EQ(files[1].removed, 0);
	EXPECT_TRUE(FilesFromUnified("No diff here, just words.").empty());
}
