#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>

#include "RSCore.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSharedIndex.h"
#include "RedSquirrelTaskHub.h"
#include <chrono>
#include <mutex>
#include <thread>

using namespace redsquirrel;

namespace
{
	class IndexPipelineTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "src");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			settings.index.parseThreads = 2;
			RSCore::Instance().Start(settings);
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		IndexRun Index(bool full = false)
		{
			RSCore& core = RSCore::Instance();
			IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
			return pipeline.Run(repository, { full, 0 }, nullptr);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
	};
}

TEST_F(IndexPipelineTest, FirstRunParsesEverythingAndLaterRunsOnlyWhatChanged)
{
	Write("src/Axis.cpp", "namespace motion { void Home() {} void Move(int target) {} }\n");
	Write("src/Io.h", "struct Io { int Read(); };\n");
	Write("README.md", "# Demo\n");
	IndexRun first = Index();
	EXPECT_EQ(first.status, IndexStatus::Completed);
	EXPECT_EQ(first.filesTotal, 3);
	EXPECT_EQ(first.filesParsed, 2);   // the readme is a document, not code
	SymbolStore& symbols = RSCore::Instance().Symbols();
	EXPECT_EQ(symbols.ByQualifiedName(repository.id, "motion::Move").size(), 1u);

	EXPECT_EQ(Index().filesParsed, 0);   // nothing changed

	Write("src/Axis.cpp", "namespace motion { void Home() {} void Stop() {} }\n");
	const IndexRun changed = Index();
	EXPECT_EQ(changed.filesParsed, 1);
	EXPECT_TRUE(symbols.ByQualifiedName(repository.id, "motion::Move").empty());
	EXPECT_EQ(symbols.ByQualifiedName(repository.id, "motion::Stop").size(), 1u);
	EXPECT_EQ(Index(true).filesParsed, 2);
}

TEST_F(IndexPipelineTest, DeletedFilesLoseTheirSymbolsAndBrokenFilesArePartial)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	Write("src/Broken.cpp", "class Foo { void bar( ; };\n");
	Index();
	FileStore& files = RSCore::Instance().Files();
	EXPECT_EQ(files.GetByPath(repository.id, "src/broken.CPP")->parseStatus, ParseStatus::Partial);
	EXPECT_EQ(files.GetByPath(repository.id, "src/Axis.cpp")->parseStatus, ParseStatus::Ok);
	std::filesystem::remove(folder / "repo" / "src" / "Axis.cpp");
	Index();
	EXPECT_FALSE(files.GetByPath(repository.id, "src/Axis.cpp").has_value());
	EXPECT_TRUE(RSCore::Instance().Symbols().ByName(repository.id, "Home").empty());
	EXPECT_EQ(files.Count(repository.id), 1);
}

TEST_F(IndexPipelineTest, ACancelledRunSaysSo)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	std::atomic<bool> cancel{ true };
	RSCore& core = RSCore::Instance();
	IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
	EXPECT_EQ(pipeline.Run(repository, {}, nullptr, &cancel).status, IndexStatus::Cancelled);
	EXPECT_EQ(core.IndexRuns().Latest(repository.id)->status, IndexStatus::Cancelled);
}

TEST_F(IndexPipelineTest, TheGraphStaysExactAcrossIncrementalRuns)
{
	Write("src/Axis.h", "class Axis { public: void Home(); void Move(int target); };\n");
	Write("src/Axis.cpp", "#include \"Axis.h\"\nvoid Axis::Home() { Move(0); }\nvoid Axis::Move(int target) {}\n");
	Write("src/Machine.cpp", "#include \"Axis.h\"\nvoid Start(Axis& axis) { axis.Home(); }\n");
	Write("README.md", "# Demo\nHow to home the axis.\n");
	Index();
	GraphStore& graph = RSCore::Instance().Graph();
	const int callsBefore = graph.EdgeCount(repository.id, EdgeType::kCalls);
	EXPECT_EQ(callsBefore, 2);   // Home -> Move, Start -> Home
	EXPECT_EQ(RSCore::Instance().Documents().Count(repository.id), 1);

	// Machine.cpp is not parsed again, but its call into Axis must follow Home to its new line.
	Write("src/Axis.cpp", "#include \"Axis.h\"\n\nvoid Axis::Move(int target) {}\nvoid Axis::Home() { }\n");
	const IndexRun changed = Index();
	EXPECT_EQ(changed.filesParsed, 1);
	EXPECT_EQ(graph.EdgeCount(repository.id, EdgeType::kCalls), 1);   // Home no longer calls Move
	auto home = RSCore::Instance().Symbols().ByQualifiedName(repository.id, "Axis::Home");
	home.erase(std::remove_if(home.begin(), home.end(), [](const SymbolRecord& symbol) { return !symbol.isDefinition; }), home.end());
	ASSERT_EQ(home.size(), 1u);
	EXPECT_EQ(home[0].startLine, 4);
	const auto callers = graph.EdgesTo(home[0].id, EdgeType::kCalls);
	ASSERT_EQ(callers.size(), 1u);
	EXPECT_EQ(RSCore::Instance().Symbols().ForFile(FileId(repository.id, "src/Machine.cpp"))[0].id, callers[0].sourceId);

	std::filesystem::remove(folder / "repo" / "README.md");
	Index();
	EXPECT_EQ(RSCore::Instance().Documents().Count(repository.id), 0);   // removed with its file

	// Only the files whose links changed are rewritten; the result must equal a full rebuild.
	std::filesystem::remove(folder / "repo" / "src" / "Machine.cpp");
	Write("src/Gui.cpp", "#include \"Axis.h\"\nvoid OnClick(Axis& axis) { axis.Move(1); axis.Home(); }\n");
	Index();
	EXPECT_TRUE(graph.EdgesTo(RSCore::Instance().Symbols().ByQualifiedName(repository.id, "Axis::Home").back().id, EdgeType::kCalls).size() <= 1u);
	const int edgesIncremental = graph.EdgeCount(repository.id);
	const int callsIncremental = graph.EdgeCount(repository.id, EdgeType::kCalls);
	RSCore::Instance().GetDatabase().ForThisThread().Execute("DELETE FROM graph_file_hashes");   // forces a rewrite of everything
	Index(true);
	EXPECT_EQ(graph.EdgeCount(repository.id), edgesIncremental);
	EXPECT_EQ(graph.EdgeCount(repository.id, EdgeType::kCalls), callsIncremental);
	EXPECT_EQ(callsIncremental, 2);   // OnClick -> Move, OnClick -> Home; Start is gone with Machine.cpp
}

TEST_F(IndexPipelineTest, ATeamMemberStartsFromTheSharedIndex)
{
	Write("src/Axis.h", "class Axis { public: void Home(); };\n");
	Write("src/Axis.cpp", "#include \"Axis.h\"\nvoid Axis::Home() {}\n");
	Write("src/Machine.cpp", "#include \"Axis.h\"\nvoid Start(Axis& axis) { axis.Home(); }\n");
	Index();
	RSCore& core = RSCore::Instance();
	const std::filesystem::path shared = folder / "repo" / ".redsquirrel";
	const SharedIndexExport exported = ExportSharedIndex(repository.id, core.Files(), core.Facts(), shared);
	EXPECT_EQ(exported.files, 3);
	EXPECT_TRUE(std::filesystem::exists(shared / "facts" / "src.facts"));
	const int edges = core.Graph().EdgeCount(repository.id);

	// Someone else, another database and another place on disk, one file edited locally.
	core.Stop();
	std::filesystem::rename(folder / "repo", folder / "checkout");
	std::ofstream(folder / "checkout" / "src" / "Machine.cpp", std::ios::binary)
		<< "#include \"Axis.h\"\nvoid Start(Axis& axis) { axis.Home(); axis.Home(); }\n";
	CoreSettings settings;
	settings.storage.databaseFile = folder / "colleague.db";
	core.Start(settings);
	repository = core.Repositories().Upsert("demo", ToUtf8(folder / "checkout"));
	const IndexRun run = Index();
	EXPECT_EQ(run.status, IndexStatus::Completed);
	EXPECT_EQ(run.filesParsed, 3);   // two from the shared index, one parsed
	EXPECT_EQ(core.Graph().EdgeCount(repository.id), edges);   // the second call is on the same line
	EXPECT_EQ(core.Symbols().ByQualifiedName(repository.id, "Axis::Home").size(), 2u);
}

TEST_F(IndexPipelineTest, ABusyCallerDoesNotHideTheOthers)
{
	std::string busy = "#include \"Axis.h\"\nvoid Busy(Axis& axis)\n{\n";
	for (int line = 0; line < 80; ++line)
		busy += "    axis.Home();\n";
	Write("src/Axis.h", "class Axis { public: void Home(); };\n");
	Write("src/Axis.cpp", "#include \"Axis.h\"\nvoid Axis::Home() {}\n");
	Write("src/Busy.cpp", busy + "}\n");
	Write("src/Quiet.cpp", "#include \"Axis.h\"\nvoid Quiet(Axis& axis) { axis.Home(); }\n");
	Index();
	GraphQueries queries(RSCore::Instance().GetDatabase(), 0.0);
	const std::vector<GraphRow> callers = queries.CallersOf(repository.id, "Axis::Home", 50);
	ASSERT_EQ(callers.size(), 2u);   // 81 calls, but two calling functions
	EXPECT_EQ(callers[0].name, "Busy");
	EXPECT_EQ(callers[1].name, "Quiet");
}

TEST_F(IndexPipelineTest, ACallFollowsTheDeclarationItsFileCanSee)
{
	// Like llama.h: the header declares, a differently named .cpp defines, tools include it relatively or through another header.
	std::filesystem::create_directories(folder / "repo" / "include");
	std::filesystem::create_directories(folder / "repo" / "tools");
	Write("include/api.h", "int api_decode(int batch);\n");
	Write("src/context.cpp", "int api_decode(int batch) { return batch; }\n");
	Write("tools/common.h", "#include \"../include/api.h\"\n");
	Write("tools/direct.cpp", "#include \"../include/api.h\"\nint Direct() { return api_decode(1); }\n");
	Write("tools/nested.cpp", "#include \"common.h\"\nint Nested() { return api_decode(2); }\n");
	Write("tools/blind.cpp", "int Blind() { return api_decode(3); }\n");   // sees no declaration
	Index();
	const auto definitions = RSCore::Instance().Symbols().ByQualifiedName(repository.id, "api_decode");
	const auto definition = std::find_if(definitions.begin(), definitions.end(), [](const SymbolRecord& symbol) { return symbol.isDefinition; });
	ASSERT_NE(definition, definitions.end());
	std::map<std::string, std::string> ruleByCaller;
	for (const GraphEdge& edge : RSCore::Instance().Graph().EdgesTo(definition->id, EdgeType::kCalls))
		ruleByCaller[RSCore::Instance().Symbols().ForFile(edge.fileId).front().name] = edge.resolution;
	EXPECT_EQ(ruleByCaller["Direct"], "declared_in_include");
	EXPECT_EQ(ruleByCaller["Nested"], "declared_in_include");
	EXPECT_EQ(ruleByCaller["Blind"], "global_unique");
}

TEST_F(IndexPipelineTest, AnArgumentsTypePicksTheOverload)
{
	// Like llama_decode: a C wrapper calls one of two one-argument overloads, and an unrelated class has a decode too.
	Write("src/context.h", "struct batch_ext {};\nstruct batch {};\nclass context { public: int decode(const batch_ext& input); int decode(const batch& input); };\n");
	Write("src/context.cpp", "#include \"context.h\"\nint context::decode(const batch_ext& input) { return 1; }\n"
		"int context::decode(const batch& input) { return 2; }\nint api_decode(context* ctx, batch input) { return ctx->decode(input); }\n"
		"int api_guess(context* ctx, int raw) { return ctx->decode(raw); }\n");
	Write("src/base64.h", "struct base64 { static int decode(const char* text); };\n");
	Index();
	GraphQueries queries(RSCore::Instance().GetDatabase(), 0.4);
	const std::vector<GraphRow> picked = queries.CalleesOf(repository.id, "api_decode", 50);
	ASSERT_EQ(picked.size(), 1u);
	EXPECT_EQ(picked[0].name, "context::decode");
	EXPECT_EQ(picked[0].line, 3);   // decode(const batch&)
	const std::vector<GraphRow> guessed = queries.CalleesOf(repository.id, "api_guess", 50);
	ASSERT_EQ(guessed.size(), 2u);   // both overloads of the known class, never base64::decode
	for (const GraphRow& row : guessed)
		EXPECT_EQ(row.name, "context::decode");
}

TEST_F(IndexPipelineTest, LibraryCallsAreNotMatchedToOurClassesByName)
{
	// Like ggml-backend-reg.cpp: std::move and members of std types have namesakes in unrelated classes elsewhere.
	Write("src/cache.h", "struct cache_lru { void move(int from); int size() const; void release(); };\n");
	Write("src/cache.cpp", "#include \"cache.h\"\nvoid cache_lru::move(int from) {}\nint cache_lru::size() const { return 0; }\nvoid cache_lru::release() {}\n");
	Write("src/registry.cpp", "#include \"cache.h\"\n#include <memory>\n#include <string>\n"
		"int keep(std::unique_ptr<int> handle, std::string path) { auto moved = std::move(handle); moved.release(); return path.size(); }\n"
		"void use(cache_lru& cache) { cache.move(1); }\n");
	Index();
	GraphQueries queries(RSCore::Instance().GetDatabase(), 0.0);
	EXPECT_TRUE(queries.CalleesOf(repository.id, "keep", 50).empty());   // std::move, release(), size(): all the library's
	const std::vector<GraphRow> used = queries.CalleesOf(repository.id, "use", 50);
	ASSERT_EQ(used.size(), 1u);   // a receiver whose type is known still finds its method
	EXPECT_EQ(used[0].name, "cache_lru::move");
}

namespace
{
	bool HasSymbol(const IndexChange& change, IndexSymbolChangeKind kind, const std::string& qualifiedName)
	{
		return std::any_of(change.symbols.begin(), change.symbols.end(), [&](const IndexSymbolChange& symbol)
		{
			return (symbol.change == kind && symbol.qualifiedName == qualifiedName);
		});
	}
}

TEST_F(IndexPipelineTest, AReindexOfOneChangedFileSaysWhatChanged)
{
	Write("src/Axis.cpp", "namespace motion {\nvoid Home() {}\nvoid Move(int target) {}\nvoid Keep() {}\n}\n");
	Write("src/Io.h", "struct Io { int Read(); };\n");
	std::vector<IndexChange> events;
	RSCore& core = RSCore::Instance();
	const auto indexWithEvents = [&]
	{
		IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
		pipeline.SetChangeHandler([&events](const IndexChange& change) { events.push_back(change); });
		return pipeline.Run(repository, { false, 0 }, nullptr);
	};

	ASSERT_EQ(indexWithEvents().status, IndexStatus::Completed);
	ASSERT_EQ(events.size(), 1u);   // the first run: everything is new
	EXPECT_EQ(events[0].filesAdded.size(), 2u);
	EXPECT_TRUE(events[0].filesChanged.empty());
	EXPECT_TRUE(HasSymbol(events[0], IndexSymbolChangeKind::Added, "motion::Move"));

	ASSERT_EQ(indexWithEvents().status, IndexStatus::Completed);
	EXPECT_EQ(events.size(), 1u);   // nothing changed: no event

	// Move is gone, Stop is new, Home got longer, Keep only moved down a line.
	Write("src/Axis.cpp", "namespace motion {\nvoid Home()\n{\n}\n\nvoid Keep() {}\nvoid Stop() {}\n}\n");
	ASSERT_EQ(indexWithEvents().status, IndexStatus::Completed);
	ASSERT_EQ(events.size(), 2u);
	const IndexChange& change = events[1];
	EXPECT_EQ(change.repositoryId, repository.id);
	EXPECT_EQ(change.filesChanged, std::vector<std::string>{ "src/Axis.cpp" });
	EXPECT_TRUE(change.filesAdded.empty());
	EXPECT_TRUE(change.filesRemoved.empty());
	EXPECT_TRUE(HasSymbol(change, IndexSymbolChangeKind::Removed, "motion::Move"));
	EXPECT_TRUE(HasSymbol(change, IndexSymbolChangeKind::Added, "motion::Stop"));
	EXPECT_TRUE(HasSymbol(change, IndexSymbolChangeKind::Changed, "motion::Home"));
	EXPECT_FALSE(HasSymbol(change, IndexSymbolChangeKind::Changed, "motion::Keep"));
	EXPECT_FALSE(HasSymbol(change, IndexSymbolChangeKind::Added, "motion::Keep"));
	EXPECT_EQ(change.symbolsTotal, static_cast<int>(change.symbols.size()));
	EXPECT_TRUE(change.graphChanged);

	std::filesystem::remove(folder / "repo" / "src" / "Io.h");
	ASSERT_EQ(indexWithEvents().status, IndexStatus::Completed);
	ASSERT_EQ(events.size(), 3u);
	EXPECT_EQ(events[2].filesRemoved, std::vector<std::string>{ "src/Io.h" });
	EXPECT_TRUE(HasSymbol(events[2], IndexSymbolChangeKind::Removed, "Io"));
}

TEST_F(IndexPipelineTest, TheServiceTellsSubscribersAfterItsStateIsCurrent)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	RSCore& core = RSCore::Instance();
	std::mutex mutex;
	std::vector<IndexChange> events;
	bool runningWhenTold = true;
	const int subscription = core.Indexing().Subscribe([&](const IndexChange& change)
	{
		std::lock_guard<std::mutex> lock(mutex);
		runningWhenTold = core.Indexing().State(change.repositoryId).running;
		events.push_back(change);
	});
	ASSERT_TRUE(core.Indexing().Start(repository.id));
	for (int wait = 0; wait < 2000 && core.Indexing().State(repository.id).running; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	for (int wait = 0; wait < 200; ++wait)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (!events.empty())
				break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	core.Indexing().Unsubscribe(subscription);
	std::lock_guard<std::mutex> lock(mutex);
	ASSERT_EQ(events.size(), 1u);
	EXPECT_EQ(events[0].filesAdded, std::vector<std::string>{ "src/Axis.cpp" });
	EXPECT_FALSE(runningWhenTold);
	// The run was listed in the Activity drawer and ended there.
	const TaskSnapshot snapshot = TaskHub::Instance().Snapshot();
	EXPECT_TRUE(std::any_of(snapshot.history.begin(), snapshot.history.end(), [](const TaskInfo& info)
	{
		return (info.kind == TaskKind::Index && info.state == TaskState::Done && info.title == "Index demo");
	}));
}

TEST_F(IndexPipelineTest, CancelEndsAnIndexRunThatWaitsForAHeldHub)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	RSCore& core = RSCore::Instance();
	TaskHub::Instance().Pause();
	ASSERT_TRUE(core.Indexing().Start(repository.id));
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	EXPECT_TRUE(core.Indexing().State(repository.id).running);   // held, not started
	core.Indexing().Cancel(repository.id);
	bool ended = false;
	for (int wait = 0; wait < 400 && !ended; ++wait)
	{
		ended = !core.Indexing().State(repository.id).running;
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	TaskHub::Instance().Resume();
	EXPECT_TRUE(ended);
}

TEST_F(IndexPipelineTest, UnsubscribeWaitsForAHandlerThatIsRunning)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	RSCore& core = RSCore::Instance();
	std::atomic<bool> inside{ false };
	std::atomic<bool> finished{ false };
	const int subscription = core.Indexing().Subscribe([&](const IndexChange&)
	{
		inside = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		finished = true;
	});
	ASSERT_TRUE(core.Indexing().Start(repository.id));
	for (int wait = 0; wait < 1000 && !inside.load(); ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	ASSERT_TRUE(inside.load());
	core.Indexing().Unsubscribe(subscription);
	EXPECT_TRUE(finished.load());   // it returned only after the call in flight
}

namespace
{
	// Every link row of the repository, as sorted text: the edges, the references and the per-file fingerprints.
	std::vector<std::string> DumpLinks(const std::string& repositoryId)
	{
		Connection& connection = RSCore::Instance().GetDatabase().ForThisThread();
		std::vector<std::string> rows;
		{
			Statement edges = connection.Prepare(
				"SELECT 'E', type, src_id, dst_id, line, printf('%.6f', confidence), ifnull(resolution, '-'), ifnull(access, '-'), ifnull(file_id, '-') "
				"FROM graph_edges WHERE repo_id = ?");
			edges.Bind(1, repositoryId);
			while (edges.Step())
			{
				std::string row;
				for (int column = 0; column < 9; ++column)
					row += edges.Text(column) + "|";
				rows.push_back(row);
			}
		}
		{
			Statement references = connection.Prepare(
				"SELECT 'R', symbol_id, file_id, line, kind, ifnull(enclosing_id, '-'), printf('%.6f', confidence), ifnull(resolution, '-') "
				"FROM symbol_references WHERE repo_id = ?");
			references.Bind(1, repositoryId);
			while (references.Step())
			{
				std::string row;
				for (int column = 0; column < 8; ++column)
					row += references.Text(column) + "|";
				rows.push_back(row);
			}
		}
		{
			Statement hashes = connection.Prepare("SELECT 'H', file_id, edges_hash, references_hash FROM graph_file_hashes WHERE repo_id = ?");
			hashes.Bind(1, repositoryId);
			while (hashes.Step())
				rows.push_back(hashes.Text(0) + "|" + hashes.Text(1) + "|" + hashes.Text(2) + "|" + hashes.Text(3));
		}
		std::sort(rows.begin(), rows.end());
		return rows;
	}
}

// Linking only what a change reaches must leave exactly the rows a full index of the same tree leaves: after each edit the
// stored links are compared with those of a full run over the final tree.
TEST_F(IndexPipelineTest, LinkingOnlyWhatAChangeReachesGivesTheLinksOfAFullIndex)
{
	Write("src/Base.h", "class Base {\npublic:\n\tvirtual void Run();\n\tvoid Tick();\n\tint count_ = 0;\n};\n");
	Write("src/Base.cpp", "#include \"Base.h\"\nvoid Base::Run() { Tick(); }\nvoid Base::Tick() { count_ = count_ + 1; }\n");
	Write("src/Helper.h", "class Helper {\npublic:\n\tvoid Assist();\n\tstatic void Log();\n};\n");
	Write("src/Helper.cpp", "#include \"Helper.h\"\nvoid Helper::Assist() { Log(); }\nvoid Helper::Log() {}\n");
	Write("src/Derived.h", "#include \"Base.h\"\n#include \"Helper.h\"\nclass Derived : public Base {\npublic:\n\tvoid Run() override;\n\tvoid Extra();\n\tHelper* helper_ = nullptr;\n};\n");
	Write("src/Derived.cpp", "#include \"Derived.h\"\nvoid Derived::Run() { Tick(); helper_->Assist(); Helper::Log(); }\nvoid Derived::Extra() { count_ = 2; }\n");
	Write("src/Other.cpp", "#include \"Base.h\"\nvoid UseBase() { Base base; base.Tick(); base.Run(); }\n");
	Write("src/Main.cpp", "#include \"Derived.h\"\nint main() { Derived derived; derived.Run(); derived.Extra(); return 0; }\n");
	Write("src/Util1.cpp", "void Shared() {}\nvoid CallShared() { Shared(); }\n");
	Write("src/Util2.cpp", "void Other2() {}\nvoid CallOther() { Other2(); Shared(); }\n");
	Write("src/Wait.cpp", "#include <condition_variable>\nclass Queue { std::condition_variable ready_; void Push(); void Pop(); };\n"
		"void Queue::Push() { ready_.notify_one(); }\nvoid Queue::Pop() { ready_.wait(); }\n");
	const int codeFiles = 11;
	ASSERT_EQ(Index().status, IndexStatus::Completed);
	EXPECT_EQ(Index().filesLinked, 0);   // nothing changed, nothing linked

	struct Step
	{
		const char* what;
		std::function<void()> edit;
		int mostFilesLinked;   // the partial run must not reach more than this; codeFiles when everything is linked again
	};
	const std::vector<Step> steps = {
		{ "a body edit", [this]() { Write("src/Derived.cpp", "#include \"Derived.h\"\nvoid Derived::Run() { Tick(); Tick(); helper_->Assist(); Helper::Log(); }\nvoid Derived::Extra() { count_ = 2; }\n"); }, 3 },
		{ "a new function nobody calls", [this]() { Write("src/Helper.cpp", "#include \"Helper.h\"\nvoid Helper::Assist() { Log(); }\nvoid Helper::Log() {}\nvoid Unrelated() {}\n"); }, 3 },
		{ "a line inserted above every function", [this]() { Write("src/Base.cpp", "#include \"Base.h\"\n// moved\n\nvoid Base::Run() { Tick(); }\nvoid Base::Tick() { count_ = count_ + 1; }\n"); }, codeFiles },
		{ "a second definition of a called name", [this]() { Write("src/Util2.cpp", "void Other2() {}\nvoid Shared() {}\nvoid CallOther() { Other2(); Shared(); }\n"); }, codeFiles },
		{ "a method of the base class that derived classes call", [this]() { Write("src/Base.h", "class Base {\npublic:\n\tvirtual void Run();\n\tvoid Tick();\n\tvoid Tock();\n\tint count_ = 0;\n};\n"); }, codeFiles },
		{ "a base class dropped", [this]() { Write("src/Derived.h", "#include \"Base.h\"\n#include \"Helper.h\"\nclass Derived {\npublic:\n\tvoid Run();\n\tvoid Extra();\n\tHelper* helper_ = nullptr;\n};\n"); }, codeFiles },
		{ "an include removed", [this]() { Write("src/Derived.h", "#include \"Helper.h\"\nclass Derived {\npublic:\n\tvoid Run();\n\tvoid Extra();\n\tHelper* helper_ = nullptr;\n};\n"); }, codeFiles },
		{ "the base class back", [this]() { Write("src/Derived.h", "#include \"Base.h\"\n#include \"Helper.h\"\nclass Derived : public Base {\npublic:\n\tvoid Run() override;\n\tvoid Extra();\n\tHelper* helper_ = nullptr;\n};\n"); }, codeFiles },
		{ "a member variable of another type", [this]() { Write("src/Derived.h", "#include \"Base.h\"\n#include \"Helper.h\"\nclass Derived : public Base {\npublic:\n\tvoid Run() override;\n\tvoid Extra();\n\tBase* helper_ = nullptr;\n};\n"); }, codeFiles },
		{ "a notify in a file with a wait", [this]() { Write("src/Wait.cpp", "#include <condition_variable>\nclass Queue { std::condition_variable ready_; void Push(); void Pop(); };\n"
			"void Queue::Push() { ready_.notify_all(); }\nvoid Queue::Pop() { ready_.wait(); }\n"); }, codeFiles },
		{ "a new file", [this]() { Write("src/Extra.cpp", "#include \"Helper.h\"\nvoid ExtraUser() { Helper helper; helper.Assist(); }\n"); }, codeFiles },
		{ "a file removed", [this]() { std::filesystem::remove(folder / "repo" / "src" / "Extra.cpp"); }, codeFiles },
	};
	bool anyPartial = false;
	for (const Step& step : steps)
	{
		SCOPED_TRACE(step.what);
		step.edit();
		const IndexRun partial = Index();
		ASSERT_EQ(partial.status, IndexStatus::Completed);
		EXPECT_LE(partial.filesLinked, step.mostFilesLinked + 1);
		anyPartial = anyPartial || partial.filesLinked < codeFiles;
		const std::vector<std::string> incremental = DumpLinks(repository.id);
		ASSERT_EQ(Index(true).status, IndexStatus::Completed);   // the whole tree again, every file linked
		const std::vector<std::string> everything = DumpLinks(repository.id);
		EXPECT_EQ(incremental, everything);
		EXPECT_FALSE(everything.empty());
	}
	EXPECT_TRUE(anyPartial);   // the partial path ran at all
}

namespace
{
	// Symbols and saved facts of the repository, as sorted text, for comparing two runs.
	std::vector<std::string> DumpSymbolsAndFacts(const std::string& repositoryId)
	{
		Connection& connection = RSCore::Instance().GetDatabase().ForThisThread();
		std::vector<std::string> rows;
		{
			Statement symbols = connection.Prepare("SELECT id, file_id, kind, qualified_name, start_line, end_line, signature FROM symbols WHERE repo_id = ?");
			symbols.Bind(1, repositoryId);
			while (symbols.Step())
			{
				std::string row = "S|";
				for (int column = 0; column < 7; ++column)
					row += symbols.Text(column) + "|";
				rows.push_back(row);
			}
		}
		{
			Statement facts = connection.Prepare("SELECT file_id, parser_version, facts FROM file_facts WHERE repo_id = ?");
			facts.Bind(1, repositoryId);
			while (facts.Step())
				rows.push_back("F|" + facts.Text(0) + "|" + facts.Text(1) + "|" + facts.Text(2));
		}
		{
			Statement files = connection.Prepare("SELECT id, parse_status FROM files WHERE repo_id = ?");
			files.Bind(1, repositoryId);
			while (files.Step())
				rows.push_back("P|" + files.Text(0) + "|" + files.Text(1));
		}
		std::sort(rows.begin(), rows.end());
		return rows;
	}

	void WriteManyFiles(const std::filesystem::path& repo, int count)
	{
		for (int index = 0; index < count; ++index)
		{
			const std::string name = "Part" + std::to_string(index);
			const std::string next = "Part" + std::to_string((index + 1) % count);
			std::ofstream(repo / "src" / (name + ".h"), std::ios::binary) << "class " << name << " {\npublic:\n\tvoid Run();\n\tstatic int Count();\n};\n";
			std::ofstream(repo / "src" / (name + ".cpp"), std::ios::binary) << "#include \"" << name << ".h\"\n#include \"" << next << ".h\"\n"
				"void " << name << "::Run() { " << next << "::Count(); Count(); }\nint " << name << "::Count() { return " << index << "; }\n";
		}
	}
}

TEST_F(IndexPipelineTest, AParallelIndexGivesTheResultsOfASerialOne)
{
	WriteManyFiles(folder / "repo", 40);
	Write("README.md", "# Demo\n\n## Part\n");
	RSCore& core = RSCore::Instance();
	const auto run = [&](int threads, TaskHub& hub)
	{
		IndexSettings settings = core.Settings().index;
		settings.parseThreads = threads;
		IndexPipeline pipeline(core.IndexingStores(), settings);
		pipeline.SetHub(hub);
		return pipeline.Run(repository, { true, 0 }, nullptr);
	};
	TaskHubSettings hubSettings;
	hubSettings.backgroundThreads = 3;
	TaskHub hub(hubSettings);
	const IndexRun serial = run(1, hub);
	ASSERT_EQ(serial.status, IndexStatus::Completed);
	const std::vector<std::string> serialRows = DumpSymbolsAndFacts(repository.id);
	const std::vector<std::string> serialLinks = DumpLinks(repository.id);
	ASSERT_GT(serialRows.size(), 100u);
	ASSERT_FALSE(serialLinks.empty());

	const IndexRun parallel = run(4, hub);
	ASSERT_EQ(parallel.status, IndexStatus::Completed);
	EXPECT_EQ(parallel.filesTotal, serial.filesTotal);
	EXPECT_EQ(parallel.filesParsed, serial.filesParsed);
	EXPECT_EQ(parallel.symbolsWritten, serial.symbolsWritten);
	EXPECT_EQ(parallel.edgesWritten, serial.edgesWritten);
	EXPECT_EQ(DumpSymbolsAndFacts(repository.id), serialRows);
	EXPECT_EQ(DumpLinks(repository.id), serialLinks);
	EXPECT_TRUE(hub.WaitForIdle(5.0));   // no helper job is left behind
}

TEST_F(IndexPipelineTest, AParallelIndexFinishesOnAPoolThatCannotStartHelpers)
{
	WriteManyFiles(folder / "repo", 12);
	RSCore& core = RSCore::Instance();
	TaskHubSettings hubSettings;
	hubSettings.backgroundThreads = 1;
	TaskHub hub(hubSettings);
	hub.Pause();   // no helper can start: the caller does all of the work
	IndexSettings settings = core.Settings().index;
	settings.parseThreads = 4;
	IndexPipeline pipeline(core.IndexingStores(), settings);
	pipeline.SetHub(hub);
	const IndexRun finished = pipeline.Run(repository, { true, 0 }, nullptr);
	hub.Resume();
	EXPECT_EQ(finished.status, IndexStatus::Completed);
	EXPECT_EQ(finished.filesParsed, 24);
	EXPECT_TRUE(hub.WaitForIdle(5.0));
}

TEST_F(IndexPipelineTest, ACancelAtAnyStageLeavesAConsistentStateThatTheNextRunRepairs)
{
	WriteManyFiles(folder / "repo", 60);
	RSCore& core = RSCore::Instance();
	Connection& connection = core.GetDatabase().ForThisThread();
	for (const char* stage : { "scanning", "documents", "resolving", "graph" })
	{
		SCOPED_TRACE(stage);
		std::atomic<bool> cancel{ false };
		IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
		const IndexRun cancelled = pipeline.Run(repository, { true, 0 }, [&](const IndexProgress& progress)
		{
			if (progress.stage == stage)
				cancel = true;
		}, &cancel);
		EXPECT_EQ(cancelled.status, IndexStatus::Cancelled);
		EXPECT_EQ(core.IndexRuns().Latest(repository.id)->status, IndexStatus::Cancelled);
		// Whatever was written, no file claims to be parsed while its facts are missing.
		Statement orphans = connection.Prepare(
			"SELECT COUNT(*) FROM files f WHERE f.repo_id = ? AND f.parse_status IN ('ok', 'partial') AND (f.rel_path LIKE '%.cpp' OR f.rel_path LIKE '%.h') "
			"AND NOT EXISTS (SELECT 1 FROM file_facts x WHERE x.file_id = f.id)");
		orphans.Bind(1, repository.id);
		ASSERT_TRUE(orphans.Step());
		EXPECT_EQ(orphans.Int(0), 0);
		ASSERT_EQ(Index().status, IndexStatus::Completed);   // the next run finishes what is missing
		const std::vector<std::string> repaired = DumpSymbolsAndFacts(repository.id);
		const std::vector<std::string> repairedLinks = DumpLinks(repository.id);
		ASSERT_EQ(Index(true).status, IndexStatus::Completed);
		EXPECT_EQ(DumpSymbolsAndFacts(repository.id), repaired);
		EXPECT_EQ(DumpLinks(repository.id), repairedLinks);
	}
}

TEST_F(IndexPipelineTest, TheStatusSnapshotAdvancesAndIsReadWithoutTheServiceLock)
{
	WriteManyFiles(folder / "repo", 30);
	RSCore& core = RSCore::Instance();
	const std::uint64_t before = core.Indexing().StatusVersion();
	ASSERT_TRUE(core.Indexing().Start(repository.id));
	std::uint64_t last = core.Indexing().StatusVersion();
	bool sawRunning = false;
	bool monotonic = true;
	for (int wait = 0; wait < 4000; ++wait)
	{
		const IndexState state = core.Indexing().Snapshot(repository.id);   // lock-free read of the published board
		const std::uint64_t version = core.Indexing().StatusVersion();
		monotonic = monotonic && (version >= last);
		last = version;
		sawRunning = sawRunning || state.running;
		if (!state.running && state.lastRun)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	}
	EXPECT_TRUE(monotonic);
	EXPECT_TRUE(sawRunning);
	EXPECT_GT(last, before);
	const std::shared_ptr<const IndexStatusBoard> board = core.Indexing().StatusBoard();
	ASSERT_TRUE(board);
	const auto found = board->byRepository.find(repository.id);
	ASSERT_NE(found, board->byRepository.end());
	EXPECT_FALSE(found->second.running);
	ASSERT_TRUE(found->second.lastRun.has_value());
	EXPECT_EQ(found->second.lastRun->status, IndexStatus::Completed);
	EXPECT_EQ(found->second.lastRun->filesParsed, 60);
	EXPECT_EQ(found->second.progress.stage, "completed");
	EXPECT_EQ(core.Indexing().Snapshot(repository.id).progress.stage, "completed");   // the old API reads the same board
}

TEST_F(IndexPipelineTest, AThrowingChangeHandlerDoesNotKeepTheOthersFromTheChange)
{
	Write("src/Axis.cpp", "void Home() {}\n");
	RSCore& core = RSCore::Instance();
	std::atomic<int> thrown{ 0 };
	std::atomic<int> told{ 0 };
	// Subscribers are told in the order they subscribed: both throwing ones come before the one that must still hear it.
	const int first = core.Indexing().Subscribe([&](const IndexChange&)
	{
		++thrown;
		throw std::runtime_error("handler broke");
	});
	const int second = core.Indexing().Subscribe([&](const IndexChange&)
	{
		++thrown;
		throw 7;
	});
	const int third = core.Indexing().Subscribe([&](const IndexChange&) { ++told; });
	ASSERT_TRUE(core.Indexing().Start(repository.id));
	for (int wait = 0; wait < 2000 && told.load() == 0; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	core.Indexing().Unsubscribe(first);
	core.Indexing().Unsubscribe(second);
	core.Indexing().Unsubscribe(third);
	EXPECT_EQ(thrown.load(), 2);
	EXPECT_EQ(told.load(), 1);
}
