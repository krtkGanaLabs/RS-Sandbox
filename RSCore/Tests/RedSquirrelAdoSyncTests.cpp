// AdoSync's modes, refresh rules and stop paths with a stand-in reader, so they run without the recorded demo
// (RedSquirrelAdoTests.cpp needs REDSQUIRREL_DEMO_DATA). Found by the mutation sweep (tools/mutation).
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>
#include <array>
#include <cstdio>

#include "RSCore.h"
#include "RedSquirrelAdoSync.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
using namespace redsquirrel::ado;

namespace
{
	const AdoTarget kTarget{ "Contoso-DevOps", "APACE", "APACE" };

	// Answers the sign-in read, then 500 for everything else, so every pass ends with the error "ADO answered 500".
	struct StubReader
	{
		std::atomic<int> calls{ 0 };
		std::mutex gate;
		std::condition_variable opened;
		bool blockFirst = false;
		bool released = true;

		AdoFetch Fetch()
		{
			return [this](const std::string& url) {
				++calls;
				{
					std::unique_lock lock(gate);
					if (blockFirst && calls == 1)
						opened.wait(lock, [this] { return released; });
				}
				FetchReply reply;
				if (url.find("connectionData") != std::string::npos)
				{
					reply.status = 200;
					reply.body = R"({"authenticatedUser":{"providerDisplayName":"Stub User"}})";
				}
				else
					reply.status = 500;
				return reply;
			};
		}

		void Release()
		{
			{
				std::lock_guard lock(gate);
				released = true;
			}
			opened.notify_all();
		}
	};

	template <typename Done>
	bool WaitFor(Done done)
	{
		for (int wait = 0; wait < 300; ++wait)
		{
			if (done())
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return false;
	}

	class AdoSyncStubTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_adosync";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			store = std::make_unique<AdoStore>(core.GetDatabase());
		}

		void TearDown() override
		{
			store.reset();
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		AdoSyncSetup Setup(AdoFetch fetch, int interval = 3600, int idleAfter = 600) const
		{
			return { repository.id, kTarget, {}, std::move(fetch), std::chrono::seconds(interval), std::chrono::seconds(idleAfter) };
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		std::unique_ptr<AdoStore> store;
	};
}

TEST(AdoSyncMode, TheSettingNamesRoundTripAndAnUnknownOneIsAuto)
{
	EXPECT_EQ(AdoSyncModeFrom("off"), AdoSyncMode::Off);
	EXPECT_EQ(AdoSyncModeFrom("manual"), AdoSyncMode::Manual);
	EXPECT_EQ(AdoSyncModeFrom("auto"), AdoSyncMode::Auto);
	EXPECT_EQ(AdoSyncModeFrom(""), AdoSyncMode::Auto);
	EXPECT_EQ(AdoSyncModeFrom("sometimes"), AdoSyncMode::Auto);
	for (const AdoSyncMode mode : { AdoSyncMode::Auto, AdoSyncMode::Manual, AdoSyncMode::Off })
		EXPECT_EQ(AdoSyncModeFrom(AdoSyncModeName(mode)), mode);
	EXPECT_STREQ(AdoSyncModeName(AdoSyncMode::Off), "off");
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Auto, true), AdoSyncMode::Off) << "offline holds the sync off";
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Manual, false), AdoSyncMode::Manual);
}

TEST_F(AdoSyncStubTest, ManualRunsOnRefreshOnlyAndOffIgnoresIt)
{
	StubReader reader;
	AdoSync sync(*store, Setup(reader.Fetch()), AdoSyncMode::Manual);
	EXPECT_TRUE(sync.Status().canFetch);
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	EXPECT_EQ(reader.calls, 0) << "manual: nothing runs on its own";

	sync.RefreshNow();
	ASSERT_TRUE(WaitFor([&] { return sync.Snapshot()->triedAt > 0 && !sync.Status().syncing; }));
	EXPECT_EQ(sync.Status().error, "ADO answered 500");
	EXPECT_EQ(sync.Status().mode, AdoSyncMode::Manual);
	const int afterOne = reader.calls;
	EXPECT_GE(afterOne, 2);

	sync.SetMode(AdoSyncMode::Off);
	sync.RefreshNow();   // off: ignored
	std::this_thread::sleep_for(std::chrono::milliseconds(150));
	EXPECT_EQ(reader.calls, afterOne);

	sync.RefreshOnce();   // a person's one read still runs while off, and the mode stays off
	ASSERT_TRUE(WaitFor([&] { return reader.calls > afterOne && !sync.Status().syncing; }));
	EXPECT_EQ(sync.Status().mode, AdoSyncMode::Off);
}

TEST_F(AdoSyncStubTest, WithoutAReaderNothingRunsAndStatusSaysSo)
{
	AdoSync sync(*store, Setup(nullptr, 0, 600), AdoSyncMode::Auto);
	sync.RefreshOnce();   // nothing happens without a reader
	std::this_thread::sleep_for(std::chrono::milliseconds(150));   // and Auto does not try by itself either
	EXPECT_FALSE(sync.Status().canFetch);
	EXPECT_EQ(sync.Snapshot()->triedAt, 0);
	EXPECT_TRUE(sync.Status().error.empty());
	EXPECT_FALSE(sync.Status().syncing);
}

TEST_F(AdoSyncStubTest, AutoRunsWhenDueAndSomeoneIsThereAndPausesWhenNobodyIs)
{
	StubReader busy;
	{
		AdoSync sync(*store, Setup(busy.Fetch(), 0, 600), AdoSyncMode::Auto);
		EXPECT_TRUE(WaitFor([&] { return busy.calls > 0; })) << "due at once, and the window was just opened";
	}
	StubReader idle;
	store->Forget(repository.id);
	{
		AdoSync sync(*store, Setup(idle.Fetch(), 0, 0), AdoSyncMode::Auto);   // nobody has been there for 0 seconds
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		EXPECT_EQ(idle.calls, 0);
	}
	StubReader notDue;
	store->Forget(repository.id);
	{
		AdoSync sync(*store, Setup(notDue.Fetch(), 3600, 600), AdoSyncMode::Auto);
		ASSERT_TRUE(WaitFor([&] { return notDue.calls > 0 && !sync.Status().syncing; })) << "no copy yet: the first pass is due";
		const int first = notDue.calls;
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		EXPECT_EQ(notDue.calls, first) << "the next one is an interval away";
	}
	StubReader manual;
	store->Forget(repository.id);
	{
		AdoSync sync(*store, Setup(manual.Fetch(), 0, 600), AdoSyncMode::Manual);
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		EXPECT_EQ(manual.calls, 0) << "only Auto runs by itself";
	}
}

TEST_F(AdoSyncStubTest, SwitchingOffDuringAPassStopsItWithoutWritingTheDatabase)
{
	StubReader reader;
	reader.blockFirst = true;
	reader.released = false;
	AdoSync sync(*store, Setup(reader.Fetch()), AdoSyncMode::Manual);
	sync.RefreshNow();
	ASSERT_TRUE(WaitFor([&] { return reader.calls == 1; }));
	EXPECT_TRUE(sync.Status().syncing);

	sync.SetMode(AdoSyncMode::Off);   // while the first read is still out
	reader.Release();
	ASSERT_TRUE(WaitFor([&] { return !sync.Status().syncing; }));
	EXPECT_EQ(sync.Snapshot()->error, "stopped");
	EXPECT_EQ(reader.calls, 1) << "no read starts after the stop";
	EXPECT_FALSE(store->Load(repository.id).has_value()) << "a stopped pass writes nothing";
	EXPECT_EQ(sync.Status().mode, AdoSyncMode::Off);
}

TEST_F(AdoSyncStubTest, AOneOffReadWhileOffIsNotStoppedByTheOffSwitch)
{
	StubReader reader;
	AdoSync sync(*store, Setup(reader.Fetch()), AdoSyncMode::Off);
	sync.RefreshOnce();
	ASSERT_TRUE(WaitFor([&] { return sync.Snapshot()->triedAt > 0 && !sync.Status().syncing; }));
	EXPECT_EQ(sync.Snapshot()->error, "ADO answered 500") << "it ran to the end, not 'stopped'";
	EXPECT_TRUE(store->Load(repository.id).has_value()) << "a finished pass is saved";
}

// Timing of a whole replay sync of the recorded world (threading slice B5). Prints, asserts only that it worked.
#ifdef REDSQUIRREL_WORLD_ADO
#include "RedSquirrelAdoRecorded.h"

TEST_F(AdoSyncStubTest, BenchFullReplaySyncOfTheWorld)
{
	using Clock = std::chrono::steady_clock;
	const auto milliseconds = [](Clock::duration span) { return std::chrono::duration<double, std::milli>(span).count(); };
	std::mutex gate;
	Clock::time_point lastCallEnd = Clock::now();
	double longestGap = 0.0;
	int fetches = 0;
	const AdoFetch recorded = RecordedFetch(REDSQUIRREL_WORLD_ADO);
	const AdoFetch timed = [&](const std::string& url)
	{
		std::lock_guard lock(gate);
		longestGap = std::max(longestGap, milliseconds(Clock::now() - lastCallEnd));   // work between two reads: parsing, building
		++fetches;
		FetchReply reply = recorded(url);
		lastCallEnd = Clock::now();
		return reply;
	};
	const AdoTarget target = DemoTarget();
	const auto started = Clock::now();
	lastCallEnd = started;
	const AdoSnapshot direct = SyncOnce(target, {}, timed, {});
	const double directMs = milliseconds(Clock::now() - started);
	ASSERT_TRUE(direct.error.empty()) << direct.error;

	AdoSyncSetup setup = Setup(timed);
	setup.target = target;
	fetches = 0;
	longestGap = 0.0;
	const auto syncStarted = Clock::now();
	lastCallEnd = syncStarted;
	AdoSync sync(*store, setup, AdoSyncMode::Manual);
	sync.RefreshNow();
	ASSERT_TRUE(WaitFor([&] { return sync.Snapshot()->fetchedAt > 0 && !sync.Status().syncing; }));
	const double syncMs = milliseconds(Clock::now() - syncStarted);
	std::printf("[bench] SyncOnce %.1f ms; AdoSync full pass %.1f ms; fetches %d; longest gap between reads on the network thread %.2f ms; tail after last read %.2f ms\n",
		directMs, syncMs, fetches, longestGap, milliseconds(Clock::now() - lastCallEnd));
}
#endif

#ifdef REDSQUIRREL_WORLD_ADO
namespace
{
	// The pass without its clocks, to compare two runs of the same replies.
	std::string WithoutTimes(AdoSnapshot snapshot)
	{
		snapshot.fetchedAt = 0;
		snapshot.triedAt = 0;
		return SnapshotToJson(snapshot);
	}

	// Runs jobs on one helper thread, remembering which thread parsed.
	struct ParseThread
	{
		std::atomic<int> jobs{ 0 };
		std::atomic<std::thread::id> lastThread{};

		std::function<std::future<void>(std::function<void()>)> Hook()
		{
			return [this](std::function<void()> work)
			{
				return std::async(std::launch::async, [this, work = std::move(work)]
				{
					lastThread = std::this_thread::get_id();
					++jobs;
					work();
				});
			};
		}
	};
}

TEST(AdoPass, SamePullRequestsAndStoriesAsTheOneThreadedPassAndParsingLeavesTheNetworkThread)
{
	const AdoTarget target = DemoTarget();
	const AdoFetch recorded = RecordedFetch(REDSQUIRREL_WORLD_ADO);
	std::atomic<std::thread::id> fetchThread{};
	const AdoFetch fetch = [&](const std::string& url) { fetchThread = std::this_thread::get_id(); return recorded(url); };
	const AdoSnapshot inline_ = SyncOnce(target, {}, recorded, {});
	ASSERT_TRUE(inline_.error.empty()) << inline_.error;

	ParseThread parser;
	AdoPassStats stats;
	int steps = 0;
	AdoSyncHooks hooks;
	hooks.parseAsync = parser.Hook();
	hooks.step = [&steps](const AdoSnapshot&) { ++steps; };
	hooks.stats = &stats;
	const AdoSnapshot pooled = SyncPass(target, {}, fetch, {}, hooks);
	ASSERT_TRUE(pooled.error.empty()) << pooled.error;
	EXPECT_EQ(WithoutTimes(pooled), WithoutTimes(inline_));
	EXPECT_GT(parser.jobs.load(), 0);
	EXPECT_NE(parser.lastThread.load(), fetchThread.load()) << "parsing ran off the thread that reads";
	EXPECT_EQ(steps, 1);
	EXPECT_EQ(stats.stepsPublished, 1);
}

TEST(AdoPass, OnlyPullRequestsWhoseListEntryChangedAreReadAgain)
{
	const AdoTarget target = DemoTarget();
	const AdoFetch recorded = RecordedFetch(REDSQUIRREL_WORLD_ADO);
	const std::string listUrl = ActivePullRequestsUrl(target);
	std::string commit = "aaa";
	std::atomic<int> reads{ 0 };
	const AdoFetch fetch = [&](const std::string& url)
	{
		++reads;
		FetchReply reply = recorded(url);
		if (url == listUrl)   // this reply now carries change info, as ADO's does
		{
			const std::string key = "\"pullRequestId\"";
			for (std::size_t at = reply.body.find(key); at != std::string::npos; at = reply.body.find(key, at + 60))
				reply.body.insert(at, "\"lastMergeSourceCommit\":{\"commitId\":\"" + commit + "\"},");
		}
		return reply;
	};
	AdoSyncHooks hooks;
	hooks.incremental = true;
	AdoPassStats first;
	hooks.stats = &first;
	const AdoSnapshot full = SyncPass(target, {}, fetch, {}, hooks);
	ASSERT_TRUE(full.error.empty()) << full.error;
	const int pullRequests = static_cast<int>(full.pullRequests.size());
	ASSERT_GT(pullRequests, 0);
	EXPECT_EQ(first.pullRequestsFetched, pullRequests);
	const int fullReads = reads.load();

	reads = 0;
	AdoPassStats second;
	hooks.stats = &second;
	const AdoSnapshot again = SyncPass(target, {}, fetch, full, hooks);
	ASSERT_TRUE(again.error.empty()) << again.error;
	EXPECT_EQ(second.pullRequestsReused, pullRequests);
	EXPECT_EQ(second.pullRequestsFetched, 0);
	EXPECT_EQ(reads.load(), fullReads - 3 * pullRequests) << "three reads saved per unchanged pull request";
	EXPECT_EQ(WithoutTimes(again), WithoutTimes(full));

	commit = "bbb";   // every entry changed: all read again
	AdoPassStats third;
	hooks.stats = &third;
	ASSERT_TRUE(SyncPass(target, {}, fetch, again, hooks).error.empty());
	EXPECT_EQ(third.pullRequestsFetched, pullRequests);

	AdoPassStats forced;   // not incremental (a person's Refresh): everything is read
	hooks.incremental = false;
	hooks.stats = &forced;
	ASSERT_TRUE(SyncPass(target, {}, fetch, again, hooks).error.empty());
	EXPECT_EQ(forced.pullRequestsFetched, pullRequests);
}

TEST_F(AdoSyncStubTest, EveryStageOfAPassPublishesANewVersionAndTheCopyIsSavedAtTheEnd)
{
	AdoSyncSetup setup = Setup(RecordedFetch(REDSQUIRREL_WORLD_ADO));
	setup.target = DemoTarget();
	AdoSync sync(*store, setup, AdoSyncMode::Manual);
	const std::uint64_t before = sync.Version();
	sync.RefreshNow();
	ASSERT_TRUE(WaitFor([&] { return sync.Snapshot()->fetchedAt > 0 && !sync.Status().syncing; }));
	EXPECT_GE(sync.Version(), before + 2) << "the pull requests stage, then the finished pass";
	EXPECT_EQ(sync.LastPassStats().stepsPublished, 1);
	const std::optional<AdoSnapshot> saved = store->Load(repository.id);
	ASSERT_TRUE(saved.has_value());
	EXPECT_EQ(saved->pullRequests.size(), sync.Snapshot()->pullRequests.size());
	EXPECT_EQ(saved->workItems.size(), sync.Snapshot()->workItems.size());
}
#endif

double ElapsedMs(std::chrono::steady_clock::time_point since)
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
}

TEST_F(AdoSyncStubTest, LeavingStopsAReadInFlightQuicklyInsteadOfWaitingForIt)
{
	using Clock = std::chrono::steady_clock;
	std::atomic<int> waiting{ 0 };
	const AdoFetch slow = [&waiting](const std::string&)
	{
		++waiting;
		for (int slice = 0; slice < 2000 && !FetchCancelled(); ++slice)   // a reader that waits like the WebView2 one: 10 s
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return FetchReply{ 0, {}, FetchCancelled() ? "stopped" : "late" };
	};
	{
		AdoSync sync(*store, Setup(slow), AdoSyncMode::Manual);
		sync.RefreshNow();
		ASSERT_TRUE(WaitFor([&] { return waiting.load() == 1; }));
		const auto started = Clock::now();
		sync.SetMode(AdoSyncMode::Off);
		ASSERT_TRUE(WaitFor([&] { return !sync.Status().syncing; }));
		EXPECT_LT(ElapsedMs(started), 200.0) << "switching off";
	}
	waiting = 0;
	{
		auto sync = std::make_unique<AdoSync>(*store, Setup(slow), AdoSyncMode::Manual);
		sync->RefreshNow();
		ASSERT_TRUE(WaitFor([&] { return waiting.load() == 1; }));
		const auto started = Clock::now();
		sync.reset();   // closing joins the network thread
		EXPECT_LT(ElapsedMs(started), 200.0) << "closing";
	}
}
