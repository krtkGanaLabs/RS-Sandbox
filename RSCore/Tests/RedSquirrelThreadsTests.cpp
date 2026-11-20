#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelMigrations.h"
#include "RedSquirrelDbWriter.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelThreads.h"

using namespace redsquirrel;

namespace
{
	// Each test starts with a clean slate and leaves the global thread-check state as it found it.
	class ThreadChecks : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			savedMode = GetThreadCheckMode();
			ResetThreadChecksForTests();
			SetThreadCheckMode(ThreadCheckMode::Log);
		}
		void TearDown() override
		{
			ResetThreadChecksForTests();
			SetThreadCheckMode(savedMode);
		}
		ThreadCheckMode savedMode = ThreadCheckMode::Off;
	};

	template <class Function>
	void OnOtherThread(Function function)
	{
		std::thread other(function);
		other.join();
	}

	class TempFolder
	{
	public:
		TempFolder()
		{
			static std::atomic<int> counter{ 0 };
			folder = std::filesystem::temp_directory_path() / ("rs_threads_test_" + std::to_string(counter.fetch_add(1)) + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
			std::filesystem::create_directories(folder);
		}
		~TempFolder()
		{
			std::error_code ignored;
			std::filesystem::remove_all(folder, ignored);
		}
		std::filesystem::path folder;
	};

	std::int64_t CountRows(Database& database, const char* sql)
	{
		Statement statement = database.ForThisThread().Prepare(sql);
		return (statement.Step() ? statement.Int(0) : -1);
	}
}

using ThreadsTest = ThreadChecks;

TEST_F(ThreadsTest, MarkUiThreadMakesOnlyTheMarkingThreadTheUiThread)
{
	EXPECT_FALSE(IsUiThread());
	MarkUiThread();
	EXPECT_TRUE(IsUiThread());
	bool otherIsUi = true;
	OnOtherThread([&] { otherIsUi = IsUiThread(); });
	EXPECT_FALSE(otherIsUi);
}

TEST_F(ThreadsTest, NothingIsJudgedBeforeTheUiThreadIsMarked)
{
	AssertNotUiThread("file");
	AssertUiThread("draw");
	OnOtherThread([] { AssertUiThread("draw"); });
	EXPECT_EQ(ThreadCheckViolations(), 0u);
}

TEST_F(ThreadsTest, AssertNotUiThreadPassesOnAWorkerAndFlagsTheUiThread)
{
	MarkUiThread();
	OnOtherThread([] { AssertNotUiThread("database"); });
	EXPECT_EQ(ThreadCheckViolations(), 0u);
	AssertNotUiThread("database");
	ASSERT_EQ(ThreadCheckViolations(), 1u);
	const std::vector<ThreadCheckViolation> list = ThreadCheckViolationList();
	ASSERT_EQ(list.size(), 1u);
	EXPECT_EQ(list[0].what, "database");
	EXPECT_EQ(list[0].role, "UI thread");
	EXPECT_NE(list[0].file.find("RedSquirrelThreadsTests.cpp"), std::string::npos);
	EXPECT_GT(list[0].line, 0);
}

TEST_F(ThreadsTest, AViolationNamesItsCallersEvenWithoutSymbols)
{
	MarkUiThread();
	AssertNotUiThread("file");
	const std::vector<ThreadCheckViolation> list = ThreadCheckViolationList();
	ASSERT_EQ(list.size(), 1u);
#ifdef _WIN32
	EXPECT_FALSE(list[0].callers.empty());   // a function name, or module+offset when the PDB is missing
	EXPECT_EQ(list[0].callers.find("CallerChain"), std::string::npos);   // the check itself is not a caller
#endif
}

TEST_F(ThreadsTest, AViolationNamesTheInnermostUiArea)
{
	MarkUiThread();
	EXPECT_STREQ(CurrentUiArea(), "");
	{
		const ScopedUiArea home("Home");
		{
			const ScopedUiArea card("Card");
			EXPECT_STREQ(CurrentUiArea(), "Card");
			AssertNotUiThread("file");
		}
		EXPECT_STREQ(CurrentUiArea(), "Home");
		AssertNotUiThread("file");
	}
	EXPECT_STREQ(CurrentUiArea(), "");
	const std::vector<ThreadCheckViolation> list = ThreadCheckViolationList();
	ASSERT_EQ(list.size(), 2u);
	EXPECT_EQ(list[0].area, "Card");
	EXPECT_EQ(list[1].area, "Home");
	OnOtherThread([] { EXPECT_STREQ(CurrentUiArea(), ""); });   // the stack belongs to its thread
}

TEST_F(ThreadsTest, AssertUiThreadFlagsAWorker)
{
	MarkUiThread();
	AssertUiThread("draw");
	EXPECT_EQ(ThreadCheckViolations(), 0u);
	OnOtherThread([] { AssertUiThread("draw"); });
	EXPECT_EQ(ThreadCheckViolations(), 1u);
}

TEST_F(ThreadsTest, LogModeCountsEveryViolationButListsEachLocationOnce)
{
	MarkUiThread();
	for (int round = 0; round < 3; ++round)
		AssertNotUiThread("file");   // one location, three times
	AssertNotUiThread("file");        // another location
	AssertNotUiThread("process");     // another kind
	EXPECT_EQ(ThreadCheckViolations(), 5u);
	const std::vector<ThreadCheckViolation> list = ThreadCheckViolationList();
	ASSERT_EQ(list.size(), 3u);
	EXPECT_EQ(list[0].count, 3u);
	EXPECT_EQ(list[1].count, 1u);
	EXPECT_EQ(list[2].what, "process");
}

TEST_F(ThreadsTest, OffModeDoesNothing)
{
	MarkUiThread();
	SetThreadCheckMode(ThreadCheckMode::Off);
	AssertNotUiThread("file");
	OnOtherThread([] { AssertUiThread("draw"); });
	EXPECT_EQ(ThreadCheckViolations(), 0u);
	EXPECT_TRUE(ThreadCheckViolationList().empty());
}

TEST_F(ThreadsTest, FailModeAbortsAfterLogging)
{
	GTEST_FLAG_SET(death_test_style, "threadsafe");
	EXPECT_DEATH(
		{
			MarkUiThread();
			SetThreadCheckMode(ThreadCheckMode::Fail);
			AssertNotUiThread("file");
		},
		"thread-check: file on UI thread at .*RedSquirrelThreadsTests.cpp");
}

TEST_F(ThreadsTest, ThreadOwnerPassesBeforeBindAndOnTheOwnerAndFlagsOthers)
{
	ThreadOwner owner;
	owner.Assert("service");   // unbound: everyone passes
	EXPECT_EQ(ThreadCheckViolations(), 0u);
	owner.Bind();
	owner.Assert("service");
	EXPECT_TRUE(owner.IsOwnerThread());
	EXPECT_EQ(ThreadCheckViolations(), 0u);
	bool otherIsOwner = true;
	OnOtherThread([&] { otherIsOwner = owner.IsOwnerThread(); owner.Assert("service"); });
	EXPECT_FALSE(otherIsOwner);
	EXPECT_EQ(ThreadCheckViolations(), 1u);
	owner.Unbind();
	OnOtherThread([&] { owner.Assert("service"); });
	EXPECT_EQ(ThreadCheckViolations(), 1u);
}

TEST_F(ThreadsTest, SnapshotStartsEmptyAndVersionGrowsPerPublish)
{
	Snapshot<std::string> snapshot;
	EXPECT_EQ(snapshot.Get(), nullptr);
	EXPECT_EQ(snapshot.Version(), 0u);
	snapshot.Publish(std::make_shared<const std::string>("one"));
	const std::shared_ptr<const std::string> first = snapshot.Get();
	EXPECT_EQ(snapshot.Version(), 1u);
	snapshot.Publish(std::make_shared<const std::string>("two"));
	EXPECT_EQ(snapshot.Version(), 2u);
	EXPECT_EQ(*snapshot.Get(), "two");
	EXPECT_EQ(*first, "one");   // a reader keeps what it had
}

TEST_F(ThreadsTest, SnapshotReadersSeeWholeValuesWhileAWriterPublishes)
{
	struct Pair
	{
		int low = 0;
		int high = 0;
	};
	Snapshot<Pair> snapshot;
	snapshot.Publish(std::make_shared<const Pair>(Pair{ 0, 0 }));
	std::atomic<bool> stop{ false };
	std::atomic<int> torn{ 0 };
	std::atomic<std::uint64_t> versionWentBack{ 0 };
	std::vector<std::thread> readers;
	for (int index = 0; index < 4; ++index)
	{
		readers.emplace_back([&]
		{
			std::uint64_t lastVersion = 0;
			while (!stop.load())
			{
				const std::uint64_t version = snapshot.Version();
				if (version < lastVersion)
					versionWentBack.fetch_add(1);
				lastVersion = version;
				const std::shared_ptr<const Pair> pair = snapshot.Get();
				if (pair->high != pair->low * 2)
					torn.fetch_add(1);
			}
		});
	}
	for (int value = 1; value <= 2000; ++value)
		snapshot.Publish(std::make_shared<const Pair>(Pair{ value, value * 2 }));
	stop.store(true);
	for (std::thread& reader : readers)
		reader.join();
	EXPECT_EQ(torn.load(), 0);
	EXPECT_EQ(versionWentBack.load(), 0u);
	EXPECT_EQ(snapshot.Version(), 2001u);
	EXPECT_EQ(snapshot.Get()->low, 2000);
}

TEST_F(ThreadsTest, DbWriterRunsWritesInOrderOnItsOwnThread)
{
	TempFolder temp;
	Database database(temp.folder / "order.db");
	database.ForThisThread().Execute("CREATE TABLE log(id INTEGER PRIMARY KEY AUTOINCREMENT, value INTEGER, thread TEXT)");
	DbWriter writer(database);
	const std::string callerThread = std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id()));
	std::vector<std::future<void>> pending;
	for (int value = 0; value < 50; ++value)
	{
		pending.push_back(writer.Write([value, callerThread](Connection& connection)
		{
			Statement insert = connection.Prepare("INSERT INTO log(value, thread) VALUES (?, ?)");
			insert.Bind(1, value).Bind(2, callerThread);
			insert.Run();
		}, "test insert"));
	}
	for (std::future<void>& done : pending)
		done.get();
	Statement read = database.ForThisThread().Prepare("SELECT value, thread FROM log ORDER BY id");
	int expected = 0;
	while (read.Step())
	{
		EXPECT_EQ(read.Int(0), expected);
		EXPECT_NE(read.Text(1), "none");
		++expected;
	}
	EXPECT_EQ(expected, 50);
}

TEST_F(ThreadsTest, DbWriterFailedWriteUndoesOnlyItselfAndKeepsTheGroupGoing)
{
	TempFolder temp;
	Database database(temp.folder / "fail.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY, name TEXT)");
	DbWriter writer(database);
	std::future<void> good = writer.Write([](Connection& connection) { connection.Execute("INSERT INTO item(id, name) VALUES (1, 'a')"); }, "good");
	std::future<void> bad = writer.Write([](Connection& connection)
	{
		connection.Execute("INSERT INTO item(id, name) VALUES (2, 'half')");
		throw std::runtime_error("boom");
	}, "bad");
	std::future<void> after = writer.Write([](Connection& connection) { connection.Execute("INSERT INTO item(id, name) VALUES (3, 'c')"); }, "after");
	EXPECT_NO_THROW(good.get());
	EXPECT_THROW(bad.get(), std::runtime_error);
	EXPECT_NO_THROW(after.get());
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 2);
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item WHERE id = 2"), 0);
}

TEST_F(ThreadsTest, DbWriterBatchIsAllOrNothing)
{
	TempFolder temp;
	Database database(temp.folder / "batch.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	DbWriter writer(database);
	std::vector<std::function<void(Connection&)>> works;
	for (int id = 1; id <= 5; ++id)
		works.push_back([id](Connection& connection) { connection.Execute("INSERT INTO item(id) VALUES (" + std::to_string(id) + ")"); });
	writer.WriteBatch(works, "five").get();
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 5);

	std::vector<std::function<void(Connection&)>> failing;
	failing.push_back([](Connection& connection) { connection.Execute("INSERT INTO item(id) VALUES (100)"); });
	failing.push_back([](Connection&) { throw std::runtime_error("stop here"); });
	EXPECT_THROW(writer.WriteBatch(failing, "failing").get(), std::runtime_error);
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 5);
}

TEST_F(ThreadsTest, DbWriterFlushWaitsForEverythingQueuedBeforeIt)
{
	TempFolder temp;
	Database database(temp.folder / "flush.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	DbWriter writer(database);
	for (int id = 1; id <= 20; ++id)
	{
		writer.Write([id](Connection& connection)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			connection.Execute("INSERT INTO item(id) VALUES (" + std::to_string(id) + ")");
		}, "slow insert");
	}
	writer.Flush();
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 20);
	EXPECT_EQ(writer.QueuedCount(), 0u);
}

TEST_F(ThreadsTest, DbWriterStopRunsWhatIsQueuedAndRefusesLaterWrites)
{
	TempFolder temp;
	Database database(temp.folder / "stop.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	DbWriter writer(database);
	std::future<void> queued = writer.Write([](Connection& connection) { connection.Execute("INSERT INTO item(id) VALUES (1)"); }, "before stop");
	writer.Stop();
	EXPECT_NO_THROW(queued.get());
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 1);
	std::future<void> late = writer.Write([](Connection&) {}, "after stop");
	EXPECT_THROW(late.get(), std::runtime_error);
	writer.Stop();   // idempotent
}

TEST_F(ThreadsTest, DbWriterChunkedWriteCommitsInPartsAtYieldPoints)
{
	TempFolder temp;
	Database database(temp.folder / "chunk.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	DbWriter writer(database);
	std::atomic<int> committedParts{ 0 };
	writer.WriteChunked([&](Connection& connection)
	{
		for (int id = 1; id <= 10; ++id)
		{
			connection.Execute("INSERT INTO item(id) VALUES (" + std::to_string(id) + ")");
			std::this_thread::sleep_for(std::chrono::milliseconds(3));
			if (writer.YieldPoint())
				committedParts.fetch_add(1);
		}
	}, "chunked", std::chrono::milliseconds(1)).get();
	EXPECT_GE(committedParts.load(), 2);
	EXPECT_EQ(CountRows(database, "SELECT COUNT(*) FROM item"), 10);
	EXPECT_FALSE(writer.YieldPoint());   // outside a chunked write it does nothing
}

TEST_F(ThreadsTest, GitServiceRunsGitVersion)
{
	TempFolder temp;
	GitService service(temp.folder);
	std::future<ProcessResult> result = service.Run({ "--version" }, GitPriority::Interactive);
	const ProcessResult done = result.get();
	EXPECT_TRUE(done.Succeeded()) << done.errors;
	EXPECT_NE(done.output.find("git version"), std::string::npos);
}

TEST_F(ThreadsTest, GitServiceNeverRunsMoreThanThreeAtOnce)
{
	TempFolder temp;
	std::atomic<int> active{ 0 };
	std::atomic<int> mostActive{ 0 };
	GitService service(temp.folder, 8, [&](const std::vector<std::string>&, const std::atomic<bool>&)
	{
		const int now = active.fetch_add(1) + 1;
		int seen = mostActive.load();
		while (now > seen && !mostActive.compare_exchange_weak(seen, now))
		{
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		active.fetch_sub(1);
		ProcessResult result;
		result.exitCode = 0;
		return result;
	});
	std::vector<std::future<ProcessResult>> pending;
	for (int index = 0; index < 12; ++index)
		pending.push_back(service.Run({ "status" }));
	for (std::future<ProcessResult>& done : pending)
		EXPECT_TRUE(done.get().Succeeded());
	EXPECT_EQ(mostActive.load(), GitService::kMostWorkers);
}

TEST_F(ThreadsTest, GitServiceStartsHigherPrioritiesFirstAndStopCancelsTheRest)
{
	TempFolder temp;
	std::mutex orderMutex;
	std::vector<std::string> order;
	std::promise<void> release;
	std::shared_future<void> released = release.get_future().share();
	{
		GitService service(temp.folder, 1, [&](const std::vector<std::string>& args, const std::atomic<bool>&)
		{
			{
				std::lock_guard<std::mutex> lock(orderMutex);
				order.push_back(args.front());
			}
			if (args.front() == "first")
				released.wait();
			ProcessResult result;
			result.exitCode = 0;
			return result;
		});
		std::future<ProcessResult> first = service.Run({ "first" }, GitPriority::Normal);
		while (service.RunningCount() == 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		std::future<ProcessResult> background = service.Run({ "background" }, GitPriority::Background);
		std::future<ProcessResult> interactive = service.Run({ "interactive" }, GitPriority::Interactive);
		release.set_value();
		EXPECT_TRUE(interactive.get().Succeeded());
		EXPECT_TRUE(background.get().Succeeded());
		EXPECT_TRUE(first.get().Succeeded());
		service.Invalidate();
		EXPECT_EQ(service.CacheGeneration(), 1u);
	}
	ASSERT_EQ(order.size(), 3u);
	EXPECT_EQ(order[1], "interactive");
	EXPECT_EQ(order[2], "background");
}

TEST_F(ThreadsTest, PreloadedSettingsNeverReadTheDatabaseOnTheUiThread)
{
	TempFolder temp;
	Database database(temp.folder / "config.db");
	ASSERT_FALSE(ApplyMigrations(database.ForThisThread()).empty());
	{
		AppConfigStore writer(database);
		writer.Set("nightly_time", "03:15");
		ASSERT_TRUE(writer.Flush());
	}
	AppConfigStore store(database);
	store.PreloadAll();   // start-up thread
	MarkUiThread();   // the checks were reset in SetUp: anything counted from here is on the UI thread
	EXPECT_EQ(store.Get("nightly_time").value_or(""), "03:15");
	EXPECT_FALSE(store.Get("never_stored").has_value());
	EXPECT_EQ(ThreadCheckViolations(), 0u);
}

TEST_F(ThreadsTest, PreloadAllKeepsASettingChangedMeanwhile)
{
	TempFolder temp;
	Database database(temp.folder / "config2.db");
	ASSERT_FALSE(ApplyMigrations(database.ForThisThread()).empty());
	AppConfigStore store(database);
	store.Set("log_detail", "full");
	store.PreloadAll();
	EXPECT_EQ(store.Get("log_detail").value_or(""), "full");
}
