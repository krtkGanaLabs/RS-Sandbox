#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <mutex>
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
		hub.Submit("job", TaskKind::Git, [&](TaskContext&)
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
	{
		if (info.title.rfind("count", 0) == 0)
		{
			EXPECT_EQ(info.done, 1000);
		}
	}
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
			hub.Submit("blocker", TaskKind::Git, [&](TaskContext&)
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

namespace
{
	SubmitOptions Lane(TaskLane lane, const std::string& key = std::string(), double stallSeconds = 0.0)
	{
		SubmitOptions options;
		options.lane = lane;
		options.key = key;
		options.stallSeconds = stallSeconds;
		return options;
	}

	// A job that reports it started and then waits for the gate.
	TaskHub::Job Gated(std::atomic<int>& started, std::shared_future<void> gate, std::vector<std::string>* order = nullptr, std::mutex* orderMutex = nullptr, const std::string& name = std::string())
	{
		return [&started, gate, order, orderMutex, name](TaskContext&)
		{
			if (order != nullptr)
			{
				std::lock_guard<std::mutex> lock(*orderMutex);
				order->push_back(name);
			}
			++started;
			gate.wait();
		};
	}

	struct ClockGuard
	{
		std::atomic<double> now{ 1000.0 };
		ClockGuard() { TaskHub::SetClockForTests([this] { return now.load(); }); }
		~ClockGuard() { TaskHub::SetClockForTests(nullptr); }
	};
}

TEST(TaskHub, LaneNamesAndDefaultLanes)
{
	EXPECT_STREQ(TaskLaneName(TaskLane::Interactive), "interactive");
	EXPECT_STREQ(TaskLaneName(TaskLane::Normal), "normal");
	EXPECT_STREQ(TaskLaneName(TaskLane::Background), "background");
	EXPECT_EQ(DefaultLane(TaskKind::Index), TaskLane::Background);
	EXPECT_EQ(DefaultLane(TaskKind::Checks), TaskLane::Background);
	EXPECT_EQ(DefaultLane(TaskKind::Git), TaskLane::Normal);
	EXPECT_EQ(DefaultLane(TaskKind::Ado), TaskLane::Normal);
	EXPECT_EQ(DefaultLane(TaskKind::Atlas), TaskLane::Normal);
	EXPECT_EQ(DefaultLane(TaskKind::Flow), TaskLane::Normal);
	EXPECT_EQ(DefaultLane(TaskKind::Export), TaskLane::Normal);
	EXPECT_EQ(DefaultLane(TaskKind::Model), TaskLane::Background);   // the local model loads and restarts in the background
	EXPECT_STREQ(TaskKindName(TaskKind::Model), "model");
}

TEST(TaskHub, SubmitWithoutOptionsUsesTheDefaultLane)
{
	TaskHub hub(Threads(1));
	hub.Pause();
	const TaskId index = hub.Submit("i", TaskKind::Index, [](TaskContext&) {});
	const TaskId git = hub.Submit("g", TaskKind::Git, [](TaskContext&) {});
	TaskInfo info;
	ASSERT_TRUE(hub.Find(index, info));
	EXPECT_EQ(info.lane, TaskLane::Background);
	ASSERT_TRUE(hub.Find(git, info));
	EXPECT_EQ(info.lane, TaskLane::Normal);
	hub.Resume();
	EXPECT_TRUE(hub.WaitForIdle(5.0));
}

TEST(TaskHub, InteractiveQueuedAfterBackgroundRunsFirst)
{
	TaskHub hub(Threads(1));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	std::vector<std::string> order;
	std::mutex orderMutex;
	hub.Submit("blocker", TaskKind::Git, Gated(started, release.get_future().share()), Lane(TaskLane::Normal));
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 1; }));
	auto record = [&](const std::string& name)
	{
		return [&, name](TaskContext&) { std::lock_guard<std::mutex> lock(orderMutex); order.push_back(name); };
	};
	hub.Submit("background", TaskKind::Index, record("background"), Lane(TaskLane::Background));
	hub.Submit("normal", TaskKind::Git, record("normal"), Lane(TaskLane::Normal));
	hub.Submit("interactive", TaskKind::Git, record("interactive"), Lane(TaskLane::Interactive));
	release.set_value();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	ASSERT_EQ(order.size(), 3u);
	EXPECT_EQ(order[0], "interactive");
	EXPECT_EQ(order[1], "normal");
	EXPECT_EQ(order[2], "background");
}

TEST(TaskHub, AReservedWorkerKeepsOneSlotFreeForClicks)
{
	TaskHub hub(Threads(2));
	std::promise<void> release;
	const std::shared_future<void> gate = release.get_future().share();
	std::atomic<int> backgroundStarted{ 0 };
	std::atomic<int> interactiveStarted{ 0 };
	hub.Submit("bg1", TaskKind::Index, Gated(backgroundStarted, gate));
	hub.Submit("bg2", TaskKind::Index, Gated(backgroundStarted, gate));
	ASSERT_TRUE(WaitUntil([&] { return backgroundStarted.load() >= 1; }));
	std::this_thread::sleep_for(std::chrono::milliseconds(40));
	EXPECT_EQ(backgroundStarted.load(), 1) << "the second Background job took the reserved worker";
	hub.Submit("click", TaskKind::Git, Gated(interactiveStarted, gate), Lane(TaskLane::Interactive));
	EXPECT_TRUE(WaitUntil([&] { return interactiveStarted.load() == 1; })) << "the click waited for a Background job";
	EXPECT_EQ(backgroundStarted.load(), 1);
	release.set_value();
	EXPECT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_EQ(backgroundStarted.load(), 2);   // the second one ran once the pool was free
}

TEST(TaskHub, APoolOfOneStillRunsBackgroundWork)
{
	TaskHub hub(Threads(1));
	std::atomic<int> ran{ 0 };
	hub.Submit("bg", TaskKind::Index, [&](TaskContext&) { ++ran; });
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_EQ(ran.load(), 1);
}

TEST(TaskHub, ANormalJobWaitingOverTenSecondsIsTakenLikeInteractive)
{
	ClockGuard clock;
	TaskHub hub(Threads(1));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	std::vector<std::string> order;
	std::mutex orderMutex;
	hub.Submit("blocker", TaskKind::Git, Gated(started, release.get_future().share()), Lane(TaskLane::Normal));
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 1; }));
	auto record = [&](const std::string& name)
	{
		return [&, name](TaskContext&) { std::lock_guard<std::mutex> lock(orderMutex); order.push_back(name); };
	};
	hub.Submit("old normal", TaskKind::Git, record("old"), Lane(TaskLane::Normal));
	clock.now = clock.now.load() + 11.0;
	hub.Submit("click", TaskKind::Git, record("click"), Lane(TaskLane::Interactive));
	hub.Submit("young normal", TaskKind::Git, record("young"), Lane(TaskLane::Normal));
	release.set_value();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	ASSERT_EQ(order.size(), 3u);
	EXPECT_EQ(order[0], "old");     // aged, and queued before the click
	EXPECT_EQ(order[1], "click");
	EXPECT_EQ(order[2], "young");
}

TEST(TaskHub, AYoungNormalJobDoesNotOvertakeAnInteractiveOne)
{
	ClockGuard clock;
	TaskHub hub(Threads(1));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	std::vector<std::string> order;
	std::mutex orderMutex;
	hub.Submit("blocker", TaskKind::Git, Gated(started, release.get_future().share()), Lane(TaskLane::Normal));
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 1; }));
	auto record = [&](const std::string& name)
	{
		return [&, name](TaskContext&) { std::lock_guard<std::mutex> lock(orderMutex); order.push_back(name); };
	};
	hub.Submit("normal", TaskKind::Git, record("normal"), Lane(TaskLane::Normal));
	clock.now = clock.now.load() + 9.0;
	hub.Submit("click", TaskKind::Git, record("click"), Lane(TaskLane::Interactive));
	release.set_value();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	ASSERT_EQ(order.size(), 2u);
	EXPECT_EQ(order[0], "click");
}

TEST(TaskHub, ASameKeyWhileQueuedMergesIntoOneJob)
{
	TaskHub hub(Threads(1));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	std::atomic<int> ran{ 0 };
	hub.Submit("blocker", TaskKind::Git, Gated(started, release.get_future().share()), Lane(TaskLane::Normal));
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 1; }));
	const TaskId first = hub.Submit("status", TaskKind::Git, [&](TaskContext&) { ++ran; }, Lane(TaskLane::Normal, "git.status:repo"));
	const TaskId second = hub.Submit("status again", TaskKind::Git, [&](TaskContext&) { ran += 100; }, Lane(TaskLane::Normal, "git.status:repo"));
	const TaskId other = hub.Submit("other repo", TaskKind::Git, [&](TaskContext&) { ran += 1000; }, Lane(TaskLane::Normal, "git.status:other"));
	EXPECT_EQ(first, second);
	EXPECT_NE(first, other);
	release.set_value();
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_EQ(ran.load(), 1001);   // the dropped job never ran
}

TEST(TaskHub, ASameKeyAfterTheJobStartedQueuesANewOne)
{
	TaskHub hub(Threads(2));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	const TaskId first = hub.Submit("status", TaskKind::Git, Gated(started, release.get_future().share()), Lane(TaskLane::Normal, "k"));
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 1; }));
	const TaskId second = hub.Submit("status", TaskKind::Git, [&](TaskContext&) { ++started; }, Lane(TaskLane::Normal, "k"));
	EXPECT_NE(first, second);
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 2; }));
	release.set_value();
	EXPECT_TRUE(hub.WaitForIdle(5.0));
}

TEST(TaskHub, ASilentRunningJobShowsAsStalledUntilItReports)
{
	ClockGuard clock;
	TaskHub hub(Threads(2));
	std::promise<void> release;
	std::atomic<int> started{ 0 };
	std::atomic<bool> report{ false };
	std::atomic<bool> reported{ false };
	const TaskId id = hub.Submit("slow", TaskKind::Git, [&](TaskContext& task)
	{
		++started;
		while (!report.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		task.Message("still here");
		reported = true;
		release.get_future().wait();
	}, Lane(TaskLane::Normal, std::string(), 30.0));
	const TaskId unwatched = hub.Submit("no limit", TaskKind::Git, Gated(started, std::promise<void>().get_future().share()), Lane(TaskLane::Normal));
	(void)unwatched;
	ASSERT_TRUE(WaitUntil([&] { return started.load() == 2; }));
	TaskInfo info;
	ASSERT_TRUE(hub.Find(id, info));
	EXPECT_DOUBLE_EQ(info.lastProgressAt, info.startedAt);
	EXPECT_FALSE(info.stalled);
	clock.now = clock.now.load() + 31.0;
	ASSERT_TRUE(hub.Find(id, info));
	EXPECT_TRUE(info.stalled);
	for (const TaskInfo& entry : hub.Snapshot().active)
		EXPECT_EQ(entry.stalled, (entry.id == id)) << entry.title;   // the job without a limit never stalls
	report = true;
	ASSERT_TRUE(WaitUntil([&] { return reported.load(); }));
	ASSERT_TRUE(hub.Find(id, info));
	EXPECT_FALSE(info.stalled);
	EXPECT_GT(info.lastProgressAt, info.startedAt);
	hub.CancelAll();
	release.set_value();
}

// ---- ParkScope: a Background job that waits for a person gives its slot back ----

namespace
{
	SubmitOptions BackgroundLane()
	{
		SubmitOptions options;
		options.lane = TaskLane::Background;
		return options;
	}
}

TEST(TaskHubParkScope, ParkedBackgroundJobsStillLetANewBackgroundJobStart)
{
	TaskHub hub(Threads(3));
	std::atomic<int> parkedJobs{ 0 };
	std::atomic<bool> release{ false };
	for (int index = 0; index < 2; ++index)   // N - 1 jobs; worker 0 never takes Background work
		hub.Submit("waits for a person", TaskKind::Checks, [&](TaskContext&)
		{
			TaskHub::ParkScope park(hub);
			++parkedJobs;
			while (!release.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}, BackgroundLane());
	ASSERT_TRUE(WaitUntil([&] { return parkedJobs.load() == 2; }));
	EXPECT_EQ(hub.ParkedCount(), 2);
	std::atomic<bool> started{ false };
	hub.Submit("new background job", TaskKind::Checks, [&](TaskContext&) { started = true; }, BackgroundLane());
	EXPECT_TRUE(WaitUntil([&] { return started.load(); }));
	release = true;
	ASSERT_TRUE(hub.WaitForIdle(5.0));
}

TEST(TaskHubParkScope, ExtraWorkersAreCappedAtFour)
{
	TaskHub hub(Threads(4));
	std::atomic<int> parkedJobs{ 0 };
	std::atomic<bool> release{ false };
	for (int index = 0; index < 12; ++index)
		hub.Submit("waits for a person", TaskKind::Checks, [&](TaskContext&)
		{
			TaskHub::ParkScope park(hub);
			++parkedJobs;
			while (!release.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}, BackgroundLane());
	// 4 pool workers + 4 extra = 8 threads; one stays reserved, so 7 Background jobs can park and the rest wait.
	ASSERT_TRUE(WaitUntil([&] { return parkedJobs.load() == 7; }));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));   // an eighth would have started by now
	EXPECT_EQ(parkedJobs.load(), 7);
	EXPECT_EQ(hub.ParkedCount(), 7);
	EXPECT_EQ(hub.LiveWorkerCount(), 4 + TaskHub::kMaxExtraWorkers);
	release = true;
	ASSERT_TRUE(hub.WaitForIdle(5.0));
}

TEST(TaskHubParkScope, ExtraWorkersLeaveAfterUnpark)
{
	TaskHub hub(Threads(2));
	std::atomic<bool> parkedNow{ false };
	std::atomic<bool> unpark{ false };
	hub.Submit("waits for a person", TaskKind::Checks, [&](TaskContext&)
	{
		{
			TaskHub::ParkScope park(hub);
			parkedNow = true;
			while (!unpark.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}, BackgroundLane());
	ASSERT_TRUE(WaitUntil([&] { return parkedNow.load(); }));
	std::atomic<bool> extraRan{ false };
	hub.Submit("needs the extra worker", TaskKind::Checks, [&](TaskContext&) { extraRan = true; }, BackgroundLane());
	ASSERT_TRUE(WaitUntil([&] { return extraRan.load(); }));
	EXPECT_EQ(hub.LiveWorkerCount(), 3);
	unpark = true;
	ASSERT_TRUE(hub.WaitForIdle(5.0));
	EXPECT_TRUE(WaitUntil([&] { return hub.ParkedCount() == 0 && hub.LiveWorkerCount() == 2; }));
}

TEST(TaskHubParkScope, OffAWorkerThreadItDoesNothing)
{
	TaskHub hub(Threads(2));
	{
		TaskHub::ParkScope park(hub);
		EXPECT_EQ(hub.ParkedCount(), 0);
	}
	std::thread outsider([&]
	{
		TaskHub::ParkScope park(hub);
		EXPECT_EQ(hub.ParkedCount(), 0);
	});
	outsider.join();
	EXPECT_EQ(hub.ParkedCount(), 0);
	EXPECT_EQ(hub.LiveWorkerCount(), 0);
}

TEST(TaskHub, ShutdownNamesEveryJoinedWorkerWithItsTime)
{
	TaskHub hub(Threads(2));
	std::atomic<int> started{ 0 };
	for (int index = 0; index < 2; ++index)
		hub.Submit("job", TaskKind::Git, [&](TaskContext& context)
		{
			++started;
			while (!context.Cancelled())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		});
	ASSERT_TRUE(WaitUntil([&] { return (started.load() >= 1); }));
	const int workersBefore = hub.LiveWorkerCount();
	hub.Shutdown();
	const std::vector<std::string> joins = hub.LastShutdownJoins();
	EXPECT_EQ(static_cast<int>(joins.size()), workersBefore);
	for (const std::string& line : joins)
		EXPECT_NE(line.find(" ms"), std::string::npos) << line;
}

TEST(TaskHub, ShutdownJoinsTheWorkersAndMayBeCalledAgain)
{
	TaskHub hub(Threads(2));
	std::atomic<int> started{ 0 };
	std::atomic<int> finished{ 0 };
	for (int index = 0; index < 4; ++index)
		hub.Submit("job", TaskKind::Git, [&](TaskContext& context)
		{
			++started;
			while (!context.Cancelled())
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			++finished;
		});
	ASSERT_TRUE(WaitUntil([&] { return (started.load() >= 1); }));
	hub.Shutdown();
	hub.Shutdown();   // again: nothing left to join
	EXPECT_EQ(finished.load(), started.load());   // every job that began saw the cancel and ended before Shutdown returned
	// A job submitted afterwards does not start a worker again; the destructor then has nothing left to do.
	std::atomic<bool> ran{ false };
	hub.Submit("late", TaskKind::Git, [&](TaskContext&) { ran = true; });
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	EXPECT_FALSE(ran.load());
}
