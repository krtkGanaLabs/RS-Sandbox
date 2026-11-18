#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelClipboardQueue.h"

using namespace redsquirrel;

namespace
{
	// A write that waits for the test to open a gate, and records what it was asked to write.
	struct GatedWriter
	{
		std::mutex lock;
		std::condition_variable changed;
		bool open = false;
		bool started = false;
		std::vector<std::string> written;
		std::map<std::string, bool> wantedAtEnd;   // per text: was it still the newest when its write ended

		ClipboardWriteOutcome Write(const std::string& text, const ClipboardWriteQueue::StillWanted& stillWanted)
		{
			std::unique_lock<std::mutex> guard(lock);
			started = true;
			changed.notify_all();
			changed.wait(guard, [this] { return open; });
			written.push_back(text);
			guard.unlock();
			ClipboardWriteOutcome outcome;
			outcome.verified = true;
			outcome.attempts = 1;
			const bool wanted = stillWanted();
			guard.lock();
			wantedAtEnd[text] = wanted;
			guard.unlock();
			return outcome;
		}

		void WaitStarted()
		{
			std::unique_lock<std::mutex> guard(lock);
			changed.wait(guard, [this] { return started; });
		}

		void Open()
		{
			{
				std::lock_guard<std::mutex> guard(lock);
				open = true;
			}
			changed.notify_all();
		}
	};

	std::vector<ClipboardWriteResult> TakeAll(ClipboardWriteQueue& queue)
	{
		std::vector<ClipboardWriteResult> all;
		ClipboardWriteResult result;
		while (queue.TakeResult(result))
			all.push_back(result);
		return all;
	}
}

TEST(ClipboardWriteQueue, NewestRequestWinsAndOlderOnesAreSuperseded)
{
	GatedWriter gate;
	ClipboardWriteQueue queue([&gate](const std::string& text, const ClipboardWriteQueue::StillWanted& wanted) { return gate.Write(text, wanted); }, false);
	const std::uint64_t first = queue.Submit("one");
	gate.WaitStarted();   // "one" is being written
	const std::uint64_t second = queue.Submit("two");
	const std::uint64_t third = queue.Submit("three");
	EXPECT_LT(first, second);
	EXPECT_LT(second, third);
	gate.Open();
	queue.WaitUntilIdle();

	ASSERT_EQ(gate.written.size(), 2u);   // "two" never reached the clipboard
	EXPECT_EQ(gate.written[0], "one");
	EXPECT_EQ(gate.written[1], "three");
	const std::vector<ClipboardWriteResult> results = TakeAll(queue);
	ASSERT_EQ(results.size(), 3u);
	bool sawFirst = false, sawSecond = false, sawThird = false;
	for (const ClipboardWriteResult& result : results)
	{
		if (result.sequence == first) { sawFirst = true; EXPECT_TRUE(result.superseded); }
		if (result.sequence == second) { sawSecond = true; EXPECT_TRUE(result.superseded); EXPECT_FALSE(result.outcome.verified); }
		if (result.sequence == third) { sawThird = true; EXPECT_FALSE(result.superseded); EXPECT_TRUE(result.outcome.verified); EXPECT_EQ(result.bytes, 5u); }
	}
	EXPECT_TRUE(sawFirst && sawSecond && sawThird);
}

TEST(ClipboardWriteQueue, TheWriteInFlightLearnsThatItIsNoLongerWanted)
{
	GatedWriter gate;
	ClipboardWriteQueue queue([&gate](const std::string& text, const ClipboardWriteQueue::StillWanted& wanted) { return gate.Write(text, wanted); }, false);
	queue.Submit("old");
	gate.WaitStarted();
	queue.Submit("new");
	gate.Open();
	queue.WaitUntilIdle();
	EXPECT_FALSE(gate.wantedAtEnd["old"]);
	EXPECT_TRUE(gate.wantedAtEnd["new"]);
}

TEST(ClipboardWriteQueue, NewestUnfinishedTextIsOnlyKnownWhileTheWriteIsOpen)
{
	GatedWriter gate;
	ClipboardWriteQueue queue([&gate](const std::string& text, const ClipboardWriteQueue::StillWanted& wanted) { return gate.Write(text, wanted); }, false);
	std::string text;
	EXPECT_FALSE(queue.NewestUnfinishedText(text));
	queue.Submit("pending text");
	ASSERT_TRUE(queue.NewestUnfinishedText(text));
	EXPECT_EQ(text, "pending text");
	gate.Open();
	queue.WaitUntilIdle();
	EXPECT_FALSE(queue.NewestUnfinishedText(text));
}

TEST(ClipboardWriteQueue, SubmitDoesNotWaitForASlowWrite)
{
	GatedWriter gate;
	ClipboardWriteQueue queue([&gate](const std::string& text, const ClipboardWriteQueue::StillWanted& wanted) { return gate.Write(text, wanted); }, false);
	const auto begin = std::chrono::steady_clock::now();
	queue.Submit("a");
	queue.Submit("b");
	const auto spent = std::chrono::steady_clock::now() - begin;
	EXPECT_LT(spent, std::chrono::milliseconds(500));   // the gate is still closed: the write is blocked, the caller is not
	gate.Open();
	queue.WaitUntilIdle();
}

TEST(ClipboardWriteQueue, InlineModeWritesInSubmitAndReportsAtOnce)
{
	std::vector<std::string> written;
	ClipboardWriteQueue queue([&written](const std::string& text, const ClipboardWriteQueue::StillWanted&)
	{
		written.push_back(text);
		ClipboardWriteOutcome outcome;
		outcome.verified = true;
		return outcome;
	}, true);
	const std::uint64_t sequence = queue.Submit("now");
	ASSERT_EQ(written.size(), 1u);
	ClipboardWriteResult result;
	ASSERT_TRUE(queue.TakeResult(result));
	EXPECT_EQ(result.sequence, sequence);
	EXPECT_TRUE(result.outcome.verified);
	EXPECT_FALSE(result.superseded);
	EXPECT_FALSE(queue.TakeResult(result));
}

TEST(ClipboardWriteQueue, AFailedWriteIsReportedWithItsNote)
{
	ClipboardWriteQueue queue([](const std::string&, const ClipboardWriteQueue::StillWanted&)
	{
		ClipboardWriteOutcome outcome;
		outcome.attempts = 7;
		outcome.note = "busy";
		return outcome;
	}, false);
	queue.Submit("x");
	queue.WaitUntilIdle();
	ClipboardWriteResult result;
	ASSERT_TRUE(queue.TakeResult(result));
	EXPECT_FALSE(result.outcome.verified);
	EXPECT_EQ(result.outcome.attempts, 7);
	EXPECT_EQ(result.outcome.note, "busy");
}

// The action log (RedSquirrelActionLog.h) gets one entry per clipboard write: the size and the source, never the text.
TEST(ClipboardWriteQueue, EveryWriteIsOneActionLogEntryWithoutTheText)
{
	ActionLogShutdown();
	ActionLogClearMemory();
	for (const bool onCallerThread : { false, true })
	{
		ActionLogClearMemory();
		ClipboardWriteQueue queue([](const std::string&, const ClipboardWriteQueue::StillWanted&)
		{
			ClipboardWriteOutcome outcome;
			outcome.verified = true;
			outcome.attempts = 2;
			return outcome;
		}, onCallerThread);
		queue.Submit("a secret token=abc123 on the clipboard");
		queue.WaitUntilIdle();
		const std::vector<ActionEntry> entries = ActionLogRecent();
		ASSERT_EQ(entries.size(), 1u) << onCallerThread;
		EXPECT_EQ(entries[0].kind, ActionKind::Clipboard);
		EXPECT_EQ(entries[0].source, ActionSource::Person);
		EXPECT_EQ(entries[0].target, "clipboard");
		EXPECT_EQ(entries[0].result, "ok");
		EXPECT_EQ(entries[0].note, "38 bytes, 2 attempt(s)");
		EXPECT_EQ(entries[0].note.find("abc123"), std::string::npos);
	}
	ActionLogClearMemory();
}
