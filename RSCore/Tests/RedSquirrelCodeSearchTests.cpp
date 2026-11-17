#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelCodeGrepTool.h"
#include "RedSquirrelCodeSearch.h"
#include "RedSquirrelCodeSearchNode.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelFlowSpec.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelTrigramIndex.h"

namespace redsquirrel { void RegisterBuiltInNodeSpecs(NodeSpecRegistry& registry); }   // RedSquirrelFlowSpecTable.cpp

using namespace redsquirrel;
using namespace redsquirrel::grep;

namespace
{
	TaskHubSettings Threads(int count)
	{
		TaskHubSettings settings;
		settings.backgroundThreads = count;
		settings.belowNormalPriority = false;
		return settings;
	}

	class CodeSearchTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			static std::atomic<int> counter{ 0 };
			// Outside any repository; the ceiling keeps git from looking above it for a work tree.
			base = std::filesystem::temp_directory_path() / ("redsquirrel_grep_" + std::to_string(++counter) + "_" +
				std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
			std::filesystem::remove_all(base);
			root = base / "repo";
			std::filesystem::create_directories(root);
#ifdef _WIN32
			_putenv_s("GIT_CEILING_DIRECTORIES", base.string().c_str());
#else
			setenv("GIT_CEILING_DIRECTORIES", base.string().c_str(), 1);
#endif
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(base, error);
		}

		void Write(const std::string& relative, const std::string& text)
		{
			const std::filesystem::path path = root / relative;
			std::filesystem::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary) << text;
		}

		void Age(const std::string& relative)
		{
			std::filesystem::last_write_time(root / relative, std::filesystem::file_time_type::clock::now() - std::chrono::hours(1));
		}

		void InitGit()
		{
			ASSERT_TRUE(RunProcess("git", { "init", "-q" }, root).Succeeded());
		}

		SearchResult Run(CodeSearch& search, SearchQuery query)
		{
			return search.Search(std::move(query)).get();
		}

		static std::vector<std::string> Locations(const SearchResult& result)
		{
			std::vector<std::string> places;
			for (const SearchHit& hit : result.hits)
				places.push_back(hit.path + ":" + std::to_string(hit.line));
			return places;
		}

		static SearchQuery Query(const std::string& pattern)
		{
			SearchQuery query;
			query.pattern = pattern;
			return query;
		}

		std::filesystem::path base;
		std::filesystem::path root;
		TaskHub hub{ Threads(3) };
	};
}

TEST_F(CodeSearchTest, ALiteralIsFoundWithLineColumnAndText)
{
	Write("src/a.cpp", "int main()\n{\n\tLog(\"homing started\");\n}\n");
	Write("src/b.cpp", "nothing here\n");
	CodeSearch search(root, &hub);
	const SearchResult result = Run(search, Query("homing started"));
	ASSERT_TRUE(result.error.empty()) << result.error;
	ASSERT_EQ(result.hits.size(), 1u);
	EXPECT_EQ(result.hits[0].path, "src/a.cpp");
	EXPECT_EQ(result.hits[0].line, 3);
	EXPECT_EQ(result.hits[0].column, 7);
	EXPECT_EQ(result.hits[0].text, "\tLog(\"homing started\");");
	EXPECT_EQ(result.filesSearched, 2u);
	EXPECT_FALSE(result.truncated);
}

TEST_F(CodeSearchTest, CaseDoesNotMatterUnlessAsked)
{
	Write("a.txt", "Hello World\nhello world\nHELLO\n");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Run(search, Query("hello")).hits.size(), 3u);
	SearchQuery exact = Query("hello");
	exact.caseSensitive = true;
	const SearchResult result = Run(search, exact);
	ASSERT_EQ(result.hits.size(), 1u);
	EXPECT_EQ(result.hits[0].line, 2);
}

TEST_F(CodeSearchTest, WholeWordSkipsPartsOfLongerNames)
{
	Write("a.txt", "Home()\nGoHome()\nHomeAxis\nrun Home now\n");
	CodeSearch search(root, &hub);
	SearchQuery query = Query("Home");
	query.wholeWord = true;
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "a.txt:1", "a.txt:4" }));
	query.regex = true;
	query.pattern = "Ho.e";
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "a.txt:1", "a.txt:4" }));
}

TEST_F(CodeSearchTest, ARegexMatchesPerLine)
{
	Write("a.cpp", "Move(1);\nMove(22);\nMoveTo(3);\nmove(x);\n");
	CodeSearch search(root, &hub);
	SearchQuery query = Query("Move\\(\\d+\\)");
	query.regex = true;
	query.caseSensitive = true;
	const SearchResult result = Run(search, query);
	EXPECT_EQ(Locations(result), (std::vector<std::string>{ "a.cpp:1", "a.cpp:2" }));
	query.caseSensitive = false;
	query.pattern = "^move\\(";
	EXPECT_EQ(Run(search, query).hits.size(), 3u);   // Move(1) Move(22) move(x); MoveTo( has no "(" after "move"
}

TEST_F(CodeSearchTest, BadAndDangerousRegexesGiveAnError)
{
	Write("a.txt", "aaaa\n");
	CodeSearch search(root, &hub);
	for (const char* pattern : { "([a-", "(a+)+b", "(a|aa)*c", "(x)\\1", "" })
	{
		SearchQuery query = Query(pattern);
		query.regex = true;
		const SearchResult result = Run(search, query);
		EXPECT_FALSE(result.error.empty()) << pattern;
		EXPECT_TRUE(result.hits.empty());
	}
	SearchQuery longPattern = Query(std::string(600, 'a') + "+");
	longPattern.regex = true;
	EXPECT_NE(Run(search, longPattern).error.find("too long"), std::string::npos);
	SearchQuery fine = Query("(ab)+c?a");
	fine.regex = true;
	EXPECT_TRUE(Run(search, fine).error.empty());
}

TEST_F(CodeSearchTest, GlobsIncludeAndExclude)
{
	Write("src/a.cpp", "token\n");
	Write("src/deep/b.cpp", "token\n");
	Write("src/c.h", "token\n");
	Write("tests/d.cpp", "token\n");
	Write("CMakeLists.txt", "token\n");
	CodeSearch search(root, &hub);
	SearchQuery query = Query("token");
	query.includeGlobs = { "*.cpp" };
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "src/a.cpp:1", "src/deep/b.cpp:1", "tests/d.cpp:1" }));
	query.excludeGlobs = { "tests/**", "deep" };
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "src/a.cpp:1" }));
	query.includeGlobs = { "src/**" };
	query.excludeGlobs = { "*.h" };
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "src/a.cpp:1", "src/deep/b.cpp:1" }));
	query.includeGlobs = { "CMakeLists.txt" };
	query.excludeGlobs.clear();
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "CMakeLists.txt:1" }));
	EXPECT_TRUE(GlobMatch("src/**/*.cpp", "src/a.cpp"));
	EXPECT_TRUE(GlobMatch("src/**/*.cpp", "src/x/y/a.cpp"));
	EXPECT_FALSE(GlobMatch("src/*.cpp", "src/x/a.cpp"));
	EXPECT_TRUE(GlobMatch("a?c[0-9]", "abc7"));
	EXPECT_FALSE(GlobMatch("a?c[!0-9]", "abc7"));
}

TEST_F(CodeSearchTest, GitignoreIsRespectedInAGitRepository)
{
	InitGit();
	Write(".gitignore", "*.log\n/generated/\n!keep.log\n");
	Write("src/a.cpp", "token\n");
	Write("debug.log", "token\n");
	Write("keep.log", "token\n");
	Write("generated/g.cpp", "token\n");
	Write("src/sub/.gitignore", "local.txt\n");
	Write("src/sub/local.txt", "token\n");
	Write("src/sub/other.txt", "token\n");
	Write(".git/hooks/note.txt", "token\n");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Locations(Run(search, Query("token"))), (std::vector<std::string>{ "keep.log:1", "src/a.cpp:1", "src/sub/other.txt:1" }));
}

TEST_F(CodeSearchTest, GitignoreIsRespectedWithoutGitToo)
{
	Write(".gitignore", "*.log\n/generated/\n!keep.log\ndocs/*.md\n**/cache/\n");
	Write("src/a.cpp", "token\n");
	Write("debug.log", "token\n");
	Write("keep.log", "token\n");
	Write("generated/g.cpp", "token\n");
	Write("docs/x.md", "token\n");
	Write("docs/deep/y.md", "token\n");
	Write("src/cache/c.txt", "token\n");
	Write("src/sub/.gitignore", "local.txt\n");
	Write("src/sub/local.txt", "token\n");
	Write("src/sub/other.txt", "token\n");
	Write("build/out.txt", "token\n");
	Write("out/out.txt", "token\n");
	Write("node_modules/m.js", "token\n");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Locations(Run(search, Query("token"))), (std::vector<std::string>{ "docs/deep/y.md:1", "keep.log:1", "src/a.cpp:1", "src/sub/other.txt:1" }));
}

TEST_F(CodeSearchTest, BinaryAndLargeFilesAreSkipped)
{
	Write("text.txt", "token\n");
	Write("binary.dat", std::string("token\0token", 11));
	Write("big.txt", std::string(4 * 1024 * 1024 + 10, 'x') + "\ntoken\n");
	Write("late_nul.txt", std::string(9000, 'a') + "token\n" + std::string(1, '\0'));   // the NUL is past the first 8 KB
	CodeSearch search(root, &hub);
	const SearchResult result = Run(search, Query("token"));
	EXPECT_EQ(Locations(result), (std::vector<std::string>{ "text.txt:1", "late_nul.txt:1" }));   // a whole word ranks first
	EXPECT_EQ(result.filesSkipped, 2u);
	EXPECT_EQ(result.filesSearched, 2u);
}

TEST_F(CodeSearchTest, MaxHitsAndMaxBytesTruncate)
{
	for (int file = 0; file < 5; ++file)
	{
		std::string text;
		for (int line = 0; line < 10; ++line)
			text += "token number " + std::to_string(line) + "\n";
		Write("f" + std::to_string(file) + ".txt", text);
	}
	CodeSearch search(root, &hub);
	SearchQuery query = Query("token");
	query.maxHits = 7;
	SearchResult result = Run(search, query);
	EXPECT_EQ(result.hits.size(), 7u);
	EXPECT_TRUE(result.truncated);
	EXPECT_EQ(result.totalHits, 50u);
	EXPECT_EQ(result.omittedHits, 43u);
	EXPECT_EQ(result.omittedFiles, 5u);
	query.maxHits = 100;
	query.maxBytes = 300;
	result = Run(search, query);
	EXPECT_TRUE(result.truncated);
	EXPECT_LT(result.hits.size(), 20u);
	EXPECT_GE(result.hits.size(), 1u);
	query.maxBytes = 1 << 20;
	result = Run(search, query);
	EXPECT_FALSE(result.truncated);
	EXPECT_EQ(result.hits.size(), 50u);
	const std::string rendered = RenderSearchResult(Run(search, [&] { SearchQuery q = Query("token"); q.maxHits = 3; return q; }()), 4096, false);
	EXPECT_NE(rendered.find("47 more hits in 5 files"), std::string::npos) << rendered;
}

TEST_F(CodeSearchTest, ATimeoutKeepsWhatWasFound)
{
	for (int file = 0; file < 200; ++file)
		Write("f" + std::to_string(file) + ".txt", "token\n");
	CodeSearch search(root, &hub);
	SearchQuery query = Query("token");
	query.timeout = std::chrono::milliseconds(0);
	const SearchResult result = Run(search, query);
	EXPECT_TRUE(result.timedOut);
	EXPECT_TRUE(result.error.empty());
	EXPECT_LT(result.hits.size(), 200u);
}

TEST_F(CodeSearchTest, CancelStopsTheSearchQuickly)
{
	for (int file = 0; file < 600; ++file)
		Write("d" + std::to_string(file % 20) + "/f" + std::to_string(file) + ".txt", std::string(1000, 'a') + "\nnever\n");
	CodeSearch search(root, &hub);
	std::atomic<bool> cancel{ true };
	SearchQuery query = Query("a+b");
	query.regex = true;
	query.timeout = std::chrono::seconds(30);
	auto started = std::chrono::steady_clock::now();
	SearchResult result = search.Search(query, &cancel).get();
	EXPECT_TRUE(result.cancelled);
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(100));

	// Cancelled while it runs: the answer comes within 100 ms of the flag.
	cancel = false;
	std::future<SearchResult> running = search.Search(query, &cancel);
	std::this_thread::sleep_for(std::chrono::milliseconds(20));
	const auto flagged = std::chrono::steady_clock::now();
	cancel = true;
	result = running.get();
	EXPECT_LT(std::chrono::steady_clock::now() - flagged, std::chrono::milliseconds(100));
	EXPECT_TRUE(result.cancelled || result.filesSearched >= 600u);
}

TEST_F(CodeSearchTest, ContextLinesComeFromTheFile)
{
	Write("a.txt", "one\ntwo\nthree token\nfour\nfive\nsix\n");
	Write("b.txt", "token first\nsecond\n");
	CodeSearch search(root, &hub);
	SearchQuery query = Query("token");
	query.contextLines = 2;
	const SearchResult result = Run(search, query);
	ASSERT_EQ(result.hits.size(), 2u);
	EXPECT_EQ(result.hits[0].path, "a.txt");
	EXPECT_EQ(result.hits[0].before, (std::vector<std::string>{ "one", "two" }));
	EXPECT_EQ(result.hits[0].after, (std::vector<std::string>{ "four", "five" }));
	EXPECT_TRUE(result.hits[1].before.empty());
	EXPECT_EQ(result.hits[1].after, (std::vector<std::string>{ "second" }));
	query.contextLines = 0;
	EXPECT_TRUE(Run(search, query).hits[0].before.empty());
}

TEST_F(CodeSearchTest, RankingIsExactCaseThenWholeWordAndDeterministic)
{
	Write("a.txt", "xxHELLOxx\n");        // neither
	Write("b.txt", "HELLO there\n");     // whole word, wrong case
	Write("c.txt", "hello there\n");     // exact case and whole word
	Write("d.txt", "hellos\n");          // exact case, not a word
	CodeSearch search(root, &hub);
	const SearchResult first = Run(search, Query("hello"));
	EXPECT_EQ(Locations(first), (std::vector<std::string>{ "c.txt:1", "d.txt:1", "b.txt:1", "a.txt:1" }));
	EXPECT_EQ(first.hits[0].rank, 3);
	for (int round = 0; round < 5; ++round)
		EXPECT_EQ(Locations(Run(search, Query("hello"))), Locations(first));
}

TEST_F(CodeSearchTest, TheEnclosingSymbolResolverIsUsedAndFocusComesFirst)
{
	Write("a.cpp", "void Alpha()\n{\n\tLog(\"token\");\n}\n");
	Write("b.cpp", "void Beta()\n{\n\tLog(\"token\");\n}\n");
	CodeSearch search(root, &hub);
	std::atomic<int> calls{ 0 };
	search.SetEnclosingResolver([&calls](const std::string& path, int line) -> std::string
		{
			++calls;
			return (line == 3 ? (path == "a.cpp" ? "Alpha" : "Axis::Beta") : std::string());
		});
	SearchResult result = Run(search, Query("token"));
	ASSERT_EQ(result.hits.size(), 2u);
	EXPECT_EQ(result.hits[0].enclosingSymbol, "Alpha");
	EXPECT_EQ(result.hits[1].enclosingSymbol, "Axis::Beta");
	EXPECT_GE(calls.load(), 2);
	SearchQuery focused = Query("token");
	focused.focusSymbols = { "Beta" };
	result = Run(search, focused);
	ASSERT_EQ(result.hits.size(), 2u);
	EXPECT_EQ(result.hits[0].path, "b.cpp");
	EXPECT_TRUE(result.hits[0].inFocus);
	EXPECT_FALSE(result.hits[1].inFocus);
	// A resolver in the query wins over the CodeSearch's own.
	SearchQuery own = Query("token");
	own.resolveSymbol = [](const std::string&, int) { return std::string("Own"); };
	EXPECT_EQ(Run(search, own).hits[0].enclosingSymbol, "Own");
}

TEST_F(CodeSearchTest, ParallelAndSerialSearchesAgree)
{
	for (int file = 0; file < 400; ++file)
	{
		std::string text;
		for (int line = 0; line < 30; ++line)
			text += (((file * 7 + line) % 11 == 0) ? "Token here " : "filler ") + std::to_string(line) + "\n";
		Write("d" + std::to_string(file % 9) + "/f" + std::to_string(file) + ".txt", text);
	}
	CodeSearch search(root, &hub);
	for (const bool regex : { false, true })
	{
		SearchQuery query = Query(regex ? "tok[a-z]n here" : "token here");
		query.regex = regex;
		query.maxHits = 100000;
		query.maxBytes = 1 << 26;
		query.useTrigram = false;
		SearchResult parallel = Run(search, query);
		query.parallel = false;
		SearchResult serial = Run(search, query);
		ASSERT_GT(parallel.hits.size(), 100u);
		EXPECT_EQ(Locations(parallel), Locations(serial));
		EXPECT_EQ(parallel.filesSearched, serial.filesSearched);
		// A truncated list is the same too.
		query.maxHits = 25;
		query.parallel = true;
		const SearchResult shortParallel = Run(search, query);
		query.parallel = false;
		EXPECT_EQ(Locations(shortParallel), Locations(Run(search, query)));
	}
}

TEST_F(CodeSearchTest, TheTrigramFilterSkipsFilesAndChangesNothing)
{
	for (int file = 0; file < 60; ++file)
	{
		Write("f" + std::to_string(file) + ".txt", "ordinary content of file " + std::to_string(file) + "\n" + (file == 17 ? "the rare_marker_xyz is here\n" : "") + "more text\n");
		Age("f" + std::to_string(file) + ".txt");
	}
	Write("fresh.txt", "rare_marker_xyz in a file written just now\n");   // too fresh to be trusted: always read
	CodeSearch search(root, &hub);
	SearchQuery query = Query("rare_marker_xyz");
	const SearchResult first = Run(search, query);   // fills the filter
	EXPECT_EQ(first.trigramSkipped, 0u);
	EXPECT_EQ(search.Trigrams().FileCount(), 60u);
	const SearchResult second = Run(search, query);
	EXPECT_EQ(Locations(second), (std::vector<std::string>{ "f17.txt:2", "fresh.txt:1" }));
	EXPECT_EQ(second.trigramSkipped, 59u);
	query.useTrigram = false;
	const SearchResult plain = Run(search, query);
	EXPECT_EQ(Locations(plain), Locations(second));
	EXPECT_EQ(plain.trigramSkipped, 0u);
	// A changed file is read again.
	Write("f3.txt", "now with RARE_MARKER_XYZ inside\n");
	Age("f3.txt");
	std::filesystem::last_write_time(root / "f3.txt", std::filesystem::file_time_type::clock::now() - std::chrono::minutes(30));
	query.useTrigram = true;
	EXPECT_EQ(Locations(Run(search, query)), (std::vector<std::string>{ "f17.txt:2", "fresh.txt:1", "f3.txt:1" }));   // wrong case ranks last
	// Short patterns are never filtered.
	EXPECT_EQ(Run(search, Query("zz")).trigramSkipped, 0u);
}

TEST_F(CodeSearchTest, TheFileListIsCachedAndCanBeInvalidated)
{
	Write("a.txt", "token\n");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Run(search, Query("token")).hits.size(), 1u);
	Write("b.txt", "token\n");
	EXPECT_EQ(Run(search, Query("token")).hits.size(), 1u);   // the list is two seconds old at most
	search.InvalidateFileList();
	EXPECT_EQ(Run(search, Query("token")).hits.size(), 2u);
	EXPECT_EQ(&CodeSearchFor(root), &CodeSearchFor(root / "." / ""));
}

TEST_F(CodeSearchTest, SearchAndWaitGivesTheSameAsTheFuture)
{
	Write("a.txt", "token\n");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Locations(search.SearchAndWait(Query("token"))), Locations(Run(search, Query("token"))));
}

namespace
{
	AgentSandbox SandboxFor(const std::filesystem::path& root, bool task)
	{
		AgentSandbox sandbox;
		sandbox.root = root;
		sandbox.personRepo = root.parent_path() / "person";
		sandbox.task = task;
		return sandbox;
	}
}

TEST_F(CodeSearchTest, TheToolAnswersGroupedByFileAndStaysInTheRoot)
{
	Write("src/a.cpp", "int a;\nLog(\"disk full\");\nint b;\n");
	Write("src/b.cpp", "// disk full is handled\n");
	Write("../outside.txt", "disk full secret\n");
	AgentToolBackend backend;
	backend.enclosingSymbol = [](const std::string& path, int) { return (path == "src/a.cpp" ? std::string("Disk::Check") : std::string()); };
	AgentToolSession session(SandboxFor(root, false), backend);
	AgentToolResult answer = session.Call("code.grep", { { "pattern", "disk full" }, { "context", 0 } });
	ASSERT_EQ(answer.outcome, AgentToolOutcome::Allowed) << answer.reason;
	EXPECT_FALSE(answer.result.isError);
	EXPECT_EQ(answer.cls, AgentToolClass::Read);
	EXPECT_EQ(answer.result.content, "src/a.cpp:2: Log(\"disk full\");\n  in Disk::Check\n\nsrc/b.cpp:1: // disk full is handled\n");
	EXPECT_EQ(answer.result.content.find("secret"), std::string::npos);

	answer = session.Call("code.grep", { { "pattern", "disk full" }, { "context", 1 }, { "include", "src/a.cpp" } });
	EXPECT_NE(answer.result.content.find("src/a.cpp-1- int a;"), std::string::npos);
	EXPECT_NE(answer.result.content.find("src/a.cpp-3- int b;"), std::string::npos);

	answer = session.Call("code.grep", { { "pattern", "nothing like this" } });
	EXPECT_FALSE(answer.result.isError);
	EXPECT_NE(answer.result.content.find("no matches"), std::string::npos);

	for (const char* glob : { "../*.txt", "src/../../*", "/etc/*", "C:/Windows/*" })
	{
		answer = session.Call("code.grep", { { "pattern", "disk" }, { "include", glob } });
		EXPECT_TRUE(answer.result.isError) << glob;
		EXPECT_NE(answer.result.content.find("leaves the job's root"), std::string::npos) << glob;
	}
	answer = session.Call("code.grep", { { "regex", true } });
	EXPECT_TRUE(answer.result.isError);
	answer = session.Call("code.grep", { { "pattern", "(a+)+b" }, { "regex", true } });
	EXPECT_TRUE(answer.result.isError);
}

TEST_F(CodeSearchTest, TheToolCutsToTheBudgetAndSaysWhatIsLeft)
{
	for (int file = 0; file < 30; ++file)
	{
		std::string text;
		for (int line = 0; line < 20; ++line)
			text += "marker line " + std::to_string(line) + " " + std::string(60, 'x') + "\n";
		Write("m" + std::to_string(file) + ".txt", text);
	}
	AgentToolSession session(SandboxFor(root, true), AgentToolBackend{});
	const AgentToolResult answer = session.Call("code.grep", { { "pattern", "marker line" }, { "max_hits", 200 }, { "context", 0 } });
	EXPECT_LE(answer.result.content.size(), kAgentToolOutputBytes);
	EXPECT_NE(answer.result.content.find("more hits in"), std::string::npos) << answer.result.content.substr(answer.result.content.size() - 200);
}

#ifndef _WIN32
TEST_F(CodeSearchTest, ALinkOutOfTheRootIsNotFollowed)
{
	Write("../secret/s.txt", "token secret\n");
	Write("in.txt", "token\n");
	std::filesystem::create_symlink(base / "secret" / "s.txt", root / "link.txt");
	std::filesystem::create_directory_symlink(base / "secret", root / "linkdir");
	CodeSearch search(root, &hub);
	EXPECT_EQ(Locations(Run(search, Query("token"))), (std::vector<std::string>{ "in.txt:1" }));
}
#endif

TEST(CodeSearchRegistry, TheMcpDoorListsTheTool)
{
	bool found = false;
	for (const Json& tool : AgentToolsMcpList(false))
		found = (found || tool["name"] == "code_grep");
	EXPECT_TRUE(found);
	const AgentToolSpec* spec = AgentToolFind("code.grep");
	ASSERT_NE(spec, nullptr);
	EXPECT_EQ(spec->cls, AgentToolClass::Read);
	EXPECT_TRUE(spec->review);
	AgentToolSession stub(SandboxFor("/tmp/none", true), AgentStubToolBackend());
	EXPECT_NE(stub.Call("code.grep", { { "pattern", "Home" } }).result.content.find("src/Axis.cpp:12"), std::string::npos);
}

// ---- the flow node --------------------------------------------------------------------------------------------------------

namespace
{
	class GrepNodeTest : public CodeSearchTest
	{
	protected:
		void SetUp() override
		{
			CodeSearchTest::SetUp();
			RegisterCodeSearchNode(registry);
			RegisterCodeSearchSpec(specs);
			services.root = root;
			context.services = &services;
		}

		std::unique_ptr<FlowNode> Make(const std::map<std::string, std::string>& settings = {})
		{
			std::unique_ptr<FlowNode> node = registry.Create("NodeGrep");
			EXPECT_NE(node, nullptr);
			for (const auto& [key, value] : settings)
			{
				NodeProperty* property = node->Property(key);
				EXPECT_NE(property, nullptr) << key;
				if (property != nullptr)
					property->value = value;
			}
			return node;
		}

		FlowRegistry registry;
		NodeSpecRegistry specs;
		AgentServices services;
		FlowContext context;
	};
}

TEST_F(GrepNodeTest, TheSpecIsThereWithTypedPortsThatBindToSettings)
{
	const NodeSpec* spec = specs.Find("NodeGrep");
	ASSERT_NE(spec, nullptr);
	EXPECT_EQ(spec->category, "Code");
	EXPECT_EQ(spec->id, "code.grep");
	EXPECT_EQ(spec->title, "Code search");
	EXPECT_FALSE(spec->summary.empty());
	EXPECT_FALSE(spec->docs.empty());
	const std::unique_ptr<FlowNode> node = Make();
	for (const DataPortSpec& port : spec->inputs)
		EXPECT_NE(node->Property(port.settingKey), nullptr) << port.name;
	for (const DataPortSpec& port : spec->outputs)
		EXPECT_NE(node->Property(port.settingKey), nullptr) << port.name;
	const auto& entries = registry.Types();
	EXPECT_TRUE(std::any_of(entries.begin(), entries.end(), [](const NodeTypeEntry& entry) { return (entry.type == "NodeGrep" && entry.path == "Code/Grep"); }));
	// The built-in table (palette and quick add read it) has it too.
	NodeSpecRegistry builtIn;
	RegisterBuiltInNodeSpecs(builtIn);
	EXPECT_NE(builtIn.Find("NodeGrep"), nullptr);
	FlowRegistry builtInNodes;
	RegisterAgentNodes(builtInNodes);
	EXPECT_NE(builtInNodes.Create("NodeGrep"), nullptr);
}

TEST_F(GrepNodeTest, RunsOnATempRepositoryAndWritesTypedOutputs)
{
	Write("src/a.cpp", "void Run()\n{\n\tLog(\"disk full\");\n}\n");
	Write("src/b.txt", "Disk Full again\n");
	Write("other/c.cpp", "disk full\n");
	const std::unique_ptr<FlowNode> node = Make({ { "pattern", "disk full" }, { "context", "0" } });
	NodeResult result = node->Execute(context);
	ASSERT_EQ(result.state, NodeState::Done) << result.message;
	EXPECT_EQ(result.message, "3 hits in 3 files");
	EXPECT_EQ(context.values["grepCount"], "3");
	EXPECT_NE(context.values["grepHits"].find("src/a.cpp:3: \tLog(\"disk full\");"), std::string::npos);
	const Json hits = Json::parse(context.values["grepHitsJson"]);
	ASSERT_TRUE(hits.is_array());
	ASSERT_EQ(hits.size(), 3u);
	EXPECT_EQ(hits[0]["path"], "other/c.cpp");   // exact case and a whole word first
	EXPECT_EQ(hits[1]["path"], "src/a.cpp");
	EXPECT_EQ(hits[1]["line"], 3);
	EXPECT_TRUE(hits[1].contains("symbol"));
	EXPECT_NE(context.values["grepSummary"].find("other/c.cpp:1: disk full"), std::string::npos);

	// Options and scope.
	const std::unique_ptr<FlowNode> narrowed = Make({ { "pattern", "disk full" }, { "case", "true" }, { "scope", "src" }, { "include", "*.cpp" }, { "into", "mine" } });
	result = narrowed->Execute(context);
	ASSERT_EQ(result.state, NodeState::Done) << result.message;
	EXPECT_EQ(context.values["mine"], "src/a.cpp:3: \tLog(\"disk full\");");
	EXPECT_EQ(Make({ { "pattern", "x" }, { "scope", "../elsewhere" } })->Execute(context).state, NodeState::Error);
	EXPECT_EQ(Make({ { "pattern", "nothing at all" } })->Execute(context).message, "Nothing found");
	EXPECT_EQ(Make({ { "pattern", "(a+)+b" }, { "regex", "true" } })->Execute(context).state, NodeState::Error);
}

TEST_F(GrepNodeTest, AWiredTextWinsAndTheTypedOutputsFeedTheNextNode)
{
	Write("a.txt", "needle\n");
	const std::unique_ptr<FlowNode> node = Make({ { "pattern", "ignored" }, { "from", "question" } });
	context.values["question"] = "needle";
	ASSERT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["grepCount"], "1");

	// A wire needs compatible types: hits go to a List or Text input, the JSON to a Text input, the count to a Number.
	const NodeSpec* spec = specs.Find("NodeGrep");
	ASSERT_NE(spec, nullptr);
	const auto outputType = [spec](const char* name)
	{
		for (const DataPortSpec& port : spec->outputs)
			if (port.name == name)
				return port.type;
		return PortType::Any;
	};
	EXPECT_TRUE(PortsCompatible(outputType("hits"), PortType::List));
	EXPECT_TRUE(PortsCompatible(outputType("hits"), PortType::Text));
	EXPECT_TRUE(PortsCompatible(outputType("hitsJson"), PortType::Text));
	EXPECT_TRUE(PortsCompatible(outputType("summary"), PortType::Text));
	EXPECT_TRUE(PortsCompatible(outputType("count"), PortType::Number));
	EXPECT_FALSE(PortsCompatible(outputType("count"), PortType::Files));
	for (const DataPortSpec& port : spec->inputs)
		EXPECT_TRUE(PortsCompatible(PortType::Text, port.type)) << port.name;

	// The next node reads the context key the wire bound: here Code/Grep itself reads the first hit's text.
	std::unique_ptr<FlowNode> next = Make({ { "from", "grepHits" }, { "into", "second" }, { "jsonTo", "secondJson" }, { "summaryTo", "secondSummary" }, { "countTo", "secondCount" } });
	context.values["grepHits"] = "needle";
	ASSERT_EQ(next->Execute(context).state, NodeState::Done);
	EXPECT_EQ(context.values["secondCount"], "1");
}

TEST_F(GrepNodeTest, CancelEndsTheNodeAndAMissingFolderIsSaid)
{
	for (int file = 0; file < 300; ++file)
		Write("f" + std::to_string(file) + ".txt", std::string(20000, 'a') + "\n");
	std::atomic<bool> cancel{ true };
	context.cancel = &cancel;
	const auto started = std::chrono::steady_clock::now();
	const NodeResult result = Make({ { "pattern", "a+b" }, { "regex", "true" } })->Execute(context);
	EXPECT_EQ(result.state, NodeState::Error);
	EXPECT_EQ(result.message, "Cancelled");
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(100));
	context.cancel = nullptr;
	context.services = nullptr;
	EXPECT_NE(Make({ { "pattern", "x" } })->Execute(context).message.find("needs a repository folder"), std::string::npos);
	EXPECT_EQ(Make()->Problems().size(), 1u);
	FlowContext dry;
	dry.dryRun = true;
	const std::optional<NodeResult> simulated = Make({ { "pattern", "x" } })->Simulate(dry);
	ASSERT_TRUE(simulated.has_value());
	EXPECT_EQ(simulated->state, NodeState::Done);
	EXPECT_EQ(dry.values["grepCount"], "1");
}
