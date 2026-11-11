#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

#include "RedSquirrelTaskHub.h"

using namespace redsquirrel;

namespace
{
	bool WaitUntil(const std::function<bool()>& condition, double seconds = 5.0)
	{
		const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		while (!condition())
		{
			if (std::chrono::steady_clock::now() > until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		return true;
	}

	TaskHubSettings Threads(int count)
	{
		TaskHubSettings settings;
		settings.backgroundThreads = count;
		return settings;
	}
}

TEST(TaskHub, ThePoolSizeIsHonouredAndCapped)
{
	TaskHub hub(Threads(2));
	std::atomic<int> running{ 0 };
	std::atomic<int> mostAtOnce{ 0 };
	std::atomic<bool> release{ false };
	for (int index = 0; index < 6; ++index)
		hub.Submit("job", TaskKind::Checks, [&](TaskContext&)
		{
			const int now = ++running;
			int seen = mostAtOnce.load();
			while (now > seen && !mostAtOnce.compare_exchange_weak(seen, now)) {}
			while (!release.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			--running;
		});
	ASSERT_TRUE(WaitUntil([&] { return running.load() == 2; }));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));   // a third would have started by now
	EXPECT_EQ(running.load(), 2);
	const TaskSnapshot snapshot = hub.Snapshot();
	EXPECT_EQ(snapshot.active.size(), 6u);
	EXPECT_EQ(snapshot.poolSize, 2);
	release = true;
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_EQ(mostAtOnce.load(), 2);

	hub.Configure(Threads(9));
	EXPECT_EQ(hub.Snapshot().poolSize, 4);   // never more than 4
	hub.Configure(Threads(0));
	EXPECT_EQ(hub.Snapshot().poolSize, 1);
}

TEST(TaskHub, CancelReachesARunningJobAndAQueuedOne)
{
	TaskHub hub(Threads(1));
	std::atomic<bool> started{ false };
	std::atomic<bool> sawCancel{ false };
	std::atomic<bool> secondRan{ false };
	const TaskId first = hub.Submit("first", TaskKind::Index, [&](TaskContext& task)
	{
		started = true;
		while (!task.Cancelled())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		sawCancel = true;
	});
	const TaskId second = hub.Submit("second", TaskKind::Index, [&](TaskContext&) { secondRan = true; });
	ASSERT_TRUE(WaitUntil([&] { return started.load(); }));
	EXPECT_TRUE(hub.Cancel(second));   // still queued behind the first
	EXPECT_TRUE(hub.Cancel(first));
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_TRUE(sawCancel.load());
	EXPECT_FALSE(secondRan.load());
	TaskInfo info;
	ASSERT_TRUE(hub.Find(first, info));
	EXPECT_EQ(info.state, TaskState::Cancelled);
	ASSERT_TRUE(hub.Find(second, info));
	EXPECT_EQ(info.state, TaskState::Cancelled);
	EXPECT_FALSE(hub.Cancel(first));   // over
}

TEST(TaskHub, ARegisteredTasksCancelFunctionIsCalledOnce)
{
	TaskHub hub(Threads(1));
	int calls = 0;
	const TaskId id = hub.Register("Index demo", TaskKind::Index, [&calls] { ++calls; });
	hub.Update(id, 3, 10, "parsing");
	TaskInfo info;
	ASSERT_TRUE(hub.Find(id, info));
	EXPECT_EQ(info.state, TaskState::Running);
	EXPECT_TRUE(info.cancellable);
	EXPECT_EQ(info.done, 3);
	EXPECT_EQ(info.total, 10);
	EXPECT_EQ(info.message, "parsing");
	EXPECT_TRUE(hub.Cancel(id));
	EXPECT_EQ(calls, 1);
	hub.Finish(id, TaskState::Cancelled);
	EXPECT_FALSE(hub.Cancel(id));
	EXPECT_EQ(calls, 1);   // not called for a task that is over
	EXPECT_TRUE(hub.Snapshot().active.empty());
	ASSERT_EQ(hub.Snapshot().history.size(), 1u);
	EXPECT_EQ(hub.Snapshot().history[0].state, TaskState::Cancelled);
}

TEST(TaskHub, PauseHoldsQueuedJobsUntilResume)
{
	TaskHub hub(Threads(2));
	hub.Pause();
	std::atomic<int> ran{ 0 };
	hub.Submit("a", TaskKind::Atlas, [&](TaskContext&) { ++ran; });
	hub.Submit("b", TaskKind::Atlas, [&](TaskContext&) { ++ran; });
	std::this_thread::sleep_for(std::chrono::milliseconds(80));
	EXPECT_EQ(ran.load(), 0);
	EXPECT_TRUE(hub.Snapshot().paused);
	for (const TaskInfo& info : hub.Snapshot().active)
		EXPECT_EQ(info.state, TaskState::Queued);
	hub.Resume();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_EQ(ran.load(), 2);
}

TEST(TaskHub, ARunningJobCanWaitOutAPauseAndCancelEndsTheWait)
{
	TaskHub hub(Threads(1));
	std::atomic<int> steps{ 0 };
	std::atomic<bool> cancelledWhileHeld{ false };
	hub.Submit("stepper", TaskKind::Checks, [&](TaskContext& task)
	{
		for (int step = 0; step < 1000; ++step)
		{
			if (task.ShouldPause() && !task.WaitWhilePaused())
			{
				cancelledWhileHeld = true;
				return;
			}
			++steps;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	});
	ASSERT_TRUE(WaitUntil([&] { return steps.load() > 3; }));
	hub.Pause();
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	const int held = steps.load();
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_EQ(steps.load(), held);   // it stopped at its next check
	hub.CancelAll();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_TRUE(cancelledWhileHeld.load());
}

TEST(TaskHub, FailuresAndHistoryAreKept)
{
	TaskHubSettings settings = Threads(1);
	settings.historyLimit = 3;
	TaskHub hub(settings);
	hub.Submit("throws", TaskKind::Export, [](TaskContext&) { throw std::runtime_error("disk full"); });
	hub.Submit("fails", TaskKind::Export, [](TaskContext& task) { task.Fail("no access"); });
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	TaskSnapshot snapshot = hub.Snapshot();
	ASSERT_EQ(snapshot.history.size(), 2u);
	EXPECT_EQ(snapshot.history[0].title, "fails");   // newest first
	EXPECT_EQ(snapshot.history[0].state, TaskState::Failed);
	EXPECT_EQ(snapshot.history[0].message, "no access");
	EXPECT_EQ(snapshot.history[1].message, "disk full");
	for (int index = 0; index < 5; ++index)
		hub.Submit("job " + std::to_string(index), TaskKind::Flow, [](TaskContext&) {});
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	snapshot = hub.Snapshot();
	EXPECT_EQ(snapshot.history.size(), 3u);   // capped by the activity history setting
	EXPECT_EQ(snapshot.history[0].title, "job 4");
	hub.Configure([&] { TaskHubSettings smaller = settings; smaller.historyLimit = 1; return smaller; }());
	EXPECT_EQ(hub.Snapshot().history.size(), 1u);
}

TEST(TaskHub, TheSnapshotIsConsistentUnderConcurrentUpdates)
{
	TaskHub hub(Threads(4));
	std::atomic<bool> stop{ false };
	std::atomic<int> torn{ 0 };
	std::thread reader([&]
	{
		while (!stop.load())
			for (const TaskInfo& info : hub.Snapshot().active)
				if (info.state == TaskState::Running && info.total == 1000 && info.done > info.total)
					++torn;
	});
	for (int index = 0; index < 40; ++index)
		hub.Submit("count " + std::to_string(index), TaskKind::Checks, [](TaskContext& task)
		{
			for (int done = 0; done <= 1000; done += 10)
				task.Progress(done, 1000, std::to_string(done));
		});
	const TaskId registered = hub.Register("registered", TaskKind::Git);
	std::thread writer([&] { for (int done = 0; done < 2000; ++done) hub.Update(registered, done % 1000, 1000); });
	writer.join();
	hub.Finish(registered);
	ASSERT_TRUE(hub.WaitForIdle(10.0));
	stop = true;
	reader.join();
	EXPECT_EQ(torn.load(), 0);
	const TaskSnapshot snapshot = hub.Snapshot();
	EXPECT_TRUE(snapshot.active.empty());
	for (const TaskInfo& info : snapshot.history)
		if (info.title.rfind("count", 0) == 0)
			EXPECT_EQ(info.done, 1000);
	EXPECT_GT(hub.Revision(), 1u);
}

TEST(TaskHub, TheScopedTaskEndsWithTheScope)
{
	TaskHub hub(Threads(1));
	{
		ScopedTask task(hub, "scope", TaskKind::Index);
		task.Progress(1, 2, "half");
		EXPECT_EQ(hub.Snapshot().active.size(), 1u);
	}
	EXPECT_TRUE(hub.Snapshot().active.empty());
	EXPECT_EQ(hub.Snapshot().history.front().state, TaskState::Done);
	try
	{
		ScopedTask task(hub, "thrown", TaskKind::Index);
		throw std::runtime_error("x");
	}
	catch (const std::exception&) {}
	EXPECT_EQ(hub.Snapshot().history.front().state, TaskState::Failed);
}

TEST(TaskHub, LoweringThePriorityDoesNotBreakTheThread)
{
	bool lowered = false;
	std::thread worker([&] { lowered = LowerCurrentThreadPriority(); });
	worker.join();
	SUCCEED() << (lowered ? "lowered" : "not available here");
}

TEST(TaskHub, ThePoolCanShrinkAndGrowAgain)
{
	TaskHub hub(Threads(4));
	std::atomic<int> running{ 0 };
	std::atomic<bool> release{ false };
	const auto submitBlockers = [&](int count)
	{
		for (int index = 0; index < count; ++index)
			hub.Submit("blocker", TaskKind::Checks, [&](TaskContext&)
			{
				++running;
				while (!release.load())
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				--running;
			});
	};
	submitBlockers(4);
	ASSERT_TRUE(WaitUntil([&] { return running.load() == 4; }));
	release = true;
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	hub.Configure(Threads(1));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));   // the extra workers leave
	hub.Configure(Threads(4));
	release = false;
	submitBlockers(4);
	EXPECT_TRUE(WaitUntil([&] { return running.load() == 4; })) << "the grown pool lost workers";
	release = true;
	EXPECT_TRUE(hub.WaitForIdle(5.0));
}

TEST(TaskHub, ARunningJobsWaitEndsWhenItsOwnFlagIsSetWithoutNotice)
{
	TaskHub hub(Threads(1));
	hub.Pause();
	std::atomic<bool> flag{ false };
	std::atomic<bool> returned{ false };
	std::thread waiter([&] { hub.WaitWhilePaused(&flag); returned = true; });
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	flag = true;   // nobody notifies the hub
	EXPECT_TRUE(WaitUntil([&] { return returned.load(); }));
	waiter.join();
}
