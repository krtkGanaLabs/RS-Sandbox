#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelAgentMcpApproval.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	class McpApprovalFiles : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_mcpapproval_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder);
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		void WriteCards(const Json& cards)
		{
			std::ofstream(AgentMcpPendingPath(folder), std::ios::binary | std::ios::trunc) << Json{ { "version", 1 }, { "job", "j-1" }, { "cards", cards } }.dump(2);
		}

		static Json Card(int id, const std::string& tool)
		{
			return { { "id", id }, { "tool", tool }, { "question", "Post comment to Azure DevOps?" }, { "accept", "Post comment" },
				{ "arguments", { { "text", "Looks fine" } } }, { "time", "2026-11-16T10:00:00Z" }, { "executor", "mcp" } };
		}

		std::filesystem::path folder;
	};
}

TEST_F(McpApprovalFiles, ACardReadsBackWithItsToolArgumentsAndExecutor)
{
	WriteCards(Json::array({ Card(1, "ado.comment") }));
	const std::vector<AgentMcpApprovalCard> cards = AgentMcpReadCards(folder);
	ASSERT_EQ(cards.size(), 1u);
	EXPECT_EQ(cards[0].id, 1);
	EXPECT_EQ(cards[0].tool, "ado.comment");
	EXPECT_EQ(cards[0].accept, "Post comment");
	EXPECT_EQ(cards[0].executor, "mcp");
	EXPECT_EQ(cards[0].arguments["text"], "Looks fine");
}

TEST_F(McpApprovalFiles, ACardFileWithoutIdsGetsPositionsAsIds)
{
	Json old = Card(1, "ado.comment");
	old.erase("id");
	Json second = Card(2, "ado.link");
	second.erase("id");
	WriteCards(Json::array({ old, second }));
	const std::vector<AgentMcpApprovalCard> cards = AgentMcpReadCards(folder);
	ASSERT_EQ(cards.size(), 2u);
	EXPECT_EQ(cards[0].id, 1);
	EXPECT_EQ(cards[1].id, 2);
}

TEST_F(McpApprovalFiles, AMissingOrDamagedFileReadsAsNothing)
{
	EXPECT_TRUE(AgentMcpReadCards(folder).empty());
	EXPECT_TRUE(AgentMcpReadAnswers(folder).empty());
	EXPECT_FALSE(AgentMcpNextPending(folder).has_value());
	std::ofstream(AgentMcpPendingPath(folder), std::ios::binary) << "{ not json";
	std::ofstream(AgentMcpAnswerPath(folder), std::ios::binary) << "[1, 2";
	EXPECT_TRUE(AgentMcpReadCards(folder).empty());
	EXPECT_TRUE(AgentMcpReadAnswers(folder).empty());
}

TEST_F(McpApprovalFiles, ADeclinedAnswerRoundTrips)
{
	WriteCards(Json::array({ Card(1, "ado.comment") }));
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(folder, 1, kMcpAnswerDeclined, "2026-11-16T10:05:00Z", error)) << error;
	const std::vector<AgentMcpApprovalAnswer> answers = AgentMcpReadAnswers(folder);
	ASSERT_EQ(answers.size(), 1u);
	EXPECT_EQ(answers[0].id, 1);
	EXPECT_EQ(answers[0].tool, "ado.comment");
	EXPECT_EQ(answers[0].answer, "declined");
	EXPECT_EQ(answers[0].time, "2026-11-16T10:05:00Z");
	EXPECT_EQ(AgentMcpAnswerFor(folder, 1), "declined");
}

TEST_F(McpApprovalFiles, AnApprovedAnswerRoundTripsAndLeavesNoTemporaryFile)
{
	WriteCards(Json::array({ Card(1, "ado.comment") }));
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(folder, 1, kMcpAnswerApproved, "t", error)) << error;
	EXPECT_EQ(AgentMcpAnswerFor(folder, 1), "approved");
	EXPECT_FALSE(std::filesystem::exists(AgentMcpAnswerPath(folder).string() + ".tmp"));
}

TEST_F(McpApprovalFiles, ACardIsAnsweredOnlyOnce)
{
	WriteCards(Json::array({ Card(1, "ado.comment") }));
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(folder, 1, kMcpAnswerDeclined, "t", error));
	EXPECT_FALSE(AgentMcpWriteAnswer(folder, 1, kMcpAnswerApproved, "t2", error));
	EXPECT_NE(error.find("answered already"), std::string::npos);
	EXPECT_EQ(AgentMcpAnswerFor(folder, 1), "declined");
}

TEST_F(McpApprovalFiles, AnUnknownCardOrAnswerWordIsRefusedAndWritesNothing)
{
	WriteCards(Json::array({ Card(1, "ado.comment") }));
	std::string error;
	EXPECT_FALSE(AgentMcpWriteAnswer(folder, 7, kMcpAnswerApproved, "t", error));
	EXPECT_NE(error.find("no card 7"), std::string::npos);
	EXPECT_FALSE(AgentMcpWriteAnswer(folder, 1, "maybe", "t", error));
	EXPECT_FALSE(std::filesystem::exists(AgentMcpAnswerPath(folder)));
}

TEST_F(McpApprovalFiles, TheNextPendingCardSkipsTheAnsweredOnes)
{
	WriteCards(Json::array({ Card(1, "ado.comment"), Card(2, "ado.link") }));
	ASSERT_TRUE(AgentMcpNextPending(folder).has_value());
	EXPECT_EQ(AgentMcpNextPending(folder)->id, 1);
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(folder, 1, kMcpAnswerApproved, "t", error));
	ASSERT_TRUE(AgentMcpNextPending(folder).has_value());
	EXPECT_EQ(AgentMcpNextPending(folder)->tool, "ado.link");
	ASSERT_TRUE(AgentMcpWriteAnswer(folder, 2, kMcpAnswerDeclined, "t", error));
	EXPECT_FALSE(AgentMcpNextPending(folder).has_value());
	EXPECT_EQ(AgentMcpReadAnswers(folder).size(), 2u);
}
