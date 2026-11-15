// AdoSync's modes, refresh rules and stop paths with a stand-in reader, so they run without the recorded demo
// (RedSquirrelAdoTests.cpp needs REDSQUIRREL_DEMO_DATA). Found by the mutation sweep (tools/mutation).
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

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
