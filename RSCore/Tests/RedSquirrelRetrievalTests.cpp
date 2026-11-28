#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>

#include "RSCore.h"
#include "RedSquirrelContextSeed.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReport.h"
#include "RedSquirrelSlicer.h"
#include "RedSquirrelTokens.h"

using namespace redsquirrel;

namespace
{
	class RetrievalTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "motion");
			Write("motion/Axis.h", "class Axis {\npublic:\n    virtual void Home();\n    void Move(int target);\n};\n"
				"class LinearAxis : public Axis {\npublic:\n    void Home() override;\n};\n");
			Write("motion/Axis.cpp", "#include \"Axis.h\"\n\n// Homing drives to the reference switch.\nvoid Axis::Home()\n{\n    Move(0);\n}\n\n"
				"void Axis::Move(int target)\n{\n}\n\nvoid LinearAxis::Home()\n{\n    Axis::Home();\n}\n");
			Write("app/Machine.cpp", "#include \"motion/Axis.h\"\nvoid StartMachine(LinearAxis& axis)\n{\n    axis.Home();\n}\n");
			Write("README.md", "# Demo\n\n## Homing\nEvery axis homes on its reference switch before moving.\n");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore::Instance().Start(settings);
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			RSCore& core = RSCore::Instance();
			IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::filesystem::create_directories((folder / "repo" / relPath).parent_path());
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		CodeSearch Search() { return CodeSearch(RSCore::Instance().GetDatabase(), RSCore::Instance().Files(), RSCore::Instance().Symbols()); }
		GraphQueries Graph() { return GraphQueries(RSCore::Instance().GetDatabase(), 0.4); }

		std::filesystem::path folder;
		RepositoryRecord repository;
	};
}

TEST(RedSquirrelTokens, EstimatesGrowWithTheText)
{
	EXPECT_EQ(EstimateTokens(""), 0);
	EXPECT_EQ(EstimateTokens("Home"), 1);
	EXPECT_EQ(EstimateTokens("void Axis::Home();"), 8);   // void, Axis, :, :, Home, (, ), ;
	EXPECT_LT(EstimateTokens("int a;"), EstimateTokens("int a;\nint b;"));
}

TEST_F(RetrievalTest, TheNamedSymbolComesFirst)
{
	const std::vector<SymbolHit> hits = Search().Symbols(repository.id, "Where does the Axis Home?");
	ASSERT_FALSE(hits.empty());
	EXPECT_EQ(hits[0].symbol.qualifiedName, "Axis::Home");
	EXPECT_EQ(hits[0].relPath, "motion/Axis.cpp");   // the definition beats the declaration
	EXPECT_GE(hits[0].score, 50.0);
	EXPECT_TRUE(Search().Symbols(repository.id, "a b").empty());   // words too short to search
	const std::vector<DocumentHit> documents = Search().Documents(repository.id, "homing reference switch");
	ASSERT_EQ(documents.size(), 1u);
	EXPECT_EQ(documents[0].heading, "Demo > Homing");
}

TEST_F(RetrievalTest, BestSymbolIsTheFirstHit)
{
	const SymbolHit best = Search().BestSymbol(repository.id, "Where does the Axis Home?");
	EXPECT_EQ(best.symbol.qualifiedName, "Axis::Home");
	EXPECT_EQ(best.relPath, "motion/Axis.cpp");
}

TEST_F(RetrievalTest, GrepReturnsSnippetsAndStaysInsideTheRepository)
{
	std::ofstream(folder / "outside.cpp") << "Move(0);\n";
	GrepRequest request;
	request.pattern = "Move\\(";
	request.contextLines = 1;
	GrepResult result = Search().Grep(repository.id, folder / "repo", request);
	ASSERT_EQ(result.matches.size(), 3u);   // the call, the definition and the declaration
	EXPECT_EQ(result.matches[0].relPath, "motion/Axis.cpp");
	EXPECT_EQ(result.matches[0].snippet, "      5 | {\n>     6 |     Move(0);\n      7 | }");
	request.pattern = "Move(";          // not a valid expression: searched as text
	request.paths = { "../outside.cpp", "motion/Axis.cpp" };
	result = Search().Grep(repository.id, folder / "repo", request);
	ASSERT_EQ(result.matches.size(), 2u);   // the call and the definition line, both in Axis.cpp
	EXPECT_EQ(result.filesSearched, 1);

	request.maxPerFile = 1;                 // one line per file: the busy file no longer hides the others
	result = Search().Grep(repository.id, folder / "repo", request);
	ASSERT_EQ(result.matches.size(), 1u);
	EXPECT_TRUE(result.truncated);
}

TEST_F(RetrievalTest, GrepRefusesPatternsThatAreTooLongOrCanTakeExponentialTimeAndSaysWhy)
{
	Write("motion/Long.cpp", std::string(60, 'a') + "!\n");
	GrepRequest request;
	request.paths = { "motion/Long.cpp" };
	request.pattern = "(a+)+$";   // a repeated group that repeats inside: it never comes back on that line
	GrepResult result = Search().Grep(repository.id, folder / "repo", request);
	EXPECT_TRUE(result.refused);
	EXPECT_TRUE(result.matches.empty());
	EXPECT_EQ(result.filesSearched, 0);
	EXPECT_NE(result.patternNote.find("Not searched"), std::string::npos);
	EXPECT_NE(result.patternNote.find("exponential"), std::string::npos);
	request.pattern = std::string(600, 'a');
	result = Search().Grep(repository.id, folder / "repo", request);
	EXPECT_TRUE(result.refused);
	EXPECT_NE(result.patternNote.find("too long"), std::string::npos);
	request.pattern = "(a)\\1";   // a back reference
	EXPECT_TRUE(Search().Grep(repository.id, folder / "repo", request).refused);
	request.pattern = "a{3}!";    // an ordinary pattern still runs
	result = Search().Grep(repository.id, folder / "repo", request);
	EXPECT_FALSE(result.refused);
	EXPECT_EQ(result.matches.size(), 1u);
}

TEST_F(RetrievalTest, GrepTestsTheStartOfAVeryLongLineAndShowsItCut)
{
	Write("motion/Wide.cpp", "needle at the start " + std::string(100000, 'x') + " needle at the end\nsecond needle line\n");
	GrepRequest request;
	request.paths = { "motion/Wide.cpp" };
	request.pattern = "needle at the end";
	request.contextLines = 0;
	GrepResult result = Search().Grep(repository.id, folder / "repo", request);
	EXPECT_TRUE(result.matches.empty()) << "only the first 1500 bytes of a line are tested";
	request.pattern = "needle";
	result = Search().Grep(repository.id, folder / "repo", request);
	ASSERT_EQ(result.matches.size(), 2u);
	EXPECT_LT(result.matches[0].snippet.size(), 500u);
	EXPECT_NE(result.matches[0].snippet.find("needle at the start"), std::string::npos);
	EXPECT_EQ(result.matches[0].snippet.substr(result.matches[0].snippet.size() - 4), " ...");
}

TEST_F(RetrievalTest, GrepStopsInsideAFileWhenItsTimeIsUp)
{
	std::string text;
	for (int line = 0; line < 5000; ++line)
		text += std::string(100, 'a') + "\n";   // [a-z]+[0-9]+@ is quadratic on such a line: the whole file takes minutes
	Write("motion/Big.cpp", text);
	GrepRequest request;
	request.paths = { "motion/Big.cpp" };
	request.pattern = "[a-z]+[0-9]+@";
	request.timeLimitSeconds = 0.05;
	const auto started = std::chrono::steady_clock::now();
	const GrepResult result = Search().Grep(repository.id, folder / "repo", request);
	EXPECT_TRUE(result.truncated);
	EXPECT_EQ(result.filesSearched, 1);
	EXPECT_LT(std::chrono::steady_clock::now() - started, std::chrono::seconds(5)) << "the whole file at this speed takes minutes";
}

TEST_F(RetrievalTest, GraphQueriesAnswerWhoCallsWhatAndWhatBreaks)
{
	GraphQueries graph = Graph();
	const std::vector<GraphRow> callers = graph.CallersOf(repository.id, "Axis::Home");
	ASSERT_EQ(callers.size(), 1u);
	EXPECT_EQ(callers[0].name, "LinearAxis::Home");
	const std::vector<GraphRow> upwards = graph.CallHierarchy(repository.id, "Axis::Move", true);
	ASSERT_EQ(upwards.size(), 3u);   // Axis::Home directly, LinearAxis::Home through it, StartMachine through that
	EXPECT_EQ(upwards[1].distance, 2);
	EXPECT_EQ(upwards[2].name, "StartMachine");
	EXPECT_EQ(graph.ClassDescendants(repository.id, "Axis").front().name, "LinearAxis");
	EXPECT_EQ(graph.ClassMethods(repository.id, "Axis").size(), 4u);   // declarations and definitions
	const FileImpact impact = graph.ImpactOfFile(repository.id, "motion/Axis.h");
	EXPECT_NE(std::find(impact.dependentFiles.begin(), impact.dependentFiles.end(), "app/Machine.cpp"), impact.dependentFiles.end());
	EXPECT_FALSE(graph.FactsAround(repository.id, { "Axis::Home" }, 10).empty());
}

TEST_F(RetrievalTest, FilesAreFoundByStemAndTestFilesAreListedWhateverTheSizeOfTheRepository)
{
	Connection& connection = RSCore::Instance().GetDatabase().ForThisThread();
	{
		// 6000 files that sort first, 5100 of them tests; the files looked for sort last.
		Transaction transaction(connection);
		Statement insert = connection.Prepare("INSERT INTO files(id, repo_id, rel_path, language, size_bytes, sha256, mtime_ns) VALUES (?1, ?2, ?3, 'cpp', 0, '', 0)");
		int number = 0;
		const auto add = [&](const std::string& relPath)
		{
			insert.Reset();
			insert.Bind(1, "pad-" + std::to_string(number++)).Bind(2, repository.id).Bind(3, relPath);
			insert.Step();
		};
		for (int pad = 0; pad < 900; ++pad)
			add("pad/file_" + std::to_string(pad) + ".cpp");
		for (int pad = 0; pad < 5100; ++pad)
			add("pad/test_" + std::to_string(pad) + ".cpp");
		for (const char* late : { "zzz/Late.h", "zzz/Late.cpp", "zzz/Late.test.cpp", "zzz/XLate.cpp", "zzz/Late_Test.cpp" })
			add(late);
		transaction.Commit();
	}
	GraphQueries graph = Graph();
	EXPECT_EQ(graph.FilesWithStem(repository.id, "Late"), (std::vector<std::string>{ "zzz/Late.cpp", "zzz/Late.h" }));   // exact stem only, in path order
	EXPECT_EQ(graph.FilesWithStem(repository.id, "Axis"), (std::vector<std::string>{ "motion/Axis.cpp", "motion/Axis.h" }));
	EXPECT_TRUE(graph.FilesWithStem(repository.id, "Missing").empty());
	EXPECT_TRUE(graph.FilesWithStem(repository.id, "").empty());
	EXPECT_TRUE(graph.FilesWithStem(repository.id, "100%_").empty()) << "% and _ are text here, not wildcards";
	const std::vector<std::string> tests = graph.TestFiles(repository.id);
	EXPECT_EQ(tests.size(), 5102u);   // more than the old 5000-path list; "zzz/Late.test.cpp" and "zzz/Late_Test.cpp" are tests too
	EXPECT_NE(std::find(tests.begin(), tests.end(), "zzz/Late_Test.cpp"), tests.end());
	EXPECT_TRUE(std::is_sorted(tests.begin(), tests.end()));
}

TEST_F(RetrievalTest, ExcerptsStopAtTheNextSymbol)
{
	const auto symbols = RSCore::Instance().Symbols().ForFile(FileId(repository.id, "motion/Axis.cpp"));
	CodeSlicer slicer(folder / "repo", 4);
	const auto home = std::find_if(symbols.begin(), symbols.end(), [](const SymbolRecord& symbol) { return symbol.qualifiedName == "Axis::Home"; });
	const std::optional<CodeChunk> chunk = slicer.Range(home->fileId, "motion/Axis.cpp", home->startLine, home->endLine,
		ChunkSource::Exact, 1.0, home->qualifiedName, symbols);
	ASSERT_TRUE(chunk.has_value());
	EXPECT_EQ(chunk->startLine, 1);   // includes the comment above
	EXPECT_EQ(chunk->endLine, 8);     // but not Axis::Move from line 9
	EXPECT_FALSE(slicer.Range("x", "../outside.cpp", 1, 1, ChunkSource::Lexical, 0, "", {}).has_value());
}

TEST_F(RetrievalTest, TheBudgetKeepsTheNamedSymbolsAndSaysWhatWasDropped)
{
	RSCore& core = RSCore::Instance();
	RetrievalSettings tight = core.Settings().retrieval;
	tight.contextTokenBudget = 40;
	RetrievalInput input;
	input.repositoryId = repository.id;
	input.root = folder / "repo";
	input.symbolHits = Search().Symbols(repository.id, "Axis Home");
	input.graphSymbols = core.Symbols().ByQualifiedName(repository.id, "StartMachine");
	ContextBuilder builder(core.Files(), core.Symbols(), tight);
	const ContextBundle bundle = builder.Build(input);
	ASSERT_FALSE(bundle.chunks.empty());
	EXPECT_EQ(bundle.chunks[0].symbolName, "Axis::Home");
	EXPECT_LE(bundle.tokens, 40);
	EXPECT_GT(bundle.droppedChunks, 0);
	EXPECT_NE(RenderContext(bundle).find("did not fit the context budget"), std::string::npos);
}

TEST_F(RetrievalTest, TheSeedHasOverviewWorkingSetAndExcerpts)
{
	RSCore& core = RSCore::Instance();
	CodeSearch search = Search();
	GraphQueries graph = Graph();
	const Atlas atlas = BuildAtlas(core.GetDatabase().ForThisThread(), repository.id);
	const ContextSeed seed = BuildContextSeed({ search, graph, core.Files(), core.Symbols(), core.Settings().retrieval, &atlas },
		{ repository.id, folder / "repo", "How is the axis homed?", {}, { "app/Machine.cpp" } });
	EXPECT_EQ(seed.text.rfind("## Starting context", 0), 0u);
	EXPECT_NE(seed.text.find("Repository overview (largest modules): motion (2 files)"), std::string::npos);
	EXPECT_NE(seed.text.find("Files this conversation already used: app/Machine.cpp"), std::string::npos);
	EXPECT_NE(seed.text.find("### motion/Axis.cpp"), std::string::npos);
	EXPECT_FALSE(seed.files.empty());
	EXPECT_LE(seed.tokens, core.Settings().retrieval.seedTokenBudget + 200);   // the budget plus the fixed lines
}

TEST_F(RetrievalTest, ExplainViewsShowCallsImpactAndModulesWithTheirPlaces)
{
	GraphQueries graph = Graph();
	const ExplainView flow = CallFlow(graph, repository.id, "StartMachine");
	ASSERT_EQ(flow.error, "");
	ASSERT_FALSE(flow.nodes.empty());
	EXPECT_TRUE(flow.nodes[0].focus);
	EXPECT_EQ(flow.nodes[0].relPath, "app/Machine.cpp");
	const auto has = [](const ExplainView& view, const std::string& id) {
		return std::any_of(view.nodes.begin(), view.nodes.end(), [&](const ExplainNode& node) { return node.id == id; });
	};
	EXPECT_TRUE(has(flow, "Axis::Move"));   // StartMachine -> Home -> ... -> Move
	EXPECT_NE(flow.summary.find("StartMachine reaches"), std::string::npos);

	const ExplainView impact = Impact(graph, repository.id, "Axis::Move");
	ASSERT_EQ(impact.error, "");
	EXPECT_TRUE(has(impact, "Axis::Home"));
	EXPECT_TRUE(has(impact, "StartMachine"));
	for (const ExplainEdge& edge : impact.edges)
		EXPECT_EQ(edge.relation, "CALLS");
	const std::string text = ExplainToText(impact);
	EXPECT_NE(text.find("Axis::Move (motion/Axis.cpp:"), std::string::npos);
	std::size_t placed = 0;
	for (std::size_t at = text.find("Axis::Move ("); at != std::string::npos; at = text.find("Axis::Move (", at + 1))
		++placed;
	EXPECT_EQ(placed, 1u);   // the location is written once, not on every edge

	ExplainLimits tight;
	tight.maxNodes = 2;
	EXPECT_EQ(Impact(graph, repository.id, "Axis::Move", tight).nodes.size(), 2u);
	EXPECT_FALSE(Impact(graph, repository.id, "Axis::Move", tight).notes.empty());
	EXPECT_NE(CallFlow(graph, repository.id, "NoSuchFunction").error, "");

	const ExplainView modules = ModuleMap(BuildAtlas(RSCore::Instance().GetDatabase().ForThisThread(), repository.id));
	EXPECT_TRUE(has(modules, "motion"));
	EXPECT_TRUE(std::any_of(modules.edges.begin(), modules.edges.end(),
		[](const ExplainEdge& edge) { return edge.from == "app" && edge.to == "motion" && edge.relation == "INCLUDES"; }));
	EXPECT_EQ(ExplainToJson(modules)["kind"], "module_map");

	const ExplainView tree = ClassTree(graph, repository.id, "Axis");
	ASSERT_EQ(tree.error, "");
	EXPECT_TRUE(has(tree, "LinearAxis"));
	EXPECT_EQ(tree.summary, "Axis has 0 base classes and 1 derived class.");
	EXPECT_NE(ClassTree(graph, repository.id, "Axis::Home").error, "");   // a function is not a class
	EXPECT_EQ(IncludeCycles(RSCore::Instance().GetDatabase().ForThisThread(), repository.id).summary, "No include cycles.");
	EXPECT_TRUE(has(FileDependents(graph, repository.id, "motion/Axis.h"), "app/Machine.cpp"));

	ExplainView unsafe = flow;
	unsafe.nodes[0].label = "a<script>\"x\"";
	const std::string mermaid = ExplainToMermaid(unsafe);
	EXPECT_EQ(mermaid.rfind("flowchart LR\n", 0), 0u);
	EXPECT_EQ(mermaid.find("<script>"), std::string::npos);   // repository text is escaped
	EXPECT_NE(mermaid.find("#lt;script#gt;"), std::string::npos);
}

TEST_F(RetrievalTest, ClassTreesIncludeCyclesFileDependentsAndMermaidComeFromTheIndex)
{
	Write("motion/A.h", "#include \"B.h\"\n");
	Write("motion/B.h", "#include \"A.h\"\n");
	RSCore& core = RSCore::Instance();
	IndexPipeline(core.IndexingStores(), core.Settings().index).Run(repository, {}, nullptr);
	GraphQueries graph = Graph();

	const ExplainView tree = ClassTree(graph, repository.id, "Axis");
	ASSERT_EQ(tree.error, "");
	ASSERT_EQ(tree.edges.size(), 1u);
	EXPECT_EQ(tree.edges[0].from, "LinearAxis");
	EXPECT_EQ(tree.edges[0].to, "Axis");
	EXPECT_NE(ClassTree(graph, repository.id, "Axis::Move").error, "");   // a function is not a class

	const ExplainView cycles = IncludeCycles(core.GetDatabase().ForThisThread(), repository.id);
	EXPECT_EQ(cycles.summary, "1 include cycle with 2 files.");
	EXPECT_EQ(cycles.edges.size(), 2u);

	const ExplainView dependents = FileDependents(graph, repository.id, "motion/Axis.h");
	EXPECT_NE(dependents.summary.find("files include motion/Axis.h"), std::string::npos);

	ExplainView hostile = CallFlow(graph, repository.id, "StartMachine");
	hostile.nodes[0].label = "<script>\"x\"</script>";
	const std::string mermaid = ExplainToMermaid(hostile);
	EXPECT_EQ(mermaid.rfind("flowchart LR\n", 0), 0u);
	EXPECT_EQ(mermaid.find("<script>"), std::string::npos);   // repository text is escaped
	EXPECT_NE(mermaid.find("#lt;script#gt;#quot;x#quot;"), std::string::npos);
	EXPECT_NE(mermaid.find(":::focus"), std::string::npos);
}

TEST_F(RetrievalTest, AReportCarriesItsPicturesAndItsDataInOneFile)
{
	EXPECT_EQ(Base64("Man"), "TWFu");
	EXPECT_EQ(Base64("Ma"), "TWE=");
	EXPECT_EQ(Base64("M"), "TQ==");

	GraphQueries graph = Graph();
	Report report{ "Start \"sequence\"", "demo", "karthik", "2026-11-08T10:00:00Z", {} };
	report.sections.push_back({ "Findings", "StartMachine homes every axis.", false, {} });
	ExplainView flow = CallFlow(graph, repository.id, "StartMachine");
	report.sections.push_back({ flow.title, {}, true, flow });
	const std::string markdown = ReportToMarkdown(report);

	EXPECT_EQ(markdown.rfind("---\ntitle: \"Start \\\"sequence\\\"\"\n", 0), 0u);
	EXPECT_NE(markdown.find("\n## Findings\n\nStartMachine homes every axis.\n"), std::string::npos);
	EXPECT_NE(markdown.find("](data:image/svg+xml;base64,"), std::string::npos);   // embedded, no file next to it
	const Json data = ReportDataFromMarkdown(markdown);
	ASSERT_TRUE(data.is_object());
	EXPECT_EQ(data["sections"].size(), 2u);
	EXPECT_EQ(ExplainFromJson(data["sections"][1]["view"]).nodes.size(), flow.nodes.size());
	EXPECT_TRUE(ReportDataFromMarkdown("no data").is_null());
}
