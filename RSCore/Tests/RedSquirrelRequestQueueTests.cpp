#include <gtest/gtest.h>

#include <string>

#include "RedSquirrelRequestQueue.h"

using namespace redsquirrel;

namespace
{
	using Queue = RequestQueue<int>;

	Queue::Request Read(const std::string& kind, int work)
	{
		Queue::Request request;
		request.title = kind;
		request.kind = kind;
		request.work = work;
		return request;
	}

	Queue::Request Write(const std::string& title, int work, const std::string& exclusive = std::string())
	{
		Queue::Request request;
		request.title = title;
		request.kind = title;
		request.write = true;
		request.exclusive = exclusive;
		request.work = work;
		return request;
	}
}

TEST(RequestQueue, ANewerReadOfTheSameKindReplacesAQueuedOne)
{
	Queue queue;
	EXPECT_EQ(queue.Offer(Read("history", 1)).verdict, Queue::Verdict::Queued);
	EXPECT_EQ(queue.Offer(Read("read", 2)).verdict, Queue::Verdict::Queued);
	EXPECT_EQ(queue.Offer(Read("history", 3)).verdict, Queue::Verdict::Replaced);
	ASSERT_EQ(queue.Size(), 2u);
	Queue::Request next;
	ASSERT_TRUE(queue.Take(next));
	EXPECT_EQ(next.work, 3);
}

TEST(RequestQueue, WritesAreNeverCoalescedAndKeepTheirOrder)
{
	Queue queue;
	queue.Offer(Write("delete a", 1));
	queue.Offer(Write("delete a", 2));
	queue.Offer(Write("delete b", 3));
	ASSERT_EQ(queue.Size(), 3u);
	Queue::Request next;
	for (int expected = 1; expected <= 3; ++expected)
	{
		ASSERT_TRUE(queue.Take(next));
		EXPECT_EQ(next.work, expected);
	}
	EXPECT_FALSE(queue.Take(next));
}

TEST(RequestQueue, AReadAfterAWriteWaitsBehindIt)
{
	Queue queue;
	queue.Offer(Read("read", 1));
	queue.Offer(Write("fetch", 2));
	EXPECT_EQ(queue.Offer(Read("read", 3)).verdict, Queue::Verdict::Queued);
	ASSERT_EQ(queue.Size(), 3u);
	Queue::Request next;
	queue.Take(next);
	EXPECT_EQ(next.work, 1);
	queue.Take(next);
	EXPECT_EQ(next.work, 2);
	queue.Take(next);
	EXPECT_EQ(next.work, 3);
}

TEST(RequestQueue, ASecondWriteOfTheSameOperationIsRefusedWithAReason)
{
	Queue queue;
	EXPECT_EQ(queue.Offer(Write("fetch origin", 1, "fetch:origin")).verdict, Queue::Verdict::Queued);
	const Queue::Result again = queue.Offer(Write("fetch origin", 2, "fetch:origin"));
	EXPECT_EQ(again.verdict, Queue::Verdict::Refused);
	EXPECT_FALSE(again.reason.empty());
	Queue::Request next;
	ASSERT_TRUE(queue.Take(next));   // now running
	EXPECT_EQ(queue.Offer(Write("fetch origin", 3, "fetch:origin")).verdict, Queue::Verdict::Refused);
	queue.Idle();
	EXPECT_EQ(queue.Offer(Write("fetch origin", 4, "fetch:origin")).verdict, Queue::Verdict::Queued);
}

TEST(RequestQueue, AFullQueueRefusesInsteadOfDropping)
{
	Queue queue;
	for (std::size_t index = 0; index < Queue::kMaxWaiting; ++index)
		EXPECT_EQ(queue.Offer(Write("w" + std::to_string(index), 0)).verdict, Queue::Verdict::Queued);
	EXPECT_EQ(queue.Offer(Write("one more", 0)).verdict, Queue::Verdict::Refused);
	EXPECT_EQ(queue.Offer(Read("read", 0)).verdict, Queue::Verdict::Refused);
}
