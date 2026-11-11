#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelCliFlows.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowXml.h"

using namespace redsquirrel;

namespace
{
	const FlowRegistry& Nodes()
	{
		static const FlowRegistry registry = []
		{
			FlowRegistry made;
			RegisterAgentNodes(made);
			return made;
		}();
		return registry;
	}

	std::string RoundTrip(const std::string& line)
	{
		const DslImport imported = FlowFromDsl(Nodes(), line);
		EXPECT_NE(imported.flow, nullptr) << line;
		if (!imported.flow)
			return {};
		const LoadedFlow loaded = FlowFromXml(Nodes(), FlowToXml(*imported.flow));   // through the file as well
		EXPECT_TRUE(loaded.warnings.empty()) << loaded.warnings.front();
		std::string error;
		const std::string back = FlowToDsl(*loaded.flow, error);
		EXPECT_EQ(error, "") << line;
		return back;
	}

	int CountType(const FlowGraph& flow, const std::string& type)
	{
		return static_cast<int>(std::count_if(flow.Nodes().begin(), flow.Nodes().end(), [&](const auto& node) { return node->Type() == type; }));
	}

	std::filesystem::path Folder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("rs_flowdsl_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	const char* kExample = "git.diff>ts.parse>ts.query:perf_rules|ts.query:naming>llm.prompt:review_perf>ado.pr_comment";
}

TEST(FlowDsl, ReadsAndWritesTheOneLineForm)
{
	std::string error;
	const DslSequence sequence = ParseFlowDsl(" git.diff > ts.parse>ts.query:perf | ts.query:\"a b\" >(x>y)|z ", error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(sequence.size(), 4u);
	EXPECT_EQ(sequence[2].branches.size(), 2u);
	EXPECT_EQ(sequence[2].branches[1].param, "a b");
	EXPECT_EQ(FlowDslText(sequence), "git.diff>ts.parse>ts.query:perf|ts.query:\"a b\">(x>y)|z");
	EXPECT_EQ(FlowDslText(ParseFlowDsl("each.file(a>b|c)>d", error)), "each.file(a>b|c)>d");

	for (const char* broken : { "a>>b", "a>(b", "a:\"open", "a|", ">a", "a)b", "" })
	{
		error.clear();
		EXPECT_TRUE(ParseFlowDsl(broken, error).empty()) << broken;
		EXPECT_NE(error, "") << broken;
	}
}

TEST(FlowDsl, EveryCatalogStepMakesARealNodeWithItsSettings)
{
	for (const CatalogStep& step : DefaultFlowCatalog().Steps())
	{
		const std::unique_ptr<FlowNode> node = Nodes().Create(step.nodeType);
		if (node == nullptr && (step.nodeType == "NodeRunSuite" || step.nodeType == "NodeProbe"))
			continue;   // a build without the test bench
		ASSERT_NE(node, nullptr) << step.name << " -> " << step.nodeType;
		for (const auto& [key, value] : step.settings)
			EXPECT_NE(node->Property(key), nullptr) << step.name << "." << key;
		EXPECT_FALSE(step.summary.empty()) << step.name;
		EXPECT_EQ(step.needsModel, node->NeedsModel()) << step.name;
		EXPECT_EQ(step.posts, node->Posts()) << step.name;
	}
	EXPECT_NE(DefaultFlowCatalog().Table().find("| `git.diff` |"), std::string::npos);
}

TEST(FlowDsl, TheExampleBecomesAFlowWithBranchesAndIsFlaggedForItsPost)
{
	const DslImport imported = FlowFromDsl(Nodes(), kExample);
	ASSERT_NE(imported.flow, nullptr);
	EXPECT_TRUE(imported.problems.empty()) << imported.problems.front();
	const FlowGraph& flow = *imported.flow;
	EXPECT_EQ(CountType(flow, "NodeParallel"), 1);
	EXPECT_EQ(CountType(flow, "NodeJoin"), 1);
	EXPECT_EQ(CountType(flow, "NodeCommand"), 4);
	EXPECT_EQ(CountType(flow, "NodePrompt"), 1);
	EXPECT_EQ(CountType(flow, "NodePostComment"), 1);
	EXPECT_TRUE(flow.Problems().empty()) << flow.Problems().front();
	for (const auto& node : flow.Nodes())
	{
		if (node->Type() == "NodeJoin")
		{
			EXPECT_EQ(node->Text("merge"), "findings\nfindings_2") << "both branches' findings are merged";
		}
		else if (node->Type() == "NodePrompt")
		{
			EXPECT_EQ(node->Text("prompt"), "{{joined}}");
			EXPECT_EQ(node->dslStep, "llm.prompt:review_perf");
		}
	}

	const LintReport lint = LintFlow(flow);
	ASSERT_FALSE(lint.Clean());
	EXPECT_NE(lint.Text().find("posts with no Approval before it"), std::string::npos) << lint.Text();
	EXPECT_EQ(lint.needsModel.size(), 1u);

	DslImport approved = FlowFromDsl(Nodes(), std::string(kExample).replace(std::string(kExample).find(">ado."), 1, ">human.approve>"));
	approved.flow->name = "Example";
	const LintReport clean = LintFlow(*approved.flow);
	EXPECT_TRUE(clean.Clean()) << clean.Text();
	EXPECT_TRUE(clean.dryRunClean) << clean.dryRunMessage;
	EXPECT_FALSE(clean.offline);
}

TEST(FlowDsl, LinesRoundTripThroughTheFlowAndItsFile)
{
	for (const std::string& line : { std::string(kExample), std::string("pr.context:full>human.show:Packet"),
		std::string("git.diff>each.file(test.static.file:size>collect)>human.show:\"Per file\""),
		std::string("pr.context>(llm.prompt:a>human.approve)|human.show:Raw>ado.reply"),
		std::string("value:x>each.line(repeat:2(collect))>human.show"), std::string("frobnicate:7>human.show") })
		EXPECT_EQ(RoundTrip(line), FlowDslText([&] { std::string error; return ParseFlowDsl(line, error); }())) << line;
}

TEST(FlowDsl, AnUnknownStepIsKeptAsAPlaceholderAndFlagged)
{
	const DslImport imported = FlowFromDsl(Nodes(), "git.diff>jira.ticket:ABC-1>human.show");
	ASSERT_NE(imported.flow, nullptr);
	ASSERT_EQ(imported.problems.size(), 1u);
	EXPECT_NE(imported.problems.front().find("jira.ticket"), std::string::npos);
	EXPECT_EQ(CountType(*imported.flow, "NodePlaceholder"), 1);
	const std::vector<std::string> problems = imported.flow->Problems();
	EXPECT_TRUE(std::any_of(problems.begin(), problems.end(), [](const std::string& problem) { return problem.find("unknown step \"jira.ticket\"") != std::string::npos; }));
	std::string error;
	EXPECT_EQ(FlowToDsl(*imported.flow, error), "git.diff>jira.ticket:ABC-1>human.show") << "never silently dropped";
	EXPECT_FALSE(LintFlow(*imported.flow).Clean());
}

TEST(FlowDsl, KindsThatDoNotFitAreProblems)
{
	const DslImport imported = FlowFromDsl(Nodes(), "git.status>each.finding(collect)>human.show");
	ASSERT_NE(imported.flow, nullptr);
	ASSERT_FALSE(imported.problems.empty());
	EXPECT_NE(imported.problems.front().find("reads findings"), std::string::npos) << imported.problems.front();
	imported.flow->name = "Mismatch";
	EXPECT_NE(LintFlow(*imported.flow).Text().find("reads findings, but status.data is text"), std::string::npos) << LintFlow(*imported.flow).Text();

	const DslImport fits = FlowFromDsl(Nodes(), "test.static:size>each.finding(code.read:\"{{finding.symbol}}\">collect)>human.show:Hotspots");
	ASSERT_NE(fits.flow, nullptr);
	EXPECT_TRUE(fits.problems.empty()) << fits.problems.front();
	fits.flow->name = "Fits";
	const LintReport lint = LintFlow(*fits.flow);
	EXPECT_TRUE(lint.Clean()) << lint.Text();
	EXPECT_TRUE(lint.offline);
}

TEST(FlowDsl, RawNodeTypesTakeKeyValueSettings)
{
	const DslImport imported = FlowFromDsl(Nodes(), "Value:output=greeting;text=hello>Show:title=Hi;text={{greeting}}");
	ASSERT_NE(imported.flow, nullptr);
	EXPECT_TRUE(imported.problems.empty()) << imported.problems.front();
	imported.flow->name = "Raw";
	EXPECT_TRUE(LintFlow(*imported.flow).Clean()) << LintFlow(*imported.flow).Text();
	EXPECT_FALSE(FlowFromDsl(Nodes(), "Value:colour=red").problems.empty()) << "a setting it does not have";
}

TEST(FlowDsl, LintFindsValuesNobodyWrote)
{
	const DslImport imported = FlowFromDsl(Nodes(), "human.show:\"{{nothing}}\"");
	ASSERT_NE(imported.flow, nullptr);
	imported.flow->name = "Reads nothing";
	imported.flow->Find(3)->Property("text")->value = "{{missing}}";
	EXPECT_NE(LintFlow(*imported.flow).Text().find("reads \"missing\", which no step before it writes"), std::string::npos);
}

TEST(FlowDsl, ImportsJsonTextAndXmlFilesAndTheCliLintsThem)
{
	const std::filesystem::path folder = Folder("import");
	std::ofstream(folder / "two.json") << R"({ "flows": [
		{ "id": "show-diff", "name": "Show the diff", "section": "PR", "tags": [ "pr", "offline" ], "purpose": "Shows the change", "dsl": "git.diff>human.show:Diff" },
		{ "id": "ask-model", "name": "Ask", "dsl": "code.read>llm.prompt>human.show" } ] })";
	std::ofstream(folder / "one.txt") << "# name: Status\n# section: Git\n# tags: git, offline\ngit.status>\nhuman.show:Status\n";
	std::string error;
	std::vector<ImportedFlow> json = ImportFlowFile(Nodes(), folder / "two.json", error);
	ASSERT_EQ(json.size(), 2u);
	EXPECT_EQ(json[0].flow->name, "Show the diff");
	EXPECT_EQ(json[0].flow->tags, (std::vector<std::string>{ "pr", "offline" }));
	EXPECT_EQ(json[0].flow->description, "Shows the change");
	std::vector<ImportedFlow> text = ImportFlowFile(Nodes(), folder / "one.txt", error);
	ASSERT_EQ(text.size(), 1u);
	EXPECT_EQ(text[0].flow->name, "Status");
	EXPECT_EQ(text[0].flow->section, "Git");
	SaveFlow(*text[0].flow, folder / "status.xml");
	std::vector<ImportedFlow> xml = ImportFlowFile(Nodes(), folder / "status.xml", error);
	ASSERT_EQ(xml.size(), 1u);
	EXPECT_EQ(xml[0].flow->tags, (std::vector<std::string>{ "git", "offline" }));

	FlowsCliPlaces places{ folder, folder / "team", folder / "mine", {}, folder / "data" };
	std::ostringstream out;
	std::ostringstream err;
	EXPECT_EQ(RunFlowsCli({ "import", (folder / "two.json").string(), "to=" + (folder / "out").string() }, places, false, out, err), 0) << err.str();
	EXPECT_TRUE(std::filesystem::exists(folder / "out" / "pr" / "show-diff.xml")) << out.str();
	EXPECT_TRUE(std::filesystem::exists(folder / "out" / "ask-model.xml"));
	out.str({});
	EXPECT_EQ(RunFlowsCli({ "lint", (folder / "out").string() }, places, false, out, err), 0) << out.str();
	EXPECT_NE(out.str().find("2 flows linted, 0 with errors"), std::string::npos) << out.str();
	out.str({});
	EXPECT_EQ(RunFlowsCli({ "dsl", (folder / "out" / "pr" / "show-diff.xml").string() }, places, false, out, err), 0);
	EXPECT_EQ(out.str(), "git.diff>human.show:Diff\n");
	out.str({});
	EXPECT_EQ(RunFlowsCli({ "dsl", "git.diff>nope" }, places, false, out, err), 1) << "a placeholder is a problem";
	std::filesystem::remove_all(folder);
}
