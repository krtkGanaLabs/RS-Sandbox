#include <gtest/gtest.h>

#include <thread>

#include "RedSquirrelMailbox.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

TEST(RedSquirrelMailbox, AClosedMailboxAnswersWithItsClosingReply)
{
	SteeringMailbox box;
	box.Close("not running");
	const auto result = box.Send("hello", 10ms);
	EXPECT_EQ(result.outcome, SteeringMailbox::Outcome::Closed);
	EXPECT_EQ(result.reply, "not running");
}

TEST(RedSquirrelMailbox, ARequestNotTakenInTimeIsWithdrawn)
{
	SteeringMailbox box;
	box.Open();
	EXPECT_EQ(box.Send("hello", 20ms).outcome, SteeringMailbox::Outcome::NotTaken);
	EXPECT_FALSE(box.Take().has_value());   // gone: the worker never sees it
}

TEST(RedSquirrelMailbox, TheWorkerTakesAndAnswers)
{
	SteeringMailbox box;
	box.Open();
	std::jthread worker([&]
	{
		for (int attempt = 0; attempt < 200; ++attempt)
		{
			if (const auto request = box.Take())
			{
				std::this_thread::sleep_for(50ms);   // longer than the sender's wait: it waits on
				box.Answer("took " + *request);
				return;
			}
			std::this_thread::sleep_for(1ms);
		}
	});
	const auto result = box.Send("note", 500ms);
	EXPECT_EQ(result.outcome, SteeringMailbox::Outcome::Answered);
	EXPECT_EQ(result.reply, "took note");
}

TEST(RedSquirrelMailbox, ClosingWhileProcessingStillAnswersTheSender)
{
	SteeringMailbox box;
	std::optional<SteeringMailbox::Result> result;
	std::jthread sender;   // outside the scope: it must outlive the close it waits for
	{
		SteeringMailbox::OpenScope open(box, "finished");
		sender = std::jthread([&] { result = box.Send("note", 500ms); });
		while (!box.Take())
			std::this_thread::sleep_for(1ms);
	}   // the scope ends without an answer
	sender.join();
	ASSERT_TRUE(result.has_value());
	EXPECT_EQ(result->outcome, SteeringMailbox::Outcome::Closed);
	EXPECT_EQ(result->reply, "finished");
}

TEST(RedSquirrelMailbox, AnAnswerSurvivesAnImmediateClose)
{
	for (int round = 0; round < 50; ++round)   // the close races the sender waking up
	{
		SteeringMailbox box;
		std::optional<SteeringMailbox::Result> result;
		std::jthread sender;
		{
			SteeringMailbox::OpenScope open(box, "finished");
			sender = std::jthread([&] { result = box.Send("note", 500ms); });
			std::optional<std::string> request;
			while (!(request = box.Take()))
				std::this_thread::sleep_for(std::chrono::microseconds(100));
			box.Answer("took it");
		}
		sender.join();
		ASSERT_TRUE(result.has_value());
		EXPECT_EQ(result->outcome, SteeringMailbox::Outcome::Answered);
		EXPECT_EQ(result->reply, "took it");
	}
}
