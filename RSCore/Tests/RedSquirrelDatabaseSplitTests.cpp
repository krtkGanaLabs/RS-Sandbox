#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "RSCore.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelDatabaseFiles.h"
#include "RedSquirrelDbWriter.h"
#include "RedSquirrelMemoryStore.h"
#include "RedSquirrelMigrations.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;
	using Clock = std::chrono::steady_clock;

	double MillisecondsSince(Clock::time_point start)
	{
		return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
	}

	std::string ReadBytes(const fs::path& file)
	{
		std::ifstream input(file, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
	}

	std::int64_t Count(Connection& connection, const std::string& sql)
	{
		Statement count = connection.Prepare(sql);
		return (count.Step() ? count.Int(0) : -1);
	}

	bool HasTable(Connection& connection, const std::string& name)
	{
		Statement row = connection.Prepare("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?");
		row.Bind(1, name);
		return row.Step();
	}

	class SplitTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = fs::temp_directory_path() / ("redsquirrel_split_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			fs::remove_all(folder);
			fs::create_directories(folder);
		}

		void TearDown() override
		{
			if (RSCore::Instance().IsRunning())
				RSCore::Instance().Stop();
			std::error_code ignored;
			fs::remove_all(folder, ignored);
		}

		// What an older build left: ONE file with every table, in the state of the last release before the split.
		void MakeSingleFile(const fs::path& file, bool withOrphanMessage = false)
		{
			Connection connection(file);
			ApplyMigrations(connection);
			connection.Execute(
				"INSERT INTO repositories(id, name, root_path, created_at) VALUES ('r1', 'Demo', '/demo', '2026-01-01T00:00:00Z');"
				"INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) VALUES ('f1', 'r1', 'a.cpp', 'cpp', 10, 'x', 1);"
				"INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) VALUES ('f2', 'r1', 'b.cpp', 'cpp', 10, 'y', 1);"
				"INSERT INTO symbols(id, repo_id, file_id, kind, name, qualified_name, start_line, end_line, is_definition) VALUES ('s1', 'r1', 'f1', 'function', 'Home', 'Home', 1, 2, 1);"
				"INSERT INTO conversations(id, repo_id, title, created_at, updated_at) VALUES ('c1', 'r1', 'First chat', 't', 't');"
				"INSERT INTO messages(id, conversation_id, role, content, created_at) VALUES ('m1', 'c1', 'user', 'hello', 't');"
				"INSERT INTO pinned_context(conversation_id, file_id, added_at) VALUES ('c1', 'f1', 't');"
				"INSERT INTO app_config(key, value) VALUES ('index_at_start', 'off');"
				"INSERT INTO memory(id, scope, repo_id, kind, content, created_at) VALUES ('mem1', 'repository', 'r1', 'note', 'remember this', 't');"
				"INSERT INTO ado_cache(repo_id, snapshot, fetched_at) VALUES ('r1', '{}', 5);"
				"INSERT INTO index_runs(id, repo_id, status, backend, started_at) VALUES ('run1', 'r1', 'completed', 'treesitter', 't');");
			if (withOrphanMessage)
			{
				connection.Execute("PRAGMA foreign_keys=OFF");
				connection.Execute("INSERT INTO messages(id, conversation_id, role, content, created_at) VALUES ('m2', 'nobody', 'user', 'orphan', 't')");
			}
			connection.Execute("PRAGMA wal_checkpoint(TRUNCATE)");
		}

		void Start(const fs::path& databaseFile)
		{
			CoreSettings settings;
			settings.storage.databaseFile = databaseFile;
			settings.index.parseThreads = 1;
			settings.index.watch = false;
			RSCore::Instance().Start(settings);
		}

		fs::path folder;
	};
}

// ---- the writer -------------------------------------------------------------------------------------------------

TEST_F(SplitTest, WritesRunInTheOrderTheyWereQueuedAndOnOneThread)
{
	Database database(folder / "order.db");
	database.ForThisThread().Execute("CREATE TABLE log(id INTEGER PRIMARY KEY AUTOINCREMENT, value INTEGER, thread TEXT)");
	std::vector<std::future<void>> queued;
	for (int value = 0; value < 300; ++value)
	{
		const auto work = [value](Connection& connection)
		{
			connection.Prepare("INSERT INTO log(value, thread) VALUES (?, ?)").Bind(1, value)
				.Bind(2, std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id()))).Run();
		};
		if (value % 100 == 99)
			database.Write("test", work);               // waits: everything before it is in as well
		else
			queued.push_back(database.WriteAsync("test", work));
	}
	for (std::future<void>& done : queued)
		done.get();
	Statement rows = database.ForThisThread().Prepare("SELECT value, thread FROM log ORDER BY id");
	int expected = 0;
	std::string firstThread;
	while (rows.Step())
	{
		EXPECT_EQ(rows.Int(0), expected);
		if (firstThread.empty())
			firstThread = rows.Text(1);
		EXPECT_EQ(rows.Text(1), firstThread);
		EXPECT_NE(rows.Text(1), std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id())));   // not the caller's thread
		++expected;
	}
	EXPECT_EQ(expected, 300);
}

TEST_F(SplitTest, WritesFromSeveralThreadsKeepEachThreadsOrder)
{
	Database database(folder / "threads.db");
	database.ForThisThread().Execute("CREATE TABLE log(id INTEGER PRIMARY KEY AUTOINCREMENT, who INTEGER, value INTEGER)");
	std::vector<std::thread> threads;
	for (int who = 0; who < 4; ++who)
		threads.emplace_back([&database, who]
		{
			for (int value = 0; value < 100; ++value)
				database.Write("test", [who, value](Connection& connection)
				{
					connection.Prepare("INSERT INTO log(who, value) VALUES (?, ?)").Bind(1, who).Bind(2, value).Run();
				});
		});
	for (std::thread& thread : threads)
		thread.join();
	Statement rows = database.ForThisThread().Prepare("SELECT who, value FROM log ORDER BY id");
	std::vector<int> next(4, 0);
	int total = 0;
	while (rows.Step())
	{
		const int who = static_cast<int>(rows.Int(0));
		EXPECT_EQ(rows.Int(1), next[who]) << "thread " << who;
		++next[who];
		++total;
	}
	EXPECT_EQ(total, 400);
}

TEST_F(SplitTest, AShortWriteFinishesWhileALongChunkedWriteRuns)
{
	Database database(folder / "chunked.db");
	database.ForThisThread().Execute("CREATE TABLE big(id INTEGER PRIMARY KEY); CREATE TABLE small(id INTEGER PRIMARY KEY, note TEXT)");
	std::atomic<bool> started{ false };
	std::atomic<bool> finished{ false };
	std::thread longWrite([&]
	{
		database.WriteChunked("long", [&](Connection& connection)
		{
			WriterParts parts(database);
			Statement insert = connection.Prepare("INSERT INTO big(id) VALUES (?)");
			for (int id = 1; id <= 250; ++id)
			{
				insert.Bind(1, id).Run();
				insert.Reset();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));   // a unit of work: 1.25 s in all, long enough for ten short writes beside it
				started = true;
				parts.Boundary();
			}
		});
		finished = true;
	});
	while (!started.load())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	double slowest = 0.0;
	int done = 0;
	for (int round = 0; round < 15 && !finished.load(); ++round)
	{
		const auto start = Clock::now();
		database.Write("short", [round](Connection& connection)
		{
			connection.Prepare("INSERT INTO small(id, note) VALUES (?, 'x')").Bind(1, round).Run();
		});
		slowest = (std::max)(slowest, MillisecondsSince(start));
		++done;
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
	}
	const bool longWriteStillRunning = !finished.load();
	longWrite.join();
	EXPECT_TRUE(longWriteStillRunning) << "the short writes were not made beside the long one";
	EXPECT_GE(done, 10);
	EXPECT_LT(slowest, 100.0) << "slowest short write " << slowest << " ms";
	EXPECT_EQ(Count(database.ForThisThread(), "SELECT COUNT(*) FROM big"), 400);
	EXPECT_EQ(Count(database.ForThisThread(), "SELECT COUNT(*) FROM small"), done);
	RecordProperty("slowest_short_write_ms", static_cast<int>(slowest));
}

TEST_F(SplitTest, ReadsDuringWritesNeverSeeBusy)
{
	Database database(folder / "readers.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	std::atomic<bool> stop{ false };
	std::atomic<int> failures{ 0 };
	std::atomic<int> reads{ 0 };
	std::atomic<int> wentBack{ 0 };
	std::vector<std::thread> readers;
	for (int index = 0; index < 4; ++index)
		readers.emplace_back([&]
		{
			std::int64_t last = 0;
			while (!stop.load())
			{
				try
				{
					const std::int64_t now = Count(database.ForThisThread(), "SELECT COUNT(*) FROM item");
					if (now < last)
						++wentBack;
					last = now;
					++reads;
				}
				catch (const DatabaseError&)
				{
					++failures;   // "busy" or anything else
				}
			}
		});
	std::thread longWrite([&]
	{
		database.WriteChunked("long", [&](Connection& connection)
		{
			WriterParts parts(database);
			Statement insert = connection.Prepare("INSERT INTO item(id) VALUES (?)");
			for (int id = 1; id <= 3000; ++id)
			{
				insert.Bind(1, id).Run();
				insert.Reset();
				if (id % 10 == 0)
					parts.Boundary(true);   // a commit every ten rows: as much write traffic as it gets
			}
		});
	});
	std::vector<std::future<void>> small;
	for (int id = 10001; id < 10101; ++id)
		small.push_back(database.WriteAsync("small", [id](Connection& connection)
		{
			connection.Prepare("INSERT INTO item(id) VALUES (?)").Bind(1, id).Run();
		}));
	longWrite.join();
	for (std::future<void>& done : small)
		done.get();
	stop = true;
	for (std::thread& reader : readers)
		reader.join();
	EXPECT_EQ(failures.load(), 0);
	EXPECT_EQ(wentBack.load(), 0);
	EXPECT_GT(reads.load(), 20);
	EXPECT_EQ(Count(database.ForThisThread(), "SELECT COUNT(*) FROM item"), 3100);
}

TEST_F(SplitTest, AWriteThatThrowsIsUndoneAndTheNextOneWorks)
{
	Database database(folder / "throws.db");
	database.ForThisThread().Execute("CREATE TABLE item(id INTEGER PRIMARY KEY)");
	EXPECT_THROW(database.Write("bad", [](Connection& connection)
	{
		connection.Execute("INSERT INTO item(id) VALUES (1)");
		connection.Execute("INSERT INTO no_such_table VALUES (1)");
	}), DatabaseError);
	EXPECT_EQ(Count(database.ForThisThread(), "SELECT COUNT(*) FROM item"), 0);
	EXPECT_EQ(database.Write("good", [](Connection& connection) -> int
	{
		connection.Execute("INSERT INTO item(id) VALUES (2)");
		return 7;
	}), 7);
	EXPECT_EQ(Count(database.ForThisThread(), "SELECT COUNT(*) FROM item"), 1);
}

// ---- the two files ----------------------------------------------------------------------------------------------

TEST_F(SplitTest, ANewInstallMakesBothFilesAndEachHoldsOnlyItsTables)
{
	Start(folder / "redsquirrel.db");
	ASSERT_TRUE(fs::exists(folder / "redsquirrel.db"));
	ASSERT_TRUE(fs::exists(folder / "app.db"));
	RSCore& core = RSCore::Instance();
	const RepositoryRecord repository = core.Repositories().Upsert("Demo", "/demo");
	core.Conversations().Create(repository.id, "Chat");
	core.AppConfig().Set("k", "v");
	ASSERT_TRUE(core.AppConfig().Flush());
	core.Stop();

	Connection index(folder / "redsquirrel.db");
	Connection app(folder / "app.db");
	for (const char* name : { "files", "symbols", "graph_edges", "file_facts", "doc_chunks", "index_runs", "working_set" })
	{
		EXPECT_TRUE(HasTable(index, name)) << name;
		EXPECT_FALSE(HasTable(app, name)) << name;
	}
	for (const char* name : { "conversations", "messages", "memory", "app_config", "ado_cache", "flow_runs", "handoffs" })
	{
		EXPECT_FALSE(HasTable(index, name)) << name;
		EXPECT_TRUE(HasTable(app, name)) << name;
	}
	EXPECT_EQ(Count(app, "SELECT COUNT(*) FROM repositories"), 1);
	EXPECT_EQ(Count(index, "SELECT COUNT(*) FROM repositories"), 1);   // the copy its foreign keys point to
	EXPECT_EQ(Count(app, "SELECT COUNT(*) FROM conversations"), 1);
	EXPECT_EQ(Count(app, "SELECT COUNT(*) FROM app_config WHERE key = 'k'"), 1);
}

TEST_F(SplitTest, AnOldSingleFileIsSplitAndNothingIsLost)
{
	const fs::path file = folder / "redsquirrel.db";
	MakeSingleFile(file);
	const std::string before = ReadBytes(file);
	Start(file);
	RSCore& core = RSCore::Instance();

	// The app side answers from app.db.
	ASSERT_TRUE(fs::exists(folder / "app.db"));
	ASSERT_EQ(core.Repositories().List().size(), 1u);
	EXPECT_EQ(core.Repositories().List()[0].name, "Demo");
	ASSERT_TRUE(core.Conversations().Get("c1").has_value());
	EXPECT_EQ(core.Conversations().Get("c1")->title, "First chat");
	ASSERT_EQ(core.Conversations().Messages("c1", 10).size(), 1u);
	EXPECT_EQ(core.Conversations().Messages("c1", 10)[0].content, "hello");
	EXPECT_EQ(core.AppConfig().Get("index_at_start").value_or(""), "off");
	EXPECT_EQ(MemoryStore(core.GetDatabase()).Recall("r1", "remember", 5).size(), 1u);
	// The index side kept its rows.
	EXPECT_EQ(core.Files().Count("r1"), 2);
	EXPECT_EQ(core.Symbols().Count("r1"), 1);
	ASSERT_TRUE(core.IndexRuns().Latest("r1").has_value());
	// Older code that joins across the two files with plain SQL still works (the pinned files name files of the index).
	Statement pinned = core.GetDatabase().ForThisThread().Prepare(
		"SELECT f.rel_path FROM pinned_context p JOIN files f ON f.id = p.file_id WHERE p.conversation_id = 'c1'");
	ASSERT_TRUE(pinned.Step());
	EXPECT_EQ(pinned.Text(0), "a.cpp");
	core.Stop();

	// A backup of the single file was kept, and the app tables left the index file.
	const fs::path backup = fs::path(file.string() + ".pre-split.bak");
	ASSERT_TRUE(fs::exists(backup));
	{
		Connection saved(backup);
		EXPECT_TRUE(HasTable(saved, "conversations"));
		EXPECT_EQ(Count(saved, "SELECT COUNT(*) FROM messages"), 1);
	}
	Connection index(file);
	EXPECT_FALSE(HasTable(index, "conversations"));
	EXPECT_FALSE(HasTable(index, "memory"));
	EXPECT_TRUE(HasTable(index, "files"));
	EXPECT_EQ(Count(index, "SELECT COUNT(*) FROM schema_migrations WHERE name = '0100_split_index'"), 1);
	EXPECT_FALSE(before.empty());
}

TEST_F(SplitTest, TheSingleFileNamedRedsquirrelBecomesIndexDbWhenThatIsTheDatabaseFile)
{
	MakeSingleFile(folder / "redsquirrel.db");
	Start(folder / "index.db");
	EXPECT_TRUE(fs::exists(folder / "index.db"));
	EXPECT_TRUE(fs::exists(folder / "app.db"));
	EXPECT_FALSE(fs::exists(folder / "redsquirrel.db"));
	EXPECT_TRUE(fs::exists(folder / "redsquirrel.db.pre-split.bak"));
	EXPECT_EQ(RSCore::Instance().Files().Count("r1"), 2);
	ASSERT_TRUE(RSCore::Instance().Conversations().Get("c1").has_value());
}

TEST_F(SplitTest, ASplitFileIsNotSplitAgain)
{
	const fs::path file = folder / "redsquirrel.db";
	MakeSingleFile(file);
	Start(file);
	RSCore::Instance().Conversations().Create("r1", "Second chat");
	RSCore::Instance().Stop();
	const auto appTime = fs::last_write_time(folder / "app.db");
	fs::remove(fs::path(file.string() + ".pre-split.bak"));
	Start(file);
	EXPECT_EQ(RSCore::Instance().Conversations().List("r1", 10).size(), 2u);
	EXPECT_FALSE(fs::exists(fs::path(file.string() + ".pre-split.bak")));
	EXPECT_GE(fs::last_write_time(folder / "app.db"), appTime);
}

TEST_F(SplitTest, AFailedSplitLeavesTheSingleFileUntouchedAndSaysWhy)
{
	const fs::path file = folder / "redsquirrel.db";
	MakeSingleFile(file, true);   // a message of a conversation that is not there: the copy into app.db refuses it
	const std::string before = ReadBytes(file);
	CoreSettings settings;
	settings.storage.databaseFile = file;
	std::string message;
	try
	{
		RSCore::Instance().Start(settings);
	}
	catch (const DatabaseError& problem)
	{
		message = problem.what();
	}
	EXPECT_FALSE(RSCore::Instance().IsRunning());
	EXPECT_NE(message.find("redsquirrel.db"), std::string::npos) << message;
	EXPECT_NE(message.find("FOREIGN KEY"), std::string::npos) << message;
	EXPECT_EQ(ReadBytes(file), before);
	EXPECT_FALSE(fs::exists(folder / "app.db"));
	EXPECT_FALSE(fs::exists(folder / "app.db.migrating"));
	EXPECT_FALSE(fs::exists(fs::path(file.string() + ".pre-split.bak")));
}

TEST_F(SplitTest, AFileThatIsNotADatabaseIsLeftAloneToo)
{
	const fs::path file = folder / "redsquirrel.db";
	{
		std::ofstream(file, std::ios::binary) << "This was a notes file, not a database.\n";
	}
	const std::string before = ReadBytes(file);
	CoreSettings settings;
	settings.storage.databaseFile = file;
	EXPECT_THROW(RSCore::Instance().Start(settings), DatabaseError);
	EXPECT_EQ(ReadBytes(file), before);
	EXPECT_FALSE(fs::exists(folder / "app.db"));
	EXPECT_FALSE(RSCore::Instance().IsRunning());
}

TEST_F(SplitTest, AppWritesDoNotWaitForALongIndexWrite)
{
	Start(folder / "redsquirrel.db");
	RSCore& core = RSCore::Instance();
	const RepositoryRecord repository = core.Repositories().Upsert("Demo", "/demo");
	std::atomic<bool> holding{ false };
	std::atomic<bool> release{ false };
	std::thread longWrite([&]
	{
		core.IndexDatabase().WriteChunked("long index write", [&](Connection& connection)
		{
			connection.Execute("INSERT INTO index_info(key, value) VALUES ('long', '1')");
			holding = true;
			while (!release.load())   // never yields: the index writer is busy until released
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
		});
	});
	while (!holding.load())
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	double slowest = 0.0;
	for (int round = 0; round < 10; ++round)
	{
		const auto start = Clock::now();
		const ConversationRecord chat = core.Conversations().Create(repository.id, "Chat");
		core.Conversations().AddMessage(chat.id, "user", "hello");
		core.AppConfig().Set("round", std::to_string(round));
		ASSERT_TRUE(core.AppConfig().Flush());
		slowest = (std::max)(slowest, MillisecondsSince(start));
	}
	release = true;
	longWrite.join();
	EXPECT_LT(slowest, 100.0) << "slowest app write " << slowest << " ms while the index writer was busy";
	RecordProperty("slowest_app_write_ms", static_cast<int>(slowest));
}

TEST_F(SplitTest, DeletingARepositoryTakesItsRowsFromBothFiles)
{
	Start(folder / "redsquirrel.db");
	RSCore& core = RSCore::Instance();
	const RepositoryRecord repository = core.Repositories().Upsert("Demo", "/demo");
	const ConversationRecord chat = core.Conversations().Create(repository.id, "Chat");
	core.IndexDatabase().Write("file", [&](Connection& connection)
	{
		connection.Execute("INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) VALUES ('f', '" + repository.id + "', 'a.cpp', 'cpp', 1, 'x', 1)");
	});
	ASSERT_EQ(core.Files().Count(repository.id), 1);
	core.Repositories().Remove(repository.id);
	EXPECT_EQ(core.Files().Count(repository.id), 0);
	EXPECT_FALSE(core.Conversations().Get(chat.id).has_value());
	EXPECT_TRUE(core.Repositories().List().empty());
}
