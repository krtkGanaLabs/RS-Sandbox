#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <tuple>
#include <string>
#include <thread>
#include <vector>

#include "RSCore.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelAtlasWriter.h"
#include "RedSquirrelCppParser.h"
#include "RedSquirrelResolver.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelIndexPack.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelIndexVersion.h"
#include "RedSquirrelIndexWatcher.h"
#include "RedSquirrelFileRules.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelSessionAtlas.h"
#include "RedSquirrelTaskHub.h"

using namespace redsquirrel;

namespace
{
	double SecondsSince(std::chrono::steady_clock::time_point start)
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	}

	class SyncTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_sync_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder);
			StartCore("redsquirrel.db");
		}

		void TearDown() override
		{
			TaskHub::Instance().Resume();
			RSCore::Instance().Stop();
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		void StartCore(const std::string& databaseName, bool watch = false)
		{
			CoreSettings settings;
			settings.storage.databaseFile = folder / databaseName;
			settings.index.parseThreads = 2;
			settings.index.watch = watch;
			RSCore::Instance().Start(settings);
		}

		void Write(const std::filesystem::path& file, const std::string& text)
		{
			std::filesystem::create_directories(file.parent_path());
			std::ofstream(file, std::ios::binary) << text;
		}

		bool Git(const std::filesystem::path& where, std::vector<std::string> arguments)
		{
			arguments.insert(arguments.begin(), { "-c", "user.name=Test", "-c", "user.email=test@example.com", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false" });   // LF files stay LF in a clone on Windows too
			return RunProcess("git", arguments, where).Succeeded();
		}

		// A clone with two code files and a readme on main.
		std::filesystem::path MakeRepository(const std::string& name, const std::string& firstLine = "// first")
		{
			const std::filesystem::path root = folder / name;
			Write(root / "src" / "Axis.cpp", firstLine + "\nnamespace motion\n{\nvoid Home() {}\nvoid Move(int target) { Home(); }\n}\n");
			Write(root / "src" / "Io.h", "struct Io { int Read(); };\n");
			Write(root / "README.md", "# Demo\n");
			EXPECT_TRUE(Git(root, { "init", "-q", "-b", "main" }));
			EXPECT_TRUE(Git(root, { "add", "-A" }));
			EXPECT_TRUE(Git(root, { "commit", "-q", "-m", "first" }));
			return root;
		}

		IndexRun Index(const RepositoryRecord& repository, IndexOptions options = {})
		{
			RSCore& core = RSCore::Instance();
			return IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, options, nullptr);
		}

		bool WaitUntil(const std::function<bool()>& done, double seconds = 20.0)
		{
			const auto start = std::chrono::steady_clock::now();
			while (!done())
			{
				if (SecondsSince(start) > seconds)
					return false;
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			}
			return true;
		}

		std::filesystem::path folder;
	};
}

// The log has one lock for every thread. A sink that is slow (a file on a slow disk, a console) must not hold up a
// setting flipped on the UI thread: the settings calls write no log line themselves.
TEST_F(SyncTest, SettingsCallsDoNotWaitForASlowLogSink)
{
	RSCore& core = RSCore::Instance();
	std::atomic<bool> sinkEntered{ false };
	struct RestoreLog
	{
		~RestoreLog() { SetLogSink(nullptr); }
	} restoreLog;   // the default sink comes back on every way out, an assertion too
	SetLogSink([&](LogLevel, std::string_view)
	{
		sinkEntered = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(400));
	});
	std::atomic<bool> stopLogging{ false };
	struct StopAndJoin
	{
		std::atomic<bool>& stop;
		std::jthread& thread;
		~StopAndJoin() { stop = true; if (thread.joinable()) thread.join(); }
	};
	std::jthread logger([&]
	{
		while (!stopLogging.load())
			Log(LogLevel::Info, "another thread writing a line to a slow sink");
	});
	StopAndJoin stopAndJoin{ stopLogging, logger };
	EXPECT_TRUE(WaitUntil([&] { return sinkEntered.load(); }, 10.0));

	double slowestCall = 0.0;
	for (int round = 0; round < 5; ++round)
	{
		const auto start = std::chrono::steady_clock::now();
		core.AppConfig().Set("index_at_start", round % 2 == 0 ? "off" : "on");
		EXPECT_TRUE(core.AppConfig().Get("index_at_start").has_value());
		core.AppConfig().Remove("a_setting_nobody_saved");
		slowestCall = (std::max)(slowestCall, SecondsSince(start));
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
	stopLogging = true;
	logger.join();
	SetLogSink(nullptr);
	EXPECT_LT(slowestCall, 0.05);
}

// Exit must never hang on the log: a thread that logs without end into a sink that needs 50 ms per line leaves a full queue
// that would take minutes to drain. Shutdown drains for its deadline, drops the rest and returns.
TEST(LogShutdownTest, SetLogSinkStillWaitsForACallInFlight)
{
	std::atomic<bool> entered{ false };
	std::atomic<bool> release{ false };
	std::atomic<bool> changed{ false };
	struct RestoreLog
	{
		std::atomic<bool>& release;
		~RestoreLog() { release = true; SetLogSink(nullptr); }
	} restoreLog{ release };
	SetLogSink([&](LogLevel, std::string_view)
	{
		entered = true;
		for (int waited = 0; !release.load() && waited < 2000; ++waited)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
	});
	Log(LogLevel::Info, "slow sink line");
	for (int waited = 0; !entered.load() && waited < 2000; ++waited)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	ASSERT_TRUE(entered.load());
	std::thread changer([&] { SetLogSink(nullptr); changed = true; });
	std::this_thread::sleep_for(std::chrono::milliseconds(80));
	EXPECT_FALSE(changed.load());   // the old sink is still running: the change waits, as before
	release = true;
	changer.join();
	EXPECT_TRUE(changed.load());
}

TEST(LogShutdownTest, ShutdownReturnsInTimeWhileAThreadLogsWithoutEndIntoASlowSink)
{
	struct Restore
	{
		~Restore() { SetLogSink(nullptr); LogRestartWriter(); }
	} restore;
	SetLogSink([](LogLevel, std::string_view) { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
	std::atomic<bool> stopLogging{ false };
	std::jthread logger([&]
	{
		while (!stopLogging.load())
			Log(LogLevel::Info, "a thread logging in a loop during shutdown");
	});
	struct StopAndJoin
	{
		std::atomic<bool>& stop;
		std::jthread& thread;
		~StopAndJoin() { stop = true; if (thread.joinable()) thread.join(); }
	} stopAndJoin{ stopLogging, logger };
	std::this_thread::sleep_for(std::chrono::milliseconds(300));

	const auto start = std::chrono::steady_clock::now();
	LogShutdown(std::chrono::milliseconds(500));
	const double shutdownSeconds = SecondsSince(start);
	EXPECT_LT(shutdownSeconds, 3.0);

	const auto afterShutdown = std::chrono::steady_clock::now();
	Log(LogLevel::Info, "a line after shutdown is written by the caller, not queued");
	EXPECT_LT(SecondsSince(afterShutdown), 1.0);
}

// The freeze: while a big repository's links are saved (minutes on a large one), what the UI reads and the small writes
// it makes (a setting, a chat) must come back at once, not after the save.
TEST_F(SyncTest, ReadsAndSmallWritesStayQuickWhileTheLinksAreSaved)
{
	StartCore("redsquirrel.db", true);   // with the watcher, whose first look at a tree must not hold anyone up
	RSCore& core = RSCore::Instance();
	const RepositoryRecord other = core.Repositories().Upsert("other", ToUtf8(folder / "other"));
	const RepositoryRecord big = core.Repositories().Upsert("big", ToUtf8(folder / "big"));
	GraphStore& graph = core.Graph();

	std::vector<GraphEdge> few;
	for (int index = 0; index < 2000; ++index)
		few.push_back({ "CALLS", "o_src_" + std::to_string(index % 50), "o_dst_" + std::to_string(index), index, 0.9, "", "", "o_file_" + std::to_string(index % 40) });
	SyncCounts ignored;
	graph.SyncGraph(other.id, few, {}, ignored, Resolver::kVersion);

	std::vector<GraphEdge> edges;
	std::vector<SymbolReference> references;
	constexpr int kFiles = 2000;
	constexpr int kRowsPerFile = 100;
	edges.reserve(kFiles * kRowsPerFile);
	references.reserve(kFiles * kRowsPerFile);
	for (int file = 0; file < kFiles; ++file)
	{
		const std::string fileId = "b_file_" + std::to_string(file);
		for (int row = 0; row < kRowsPerFile; ++row)
		{
			edges.push_back({ "CALLS", "b_src_" + std::to_string(file) + "_" + std::to_string(row % 9), "b_dst_" + std::to_string((file * 7 + row) % 5000),
				row, 0.8, "member", "", fileId });
			references.push_back({ "b_sym_" + std::to_string((file + row) % 7000), fileId, row, "call", "b_src_" + std::to_string(file), 0.8, "member" });
		}
	}

	// The tree to watch is made before the save starts: creating 3000 files takes seconds on Windows (virus scanner), which
	// would let the save end before anything could be read beside it.
	const std::filesystem::path watchedRoot = folder / "watched";
	for (int file = 0; file < 3000; ++file)
		Write(watchedRoot / ("part" + std::to_string(file % 30)) / ("f" + std::to_string(file) + ".cpp"), "void F() {}\n");
	const RepositoryRecord watched = core.Repositories().Upsert("watched", ToUtf8(watchedRoot));

	std::atomic<bool> firstPart{ false };
	std::atomic<bool> saved{ false };
	std::atomic<int> parts{ 0 };
	std::jthread saver([&]   // joins on every way out, an assertion too
	{
		SyncCounts referenceCounts;
		graph.SyncGraph(big.id, edges, references, referenceCounts, Resolver::kVersion, nullptr, [&](int, int)
		{
			++parts;
			firstPart = true;
		});
		saved = true;
	});
	EXPECT_TRUE(WaitUntil([&] { return (firstPart.load() || saved.load()); }, 120.0));

	// What the UI thread does while a run writes: start watching a big tree, flip a setting, ask, stop a run, read
	// the Activity drawer. None of it may wait on the run: about 50 ms is the bar (a frame or three).
	auto start = std::chrono::steady_clock::now();
	core.Indexing().Watch(watched.id);
	const double watchCall = SecondsSince(start);

	double slowestRead = 0.0;
	double slowestWrite = 0.0;
	double slowestUiCall = 0.0;
	double slowestSet = 0.0, slowestGet = 0.0, slowestCancel = 0.0, slowestIndexSnapshot = 0.0, slowestHubSnapshot = 0.0;
	int samples = 0;
	Connection& reader = core.GetDatabase().ForThisThread();
	while (!saved.load())
	{
		start = std::chrono::steady_clock::now();
		{   // the statements end before the write, or their read snapshot would block it
		Statement callers = reader.Prepare("SELECT COUNT(*) FROM graph_edges WHERE repo_id = ? AND type = 'CALLS' AND src_id = ?");
		callers.Bind(1, other.id).Bind(2, "o_src_7");
		EXPECT_TRUE(callers.Step());
		EXPECT_EQ(callers.Int(0), 40);   // the other repository's links, whole and indexed all along
		Statement into = reader.Prepare("SELECT COUNT(*) FROM graph_edges WHERE repo_id = ? AND type = 'CALLS' AND dst_id = ?");
		into.Bind(1, big.id).Bind(2, "b_dst_11");
		into.Step();
		}
		const IndexState state = core.Indexing().Snapshot(big.id);   // what the panel reads every frame
		EXPECT_FALSE(state.running);
		slowestRead = (std::max)(slowestRead, SecondsSince(start));

		const auto uiBlockStart = std::chrono::steady_clock::now();
		start = uiBlockStart;
		core.AppConfig().Set("index_at_start", samples % 2 == 0 ? "off" : "on");   // the "Update all at start" switch
		slowestSet = (std::max)(slowestSet, SecondsSince(start));
		start = std::chrono::steady_clock::now();
		EXPECT_TRUE(core.AppConfig().Get("index_at_start").has_value());
		slowestGet = (std::max)(slowestGet, SecondsSince(start));
		start = std::chrono::steady_clock::now();
		core.Indexing().Cancel(watched.id);                     // Stop: fire and forget
		slowestCancel = (std::max)(slowestCancel, SecondsSince(start));
		start = std::chrono::steady_clock::now();
		core.Indexing().Snapshot(watched.id);
		slowestIndexSnapshot = (std::max)(slowestIndexSnapshot, SecondsSince(start));
		start = std::chrono::steady_clock::now();
		TaskHub::Instance().Snapshot();                         // the Activity drawer
		slowestHubSnapshot = (std::max)(slowestHubSnapshot, SecondsSince(start));
		slowestUiCall = (std::max)(slowestUiCall, SecondsSince(uiBlockStart));   // the whole block, as before

		start = std::chrono::steady_clock::now();
		const ConversationRecord asked = core.Conversations().Create(other.id, "Asked while indexing");   // Ask writes its question
		core.Conversations().AddMessage(asked.id, "user", "who calls Home?");
		slowestWrite = (std::max)(slowestWrite, SecondsSince(start));
		++samples;
		std::this_thread::sleep_for(std::chrono::milliseconds(15));
	}
	saver.join();
	RecordProperty("slowest_read_ms", static_cast<int>(slowestRead * 1000.0));
	RecordProperty("slowest_write_ms", static_cast<int>(slowestWrite * 1000.0));
	RecordProperty("ui_set_ms", static_cast<int>(slowestSet * 1000.0));
	RecordProperty("ui_get_ms", static_cast<int>(slowestGet * 1000.0));
	RecordProperty("ui_cancel_ms", static_cast<int>(slowestCancel * 1000.0));
	RecordProperty("ui_index_snapshot_ms", static_cast<int>(slowestIndexSnapshot * 1000.0));
	RecordProperty("ui_hub_snapshot_ms", static_cast<int>(slowestHubSnapshot * 1000.0));
	RecordProperty("slowest_ui_call_ms", static_cast<int>(slowestUiCall * 1000.0));
	RecordProperty("watch_call_ms", static_cast<int>(watchCall * 1000.0));
	RecordProperty("samples", samples);

	EXPECT_GT(parts.load(), 2);      // written in short parts, not one long transaction
	EXPECT_GT(samples, 2);           // the save ran long enough to be read beside
	EXPECT_LT(slowestRead, 0.25);    // reads never wait for the writer
	EXPECT_LT(slowestWrite, 0.5);    // a small write waits at most for one short part
	EXPECT_LT(slowestUiCall, 0.05)   // settings, stop, state: from memory, never behind the run
		<< "set " << slowestSet * 1000.0 << " ms, get " << slowestGet * 1000.0 << " ms, cancel " << slowestCancel * 1000.0
		<< " ms, index snapshot " << slowestIndexSnapshot * 1000.0 << " ms, hub snapshot " << slowestHubSnapshot * 1000.0 << " ms";
	EXPECT_LT(watchCall, 0.05);      // the tree is looked at on the hub
	EXPECT_TRUE(core.AppConfig().Flush());
	Statement setting = reader.Prepare("SELECT value FROM app_config WHERE key = 'index_at_start'");
	ASSERT_TRUE(setting.Step());
	EXPECT_EQ(setting.Text(0), (samples - 1) % 2 == 0 ? "off" : "on");   // the last flip reached the database
	Statement count = reader.Prepare("SELECT COUNT(*) FROM graph_edges WHERE repo_id = ?");
	count.Bind(1, big.id);
	count.Step();
	EXPECT_EQ(count.Int(0), static_cast<std::int64_t>(edges.size()));
}

// A first full write of a big graph goes in primary-key order, and when nothing else is in the tables the indexes are
// built after it. The result must be the same rows a file-by-file write gives, with every index back.
TEST_F(SyncTest, ABulkGraphWriteKeepsTheRowsAndLeavesEveryIndex)
{
	RSCore& core = RSCore::Instance();
	const RepositoryRecord repo = core.Repositories().Upsert("bulk", ToUtf8(folder / "bulk"));
	GraphStore& graph = core.Graph();
	std::vector<GraphEdge> edges;
	std::vector<SymbolReference> references;
	for (int file = 0; file < 300; ++file)
	{
		const std::string fileId = "f_" + std::to_string((file * 7919) % 1000);   // not in sorted order
		for (int row = 0; row < 100; ++row)
		{
			edges.push_back({ "CALLS", "s_" + std::to_string((file * 31 + row) % 977), "d_" + std::to_string((file * 13 + row) % 811), row % 40, 0.5 + (row % 5) / 10.0,
				"member", "", fileId });
			references.push_back({ "s_" + std::to_string((file + row) % 701), fileId, row, "call", "e_" + std::to_string(file), 0.8, "member" });
		}
	}
	edges.push_back(edges.front());   // the same key twice: the later one wins, as in the upsert
	edges.back().confidence = 0.99;
	edges.back().fileId = edges.front().fileId;

	const auto count = [&](const std::string& table)
	{
		Statement rows = core.GetDatabase().ForThisThread().Prepare("SELECT COUNT(*) FROM " + table + " WHERE repo_id = ?");
		rows.Bind(1, repo.id);
		rows.Step();
		return rows.Int(0);
	};
	const auto indexes = [&]
	{
		Statement names = core.GetDatabase().ForThisThread().Prepare(
			"SELECT COUNT(*) FROM sqlite_master WHERE type = 'index' AND name IN "
			"('idx_edges_out', 'idx_edges_in', 'idx_edges_file', 'idx_refs_symbol', 'idx_refs_file')");
		names.Step();
		return names.Int(0);
	};

	SyncCounts referenceCounts;
	// Stopped half way: nothing stays, and the indexes are all there.
	int asked = 0;
	const SyncCounts stopped = graph.SyncGraph(repo.id, edges, references, referenceCounts, Resolver::kVersion, [&] { return (++asked > 5000); });
	(void)stopped;
	EXPECT_EQ(count("graph_edges"), 0);
	EXPECT_EQ(count("symbol_references"), 0);
	EXPECT_EQ(indexes(), 5);

	const SyncCounts first = graph.SyncGraph(repo.id, edges, references, referenceCounts, Resolver::kVersion);
	EXPECT_EQ(first.total, static_cast<int>(edges.size()));
	EXPECT_EQ(indexes(), 5);
	std::set<std::tuple<std::string, std::string, std::string, int>> keys;
	for (const GraphEdge& edge : edges)
		keys.insert({ edge.type, edge.sourceId, edge.targetId, edge.line });
	EXPECT_EQ(count("graph_edges"), static_cast<std::int64_t>(keys.size()));
	Statement winner = core.GetDatabase().ForThisThread().Prepare(
		"SELECT confidence FROM graph_edges WHERE type = ? AND src_id = ? AND dst_id = ? AND line = ?");
	winner.Bind(1, edges.front().type).Bind(2, edges.front().sourceId).Bind(3, edges.front().targetId).Bind(4, edges.front().line);
	ASSERT_TRUE(winner.Step());
	EXPECT_DOUBLE_EQ(winner.Real(0), 0.99);

	// The same input again rewrites nothing; one changed file rewrites only that file.
	const SyncCounts again = graph.SyncGraph(repo.id, edges, references, referenceCounts, Resolver::kVersion);
	EXPECT_EQ(again.changed, 0);
	edges.push_back({ "CALLS", "s_new", "d_new", 1, 0.7, "member", "", edges[5].fileId });
	const SyncCounts one = graph.SyncGraph(repo.id, edges, references, referenceCounts, Resolver::kVersion);
	EXPECT_GT(one.changed, 0);
	EXPECT_LT(one.changed, 400);
	EXPECT_EQ(indexes(), 5);
}

// A pool of two threads has one Background worker, so the index line holds one run at a time: for the tests that look at the line.
struct OneIndexRunAtATime
{
	OneIndexRunAtATime() : usual(TaskHub::Instance().Settings())
	{
		TaskHubSettings narrow = usual;
		narrow.backgroundThreads = 2;
		TaskHub::Instance().Configure(narrow);
	}
	~OneIndexRunAtATime() { TaskHub::Instance().Configure(usual); }
	TaskHubSettings usual;
};

// Update all: the service queues the repositories and the TaskHub runs them one after another, each as its own task. A pool of
// two threads has one Background worker, so the cap is one run; with three threads two runs go at once (see
// OverviewTest.ManyQueuedRepositoriesAllStartAndFinishWithinTheCap).
TEST_F(SyncTest, UpdateAllRunsEachRepositoryInTurnOnTheHub)
{
	RSCore& core = RSCore::Instance();
	const OneIndexRunAtATime oneAtATime;
	Write(folder / "first" / "a.cpp", "void A() {}\n");
	Write(folder / "second" / "b.cpp", "void B() {}\n");
	const RepositoryRecord first = core.Repositories().Upsert("first", ToUtf8(folder / "first"));
	const RepositoryRecord second = core.Repositories().Upsert("second", ToUtf8(folder / "second"));

	TaskHub::Instance().Pause();   // held, so the order can be seen before anything runs
	EXPECT_EQ(core.Indexing().StartAll({ first.id, second.id }), 2);
	EXPECT_EQ(core.Indexing().StartAll({ first.id }), 0);   // already queued
	const IndexState waiting = core.Indexing().Snapshot(second.id);
	EXPECT_TRUE(waiting.running);
	EXPECT_TRUE(waiting.queued);
	EXPECT_EQ(waiting.progress.stage, "queued");
	TaskHub::Instance().Resume();

	ASSERT_TRUE(WaitUntil([&] { return (!core.Indexing().Snapshot(first.id).running && !core.Indexing().Snapshot(second.id).running); }));
	ASSERT_TRUE(core.Indexing().Snapshot(second.id).lastRun.has_value());
	EXPECT_EQ(core.Indexing().Snapshot(second.id).lastRun->status, IndexStatus::Completed);
	const TaskSnapshot tasks = TaskHub::Instance().Snapshot();
	const auto finished = [&tasks](const std::string& title) -> const TaskInfo*
	{
		for (const TaskInfo& info : tasks.history)
			if (info.title == title)
				return &info;
		return nullptr;
	};
	const TaskInfo* firstTask = finished("Index first");
	const TaskInfo* secondTask = finished("Index second");
	ASSERT_NE(firstTask, nullptr);
	ASSERT_NE(secondTask, nullptr);
	EXPECT_EQ(firstTask->state, TaskState::Done);
	// One at a time: the second run started after the first had finished (UTC ISO times compare as text).
	const IndexRun firstRun = *core.Indexing().Snapshot(first.id).lastRun;
	const IndexRun secondRun = *core.Indexing().Snapshot(second.id).lastRun;
	EXPECT_LE(firstRun.finishedAt, secondRun.startedAt);
}

TEST_F(SyncTest, StopTakesAWaitingRepositoryOutOfTheLine)
{
	RSCore& core = RSCore::Instance();
	const OneIndexRunAtATime oneAtATime;
	Write(folder / "first" / "a.cpp", "void A() {}\n");
	Write(folder / "second" / "b.cpp", "void B() {}\n");
	const RepositoryRecord first = core.Repositories().Upsert("first", ToUtf8(folder / "first"));
	const RepositoryRecord second = core.Repositories().Upsert("second", ToUtf8(folder / "second"));
	TaskHub::Instance().Pause();
	ASSERT_EQ(core.Indexing().StartAll({ first.id, second.id }), 2);
	core.Indexing().Cancel(second.id);
	EXPECT_FALSE(core.Indexing().Snapshot(second.id).running);   // at once: it never started
	core.Indexing().Cancel(first.id);                             // held on the hub: the hub drops it
	EXPECT_TRUE(WaitUntil([&] { return !core.Indexing().Snapshot(first.id).running; }, 5.0));
	TaskHub::Instance().Resume();
}

TEST_F(SyncTest, VersionsFromTheCompatibleOneOnAreAccepted)
{
	EXPECT_TRUE(VersionAccepted("7", "7"));
	EXPECT_TRUE(VersionAccepted("8", "7"));     // a newer build's facts
	EXPECT_TRUE(VersionAccepted("7.3", "7"));
	EXPECT_FALSE(VersionAccepted("6", "7"));
	EXPECT_FALSE(VersionAccepted("", "7"));
	EXPECT_TRUE(VersionAccepted("treesitter-a", "treesitter-a"));
	EXPECT_FALSE(VersionAccepted("treesitter-a", "7"));
	EXPECT_TRUE(ParserVersionAccepted(CppParser::kVersion));
	EXPECT_TRUE(ResolverVersionAccepted(Resolver::kVersion));
}

// A new install or version folder opens the same per-user index: nothing is parsed or linked again for that alone.
TEST_F(SyncTest, ANewBuildPicksUpTheIndexAnOlderBuildWrote)
{
	RSCore& core = RSCore::Instance();
	Write(folder / "repo" / "src" / "Axis.cpp", "namespace motion { void Home() {} void Move() { Home(); } }\n");
	const RepositoryRecord repository = core.Repositories().Upsert("repo", ToUtf8(folder / "repo"));
	ASSERT_EQ(Index(repository).filesParsed, 1);

	// Another build on the same data folder, whose parser and resolver are newer but compatible: the stored facts
	// carry an older number within the range, and a newer one from a build that ran in between.
	core.GetDatabase().ForThisThread().Execute("UPDATE file_facts SET parser_version = '9'");
	core.Stop();
	StartCore("redsquirrel.db");
	RSCore& again = RSCore::Instance();
	const IndexRun run = Index(*again.Repositories().Get(repository.id));
	EXPECT_EQ(run.status, IndexStatus::Completed);
	EXPECT_EQ(run.filesParsed, 0);   // used as it is
	EXPECT_FALSE(again.Symbols().ByQualifiedName(repository.id, "motion::Move").empty());

	// Facts older than the compatible version are parsed again, once.
	again.GetDatabase().ForThisThread().Execute("UPDATE file_facts SET parser_version = '1'");
	EXPECT_EQ(Index(repository).filesParsed, 1);
	EXPECT_EQ(Index(repository).filesParsed, 0);
}

TEST_F(SyncTest, TheIndexSchemaIsRecordedAndANewerOneIsUsedAsItIs)
{
	Connection& connection = RSCore::Instance().GetDatabase().ForThisThread();
	IndexSchemaCheck check = CheckIndexSchema(connection);   // RSCore recorded it at start already
	EXPECT_EQ(check.stored, kIndexSchema);
	EXPECT_FALSE(check.rebuild);
	connection.Execute("UPDATE index_info SET value = '99' WHERE key = 'index_schema'");
	check = CheckIndexSchema(connection);
	EXPECT_TRUE(check.newerBuild);
	EXPECT_FALSE(check.rebuild);
	Statement stored = connection.Prepare("SELECT value FROM index_info WHERE key = 'index_schema'");
	ASSERT_TRUE(stored.Step());
	EXPECT_EQ(stored.Text(0), "99");   // an older build never lowers it
}

TEST_F(SyncTest, RemotesLoseTheirCredentials)
{
	EXPECT_EQ(RemoteWithoutCredentials("https://name:token123@dev.example.com/team/_git/repo?x=1"), "https://dev.example.com/team/_git/repo");
	EXPECT_EQ(RemoteWithoutCredentials("https://dev.example.com/team/repo.git"), "https://dev.example.com/team/repo.git");
	EXPECT_EQ(RemoteWithoutCredentials("git@host:team/repo.git"), "host:team/repo.git");   // scp style: the user goes too
}

// The team's pack: exported once, imported on another PC; only the files that differ from its commit are parsed.
TEST_F(SyncTest, APackIsImportedIntoACloneAndOnlyTheFilesThatDifferAreParsed)
{
	RSCore& core = RSCore::Instance();
	const std::filesystem::path source = MakeRepository("source");
	ASSERT_TRUE(Git(source, { "remote", "add", "origin", "https://someone:secret-token@dev.example.com/team/repo.git" }));
	const RepositoryRecord repository = core.Repositories().Upsert("source", ToUtf8(source));
	ASSERT_EQ(Index(repository).status, IndexStatus::Completed);
	const std::filesystem::path atlasFile = AtlasWrittenFileIn(folder / "data", repository.id);
	{
		AtlasWrittenStore texts;
		texts.Load(atlasFile);
		texts.Put("file:src/Axis.cpp", { "Axis", "Moves the axis.", AtlasSlotSize::Small, "model", 1, "f1" });
		std::filesystem::create_directories(atlasFile.parent_path());
		ASSERT_TRUE(texts.Save());
	}

	const std::filesystem::path packFile = folder / "team.rspack";
	const IndexPackExport written = ExportIndexPack(core.GetDatabase(), repository, atlasFile, packFile);
	ASSERT_TRUE(written.ok) << written.error;
	EXPECT_EQ(written.info.files, 2);
	EXPECT_EQ(written.info.atlasTexts, 1);
	EXPECT_EQ(written.info.remote, "https://dev.example.com/team/repo.git");
	EXPECT_FALSE(written.info.commit.empty());
	EXPECT_FALSE(std::filesystem::exists(folder / "team.rspack.partial"));
	EXPECT_FALSE(std::filesystem::exists(folder / "team.rspack-wal"));   // one file
	{
		std::ifstream bytes(packFile, std::ios::binary);
		const std::string all((std::istreambuf_iterator<char>(bytes)), std::istreambuf_iterator<char>());
		EXPECT_EQ(all.find("secret-token"), std::string::npos);
	}
	{
		Connection pack(packFile, true);
		Statement tables = pack.Prepare("SELECT name FROM sqlite_master WHERE type = 'table' ORDER BY name");
		std::vector<std::string> names;
		while (tables.Step())
			names.push_back(tables.Text(0));
		EXPECT_EQ(names, (std::vector<std::string>{ "pack_atlas", "pack_files", "pack_info" }));   // nothing else goes in
	}

	// Another PC: a clone with one file changed since, and its own empty database.
	const std::filesystem::path clone = folder / "clone";
	ASSERT_TRUE(Git(folder, { "clone", "-q", ToUtf8(source), ToUtf8(clone) }));
	Write(clone / "src" / "Io.h", "struct Io { int Read(); int Write(int value); };\n");
	core.Stop();
	StartCore("other-pc.db");
	RSCore& otherPc = RSCore::Instance();
	const RepositoryRecord cloned = otherPc.Repositories().Upsert("clone", ToUtf8(clone));
	const std::filesystem::path cloneAtlas = AtlasWrittenFileIn(folder / "data2", cloned.id);
	const IndexPackImport prepared = PrepareIndexPackImport(packFile, clone, cloneAtlas);
	ASSERT_TRUE(prepared.ok) << prepared.error;
	EXPECT_EQ(prepared.atlasTextsAdded, 1);
	IndexOptions options;
	options.seed = prepared.seed;
	const IndexRun run = Index(cloned, options);
	EXPECT_EQ(run.status, IndexStatus::Completed);
	EXPECT_EQ(run.filesReused, 1);                    // Axis.cpp came from the pack
	EXPECT_EQ(run.filesParsed - run.filesReused, 1);  // Io.h differs, so it was parsed
	EXPECT_FALSE(otherPc.Symbols().ByQualifiedName(cloned.id, "motion::Move").empty());
	AtlasWrittenStore imported;
	imported.Load(cloneAtlas);
	ASSERT_NE(imported.Get("file:src/Axis.cpp"), nullptr);

	// Through the service, as the Settings page does it: on the hub, from the seed.
	Write(clone / "src" / "Io.h", "struct Io { int Read(); };\n");
	ASSERT_TRUE(otherPc.Indexing().StartFrom(cloned.id, prepared.seed));
	ASSERT_TRUE(WaitUntil([&] { return !otherPc.Indexing().Snapshot(cloned.id).running; }));
	EXPECT_EQ(otherPc.Indexing().Snapshot(cloned.id).lastRun->status, IndexStatus::Completed);

	// A different repository is refused.
	const std::filesystem::path stranger = MakeRepository("stranger", "// another history");
	EXPECT_NE(CheckIndexPack(prepared.info, stranger).find("another repository"), std::string::npos);
}

// A session's Atlas: its own pages only for what it changed, the global ones for the rest; built again, it reads only
// the files whose blobs moved.
TEST_F(SyncTest, ASessionOwnsOnlyWhatItChangedAndReusesTheRest)
{
	RSCore& core = RSCore::Instance();
	const std::filesystem::path root = MakeRepository("session");
	const RepositoryRecord repository = core.Repositories().Upsert("session", ToUtf8(root));
	ASSERT_EQ(Index(repository).status, IndexStatus::Completed);
	ASSERT_TRUE(Git(root, { "checkout", "-q", "-b", "feature" }));
	Write(root / "src" / "Axis.cpp", "// first\nnamespace motion\n{\nvoid Home() {}\nvoid Move(int target, int speed) { Home(); }\n}\n");
	Write(root / "src" / "Brake.cpp", "void Brake() {}\n");
	ASSERT_TRUE(Git(root, { "add", "-A" }));
	ASSERT_TRUE(Git(root, { "commit", "-q", "-m", "feature" }));

	const SessionOverlay overlay = BuildSessionOverlay(root, "branch:feature", repository.id, "main", "feature");
	ASSERT_TRUE(overlay.error.empty()) << overlay.error;
	EXPECT_EQ(overlay.files.size(), 2u);
	EXPECT_EQ(overlay.rebuilt, 2);
	EXPECT_TRUE(overlay.Owns("file", "src/Axis.cpp"));
	EXPECT_TRUE(overlay.Owns("file", "src/Brake.cpp"));
	EXPECT_FALSE(overlay.Owns("file", "src/Io.h"));        // untouched: the global page
	EXPECT_FALSE(overlay.Owns("overview", ""));
	EXPECT_TRUE(overlay.Owns("symbol", "motion::Move"));
	EXPECT_FALSE(overlay.Owns("symbol", "motion::Home"));

	const double minConfidence = core.Settings().retrieval.minEdgeConfidence;
	const AtlasPage globalIo = ReadAtlasPage(core.GetDatabase(), repository.id, root, "file", "src/Io.h", minConfidence, false);
	const AtlasPage io = SessionPage(globalIo, overlay, "file", "src/Io.h");
	EXPECT_EQ(io.title, globalIo.title);
	EXPECT_EQ(io.banners.size(), globalIo.banners.size());   // reused as it is
	const AtlasPage globalAxis = ReadAtlasPage(core.GetDatabase(), repository.id, root, "file", "src/Axis.cpp", minConfidence, false);
	const AtlasPage axis = SessionPage(globalAxis, overlay, "file", "src/Axis.cpp");
	ASSERT_FALSE(axis.sections.empty());
	EXPECT_EQ(axis.sections.front().id, "session");
	EXPECT_FALSE(axis.sections.front().rows.empty());
	ASSERT_FALSE(axis.banners.empty());
	EXPECT_EQ(axis.banners.front().label, "This session");
	const AtlasPage brake = SessionPage(ReadAtlasPage(core.GetDatabase(), repository.id, root, "file", "src/Brake.cpp", minConfidence, false),
		overlay, "file", "src/Brake.cpp");
	EXPECT_TRUE(brake.error.empty());   // new in the session: not in the global index, still a page
	const AtlasPage move = SessionPage(ReadAtlasPage(core.GetDatabase(), repository.id, root, "symbol", "motion::Move", minConfidence, false),
		overlay, "symbol", "motion::Move");
	ASSERT_FALSE(move.code.empty());
	EXPECT_NE(move.code.front().find("speed"), std::string::npos);   // the code at the session's head

	// Texts: the global one for an unchanged file; a changed file has (and gets) its own.
	AtlasWrittenStore global;
	global.Put("file:src/Io.h", { "Io", "Reads.", AtlasSlotSize::Small, "model", 1, "a" });
	global.Put("file:src/Axis.cpp", { "Axis", "Moves.", AtlasSlotSize::Small, "model", 1, "b" });
	AtlasWrittenStore session;
	ASSERT_NE(SessionText(global, session, overlay, "file:src/Io.h"), nullptr);
	EXPECT_EQ(SessionText(global, session, overlay, "file:src/Axis.cpp"), nullptr);
	EXPECT_EQ(SessionText(global, session, overlay, "overview"), global.Get("overview"));

	// Built again: nothing moved, nothing is read. Then one file moves: only it is read.
	const SessionOverlay again = BuildSessionOverlay(root, "branch:feature", repository.id, "main", "feature", &overlay);
	EXPECT_EQ(again.rebuilt, 0);
	EXPECT_EQ(again.reused, 2);
	Write(root / "src" / "Brake.cpp", "void Brake() {}\nvoid Release() {}\n");
	ASSERT_TRUE(Git(root, { "commit", "-q", "-am", "release" }));
	const SessionOverlay moved = BuildSessionOverlay(root, "branch:feature", repository.id, "main", "feature", &again);
	EXPECT_EQ(moved.rebuilt, 1);
	EXPECT_EQ(moved.reused, 1);
	EXPECT_TRUE(moved.Owns("symbol", "Release"));

	SessionAtlasCache cache;
	cache.Put(std::make_shared<SessionOverlay>(moved));
	ASSERT_NE(cache.Get("branch:feature"), nullptr);
	EXPECT_EQ(cache.Get("other"), nullptr);
	EXPECT_EQ(SessionAtlasFile(folder, repository.id, "branch:feature").filename().string(), "branch_feature.json");
}

// The UI thread waits only briefly for a long write; it gets "busy" instead of hanging (the clock decides, not tries).
TEST_F(SyncTest, AShortBusyBudgetFailsFastBehindAWrite)
{
	RSCore& core = RSCore::Instance();
	std::atomic<bool> holding{ false };
	std::atomic<bool> release{ false };
	std::jthread writer([&]
	{
		Connection& connection = core.GetDatabase().ForThisThread();
		Transaction transaction(connection);
		connection.Prepare("INSERT INTO index_info(key, value) VALUES ('busy_test', '1')").Run();
		holding = true;
		while (!release.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		transaction.Commit();
	});
	ASSERT_TRUE(WaitUntil([&] { return holding.load(); }));
	SetBusyBudgetForThisThread(std::chrono::milliseconds(200));
	const auto start = std::chrono::steady_clock::now();
	std::string problem;
	try
	{
		// A direct write (settings no longer are one: they go to memory and a writer thread).
		core.GetDatabase().ForThisThread().Execute("INSERT OR REPLACE INTO index_info(key, value) VALUES ('busy_test', 'x')");
	}
	catch (const DatabaseError& error)
	{
		problem = error.what();
	}
	const double waited = SecondsSince(start);
	SetBusyBudgetForThisThread(std::chrono::milliseconds(10000));
	release = true;
	writer.join();
	EXPECT_NE(problem.find("busy"), std::string::npos) << problem;
	EXPECT_LT(waited, 1.5);
	core.GetDatabase().ForThisThread().Execute("INSERT OR REPLACE INTO index_info(key, value) VALUES ('busy_test', 'y')");   // fine once the write is done
}

// Stop waits for the background jobs that hold the core, and gives no new hold once it began.
TEST_F(SyncTest, StopWaitsForJobsThatHoldTheCore)
{
	RSCore& core = RSCore::Instance();
	std::atomic<bool> held{ false };
	std::atomic<bool> sawStop{ false };
	std::jthread job([&]
	{
		const CoreUse hold = core.Use();
		held = static_cast<bool>(hold);
		for (int wait = 0; wait < 200 && !hold.StopFlag()->load(); ++wait)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		sawStop = hold.StopFlag()->load();
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		core.Repositories().List();   // still allowed: Stop has not torn anything down yet
	});
	ASSERT_TRUE(WaitUntil([&] { return held.load(); }));
	const auto start = std::chrono::steady_clock::now();
	core.Stop();
	EXPECT_GE(SecondsSince(start), 0.1);
	job.join();
	EXPECT_TRUE(sawStop.load());
	EXPECT_FALSE(static_cast<bool>(core.Use()));
}

TEST_F(SyncTest, OnlyParsedFilesWithAcceptedFactsGoIntoAPack)
{
	RSCore& core = RSCore::Instance();
	const std::filesystem::path source = MakeRepository("filtered");
	Write(source / "src" / "Old.cpp", "void Old() {}\n");
	const RepositoryRecord repository = core.Repositories().Upsert("filtered", ToUtf8(source));
	ASSERT_EQ(Index(repository).status, IndexStatus::Completed);
	Connection& connection = core.GetDatabase().ForThisThread();
	connection.Prepare("UPDATE files SET parse_status = 'failed' WHERE repo_id = ? AND rel_path = 'src/Io.h'").Bind(1, repository.id).Run();
	connection.Execute("UPDATE file_facts SET parser_version = '1' WHERE file_id IN (SELECT id FROM files WHERE rel_path = 'src/Old.cpp')");
	const IndexPackExport written = ExportIndexPack(core.GetDatabase(), repository, {}, folder / "filtered.rspack");
	ASSERT_TRUE(written.ok) << written.error;
	EXPECT_EQ(written.info.files, 1);   // Axis.cpp only
	EXPECT_EQ(written.info.sha256.size(), 64u);
	const IndexPackContents read = ReadIndexPack(folder / "filtered.rspack");
	ASSERT_TRUE(read.facts);
	EXPECT_EQ(read.facts->size(), 1u);
	EXPECT_EQ(read.info.sha256, written.info.sha256);

	std::atomic<bool> stop{ true };
	EXPECT_EQ(ExportIndexPack(core.GetDatabase(), repository, {}, folder / "stopped.rspack", &stop).error, "Stopped");
	EXPECT_FALSE(std::filesystem::exists(folder / "stopped.rspack"));
	EXPECT_FALSE(std::filesystem::exists(folder / "stopped.rspack.partial"));
}

TEST_F(SyncTest, RemotesLoseEveryKindOfCredential)
{
	EXPECT_EQ(RemoteWithoutCredentials("https://name:pa/ss@word@dev.example.com/team/repo.git"), "https://dev.example.com/team/repo.git");
	EXPECT_EQ(RemoteWithoutCredentials("ssh://git@host:22/team/repo.git"), "ssh://host:22/team/repo.git");
	EXPECT_EQ(RemoteWithoutCredentials("someone@host:team/repo.git"), "host:team/repo.git");
	EXPECT_EQ(RemoteWithoutCredentials("/local/folder/repo"), "/local/folder/repo");
	EXPECT_TRUE(VersionAccepted("99999999999999999999999", "7"));   // capped, no overflow
}

TEST_F(SyncTest, ASessionOwnsExactNamesAndBothSidesOfARename)
{
	RSCore& core = RSCore::Instance();
	const std::filesystem::path root = MakeRepository("renames");
	Write(root / "src" / "Other.cpp", "namespace other\n{\nvoid Move() {}\n}\n");
	ASSERT_TRUE(Git(root, { "add", "-A" }));
	ASSERT_TRUE(Git(root, { "commit", "-q", "-m", "other" }));
	const RepositoryRecord repository = core.Repositories().Upsert("renames", ToUtf8(root));
	ASSERT_TRUE(Git(root, { "checkout", "-q", "-b", "feature" }));
	Write(root / "src" / "Axis.cpp", "// first\nnamespace motion\n{\nvoid Home() {}\nvoid Move(int target, int speed) { Home(); }\n}\n");
	ASSERT_TRUE(Git(root, { "mv", "src/Io.h", "src/Inout.h" }));
	Write(root / "src" / "Blob.h", std::string("bin\0ary", 7));
	ASSERT_TRUE(Git(root, { "add", "-A" }));
	ASSERT_TRUE(Git(root, { "commit", "-q", "-m", "feature" }));

	const SessionOverlay overlay = BuildSessionOverlay(root, "branch:feature", repository.id, "main", "feature");
	ASSERT_TRUE(overlay.error.empty()) << overlay.error;
	EXPECT_TRUE(overlay.Owns("symbol", "motion::Move"));
	EXPECT_FALSE(overlay.Owns("symbol", "other::Move"));   // same short name, another symbol: the global page
	EXPECT_TRUE(overlay.Owns("symbol", "Move"));
	EXPECT_TRUE(overlay.Owns("file", "src/Inout.h"));
	EXPECT_TRUE(overlay.Owns("file", "src/Io.h"));         // the old path is gone in the session
	EXPECT_EQ(overlay.files.at("src/Io.h").renamedTo, "src/Inout.h");
	ASSERT_TRUE(overlay.Owns("file", "src/Blob.h"));
	EXPECT_EQ(overlay.files.at("src/Blob.h").skipped, "binary");   // listed, never parsed
	const AtlasPage old = SessionPage(AtlasPage(), overlay, "file", "src/Io.h");
	ASSERT_GE(old.banners.size(), 2u);
	EXPECT_EQ(old.banners[1].label, "Renamed");
	const AtlasPage other = SessionPage(AtlasPage{ "function", "other::Move", "Move" }, overlay, "symbol", "other::Move");
	EXPECT_EQ(other.title, "Move");
	EXPECT_TRUE(other.banners.empty());
}

namespace
{
	// Another connection holds the write lock of app.db (where the settings go) until `release` is set.
	std::jthread HoldTheWriteLock(Database& database, std::atomic<bool>& holding, std::atomic<bool>& release)
	{
		return std::jthread([&database, &holding, &release]
		{
			Connection& connection = database.ForThisThread();
			Transaction transaction(connection);
			connection.Execute("INSERT OR REPLACE INTO app_config(key, value) VALUES ('lock_test', '1')");
			holding = true;
			while (!release.load())
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			transaction.Commit();
		});
	}

	std::string StoredSetting(Database& database, const std::string& key)
	{
		Statement row = database.ForThisThread().Prepare("SELECT value FROM app_config WHERE key = ?");
		row.Bind(1, key);
		return (row.Step() ? row.Text(0) : std::string("<none>"));
	}
}

// Closing while the database is busy for a moment: the pending setting is still saved (real pauses between tries).
TEST_F(SyncTest, ASettingChangedJustBeforeClosingIsSavedThroughABusyMoment)
{
	Database& database = RSCore::Instance().AppDatabase();
	std::atomic<bool> holding{ false };
	std::atomic<bool> release{ false };
	double closing = 0.0;
	{
		std::optional<AppConfigStore> store;
		store.emplace(database);
		std::jthread holder = HoldTheWriteLock(database, holding, release);
		ASSERT_TRUE(WaitUntil([&] { return holding.load(); }));
		store->Set("index_at_start", "off");
		std::jthread releaser([&release] { std::this_thread::sleep_for(std::chrono::milliseconds(1200)); release = true; });
		const auto start = std::chrono::steady_clock::now();
		store.reset();   // closing now, while the lock is still held
		closing = SecondsSince(start);
	}
	EXPECT_EQ(StoredSetting(database, "index_at_start"), "off");
	EXPECT_LT(closing, 3.6);
}

// Flush gives up after failed tries, but a new change makes it wait for that change's own try.
TEST_F(SyncTest, FlushWaitsForTheTryOfANewChangeAfterFailures)
{
	Database& database = RSCore::Instance().AppDatabase();
	AppConfigStore store(database);
	std::atomic<bool> holding{ false };
	std::atomic<bool> release{ false };
	{
		std::jthread holder = HoldTheWriteLock(database, holding, release);
		ASSERT_TRUE(WaitUntil([&] { return holding.load(); }));
		store.Set("flush_test", "one");
		EXPECT_FALSE(store.Flush());   // three failed tries while the lock is held
		release = true;
	}
	store.Set("flush_test", "two");
	EXPECT_TRUE(store.Flush());
	EXPECT_EQ(StoredSetting(database, "flush_test"), "two");
	EXPECT_EQ(store.Get("flush_test").value_or(""), "two");
}

// Settings another instance saved are seen within about a second.
TEST_F(SyncTest, SettingsSavedByAnotherInstanceArePickedUp)
{
	Database& database = RSCore::Instance().AppDatabase();
	AppConfigStore store(database);
	EXPECT_FALSE(store.Get("other_instance").has_value());
	std::jthread other([&database]
	{
		database.ForThisThread().Execute("INSERT OR REPLACE INTO app_config(key, value) VALUES ('other_instance', 'yes')");
	});
	other.join();
	EXPECT_TRUE(WaitUntil([&] { return (store.Get("other_instance").value_or("") == "yes"); }, 5.0));
}

// The watcher's first look is cancelled by its task's flag: it never starts, and StopAll does not wait for a big walk.
TEST_F(SyncTest, AWatchersFirstLookEndsWhenItsTaskIsCancelled)
{
	for (int file = 0; file < 200; ++file)
		Write(folder / "tree" / ("f" + std::to_string(file) + ".cpp"), "void F() {}\n");
	std::atomic<bool> cancelled{ true };
	IndexWatcher watcher(folder / "tree", FileRules(IndexSettings()), {}, 1.0, nullptr, &cancelled);
	EXPECT_TRUE(watcher.Stopped());
	watcher.Start(0.05);   // does nothing: it was stopped during its first look
	EXPECT_TRUE(watcher.Stopped());
	std::atomic<bool> running{ false };
	IndexWatcher live(folder / "tree", FileRules(IndexSettings()), {}, 1.0, nullptr, &running);
	EXPECT_FALSE(live.Stopped());
	live.Stop();
	EXPECT_TRUE(live.Stopped());
}

// The watcher thread calls the change callback; something thrown there (not even a std::exception) must cost that one look,
// not the process, and the change is offered again at the next look.
TEST_F(SyncTest, TheIndexWatcherKeepsWatchingAfterACallbackThrowsSomethingThatIsNotAnException)
{
	Write(folder / "tree" / "a.cpp", "void A() {}\n");
	std::atomic<int> calls{ 0 };
	IndexWatcher::Callbacks callbacks;
	callbacks.filesChanged = [&]() -> bool
	{
		if (++calls == 1)
			throw 42;
		return true;
	};
	callbacks.projectsChanged = [] {};
	IndexWatcher watcher(folder / "tree", FileRules(IndexSettings()), callbacks, 0.0,
		[] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); });
	watcher.Start(0.01);
	Write(folder / "tree" / "b.cpp", "void B() {}\n");
	EXPECT_TRUE(WaitUntil([&] { return (calls.load() >= 2); }, 10.0));
	watcher.Stop();
}
