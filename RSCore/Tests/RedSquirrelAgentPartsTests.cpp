#include <gtest/gtest.h>

#include "RedSquirrelAgentParts.h"

using namespace redsquirrel;

namespace
{
	const std::string kPacket =
		"# Review story/1 against its story\n\nTask text.\n\n"
		"## Answer format\n\nFindings, one per line.\n\n"
		"## Contents\n\n- Story\n- Callers\n\n"
		"## C1 Story\n\nText with a fence:\n```\n## not a heading\n```\n\n"
		"## Callers\n\nnone";
	const std::string kWithId = kPacket + "\n\nContent id: abc123def456\n";
}

TEST(AgentParts, TheLeadTextAndEverySectionIsOnePart)
{
	const AgentPacketParts split = SplitAgentPacket(kWithId);
	ASSERT_EQ(split.parts.size(), 5u);
	EXPECT_EQ(split.parts[0].id, "header");
	EXPECT_EQ(split.parts[1].id, "answer_format");
	EXPECT_EQ(split.parts[2].id, "contents");
	EXPECT_EQ(split.parts[3].title, "Story");   // "C1 " only orders the cards
	EXPECT_EQ(split.parts[3].id, "story");
	EXPECT_EQ(split.parts[4].id, "callers");
	EXPECT_EQ(split.tail, "\n\nContent id: abc123def456\n");
}

TEST(AgentParts, AHeadingInsideACodeFenceIsNotAPart)
{
	const AgentPacketParts split = SplitAgentPacket(kWithId);
	EXPECT_NE(split.parts[3].text.find("## not a heading"), std::string::npos);
}

TEST(AgentParts, NothingOffGivesTheOriginalTextByteForByte)
{
	EXPECT_EQ(ComposeAgentPacket(SplitAgentPacket(kWithId), {}), kWithId);
	EXPECT_EQ(ComposeAgentPacket(SplitAgentPacket(kPacket), {}), kPacket);
}

TEST(AgentParts, ALeftOutPartShrinksTheTextAndDropsTheIdLine)
{
	const AgentPacketParts split = SplitAgentPacket(kWithId);
	const std::string text = ComposeAgentPacket(split, { "answer_format", "callers" });
	EXPECT_EQ(text.find("## Answer format"), std::string::npos);
	EXPECT_EQ(text.find("## Callers"), std::string::npos);
	EXPECT_NE(text.find("## Contents"), std::string::npos);
	EXPECT_EQ(text.find("Content id:"), std::string::npos);
	EXPECT_NE(text.find("Left out on purpose by the sender: Answer format, Callers."), std::string::npos);
	EXPECT_LT(AgentPacketKeptSize(split, { "answer_format" }), split.Size());
	EXPECT_EQ(AgentPacketKeptSize(split, {}), split.Size());
}

TEST(AgentParts, TwoSectionsWithTheSameHeadingGetDifferentIds)
{
	const AgentPacketParts split = SplitAgentPacket("## Files\n\na\n\n## Files\n\nb");
	ASSERT_EQ(split.parts.size(), 2u);
	EXPECT_NE(split.parts[0].id, split.parts[1].id);
}

TEST(AgentParts, ATextWithoutHeadingsIsOneHeaderPartAndAnEmptyTextHasNone)
{
	EXPECT_EQ(SplitAgentPacket("just text").parts.size(), 1u);
	EXPECT_TRUE(SplitAgentPacket("").parts.empty());
}
