#include <gtest/gtest.h>

#include <fstream>
#include <set>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelBenchNodes.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelPromptParts.h"
#include "RedSquirrelSchemas.h"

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

	std::filesystem::path Folder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("rs_presets_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	std::string ReadAll(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}
}

TEST(FlowPresets, EveryPresetLoadsLintsCleanAndDryRunsOffline)
{
	ASSERT_FALSE(SourcePresetFolder().empty());
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, Folder("lint") / "feedback.json");
	const std::vector<PresetEntry> presets = library.List();
	EXPECT_GE(presets.size(), 78u);
	int offline = 0;
	int unavailable = 0;
	std::set<std::string> ids;
	for (const PresetEntry& entry : presets)
	{
		EXPECT_TRUE(ids.insert(entry.id).second) << entry.id;
#ifdef REDSQUIRREL_WITH_TESTBENCH
		EXPECT_TRUE(entry.unavailable.empty()) << entry.id << ": " << entry.unavailable;   // every node is built in: nothing is unavailable
#endif
		if (!entry.unavailable.empty())
		{
			// A build without TestBench: a preset that uses its nodes is reported unavailable, not lint-clean and not run with skipped nodes.
			EXPECT_EQ(entry.unavailable, kTestBenchNotInBuild) << entry.id << ": only TestBench nodes may be missing";
			std::vector<std::string> refused;
			EXPECT_EQ(library.Load(entry.id, &refused), nullptr) << entry.id << ": an unavailable preset is not handed out";
			ASSERT_EQ(refused.size(), 1u) << entry.id;
			EXPECT_EQ(refused.front(), kTestBenchNotInBuild) << entry.id;
			++unavailable;
			continue;
		}
		if (std::find(entry.tags.begin(), entry.tags.end(), "flowpack") != entry.tags.end())
			continue;   // the imported flow pack has its own test (FlowPack)
		EXPECT_EQ(entry.stage, "beta") << entry.id;
		EXPECT_FALSE(entry.purpose.empty()) << entry.id;
		EXPECT_FALSE(entry.section.empty()) << entry.id;
		const bool taggedOffline = std::find(entry.tags.begin(), entry.tags.end(), "offline") != entry.tags.end();
		EXPECT_EQ(taggedOffline, !entry.needsModel) << entry.id;
		std::vector<std::string> warnings;
		const std::unique_ptr<FlowGraph> flow = library.Load(entry.id, &warnings);
		ASSERT_NE(flow, nullptr) << entry.id;
		EXPECT_TRUE(warnings.empty()) << entry.id << ": " << warnings.front();
		const LintReport report = LintFlow(*flow, warnings);
		EXPECT_TRUE(report.Clean()) << report.Text();
		EXPECT_TRUE(report.dryRunClean) << entry.id << ": " << report.dryRunMessage;
		EXPECT_EQ(report.offline, !entry.needsModel) << entry.id;
		offline += report.offline ? 1 : 0;
	}
	EXPECT_GE(offline, 40) << "most presets run without a model";
#ifndef REDSQUIRREL_WITH_TESTBENCH
	EXPECT_GE(unavailable, 1) << "tests-integration-replay uses NodeRunSuite";
	ASSERT_TRUE(library.Find("tests-integration-replay").has_value());
	EXPECT_EQ(library.Find("tests-integration-replay")->unavailable, kTestBenchNotInBuild);
#else
	EXPECT_EQ(unavailable, 0);
#endif
	const std::vector<std::string> sections = library.Sections();
	ASSERT_GE(sections.size(), 5u);
	EXPECT_EQ(std::vector<std::string>(sections.begin(), sections.begin() + 5), (std::vector<std::string>{ "PR", "Ask and Atlas", "Tests", "Code analysis", "Process" }));
	EXPECT_GE(library.InSection("PR").size(), 27u) << "nine PR tasks in two or three variants";
	EXPECT_FALSE(library.WithTag("loop").empty());
	EXPECT_FALSE(library.WithTag("posts").empty());
}

TEST(FlowPresets, TheTestPlanPresetsCarryTheTestDesignGuidelines)
{
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, Folder("testdesign") / "feedback.json");
	const std::vector<PromptPart> parts = LoadPromptParts(std::filesystem::path());
	for (const char* id : { "pr-testplan-small", "pr-testplan-model", "pr-testplan-risk-full", "tests-for-change" })
	{
		const std::unique_ptr<FlowGraph> flow = library.Load(id);
		ASSERT_NE(flow, nullptr) << id;
		int gathers = 0;
		int prompts = 0;
		for (const auto& node : flow->Nodes())
		{
			if (node->Type() == "NodeGatherContext")
			{
				EXPECT_EQ(node->Text("guidelineTags"), "test-design") << id << ": the packet takes the test-design cards";
				++gathers;
			}
			if (node->Type() == "NodePromptParts")
			{
				EXPECT_EQ(node->Text("guidelineTags"), "test-design") << id;
				const PromptPart* cards = FindPromptPart(parts, PromptPartKind::Cards, node->Text("cards"));
				ASSERT_NE(cards, nullptr) << id << ": " << node->Text("cards");
				EXPECT_NE(std::find(cards->cards.begin(), cards->cards.end(), "guidelines"), cards->cards.end()) << id << ": the card set has the guidelines card";
				++prompts;
			}
		}
		EXPECT_EQ(gathers, 1) << id;
		EXPECT_EQ(prompts, 1) << id;
	}
}

TEST(FlowPresets, TheIndexAndTheOneLineFormMatchTheFiles)
{
	const std::filesystem::path folder = SourcePresetFolder();
	const nlohmann::json index = nlohmann::json::parse(ReadAll(folder / "index.json"));
	// A build without TestBench cannot make the one-line form of a preset that uses its nodes (they are skipped on reading):
	// those are left out of the comparison here, and must still be listed in the index the files were made with.
	std::set<std::string> unavailable;
	const FlowPresetLibrary library(Nodes(), { folder }, Folder("index") / "feedback.json");
	for (const PresetEntry& entry : library.List())
		if (!entry.unavailable.empty())
			unavailable.insert(entry.id);
#ifdef REDSQUIRREL_WITH_TESTBENCH
	EXPECT_TRUE(unavailable.empty());
#endif
	const auto without = [&](nlohmann::json document)
	{
		nlohmann::json kept = nlohmann::json::array();
		for (const nlohmann::json& item : document["presets"])
			if (unavailable.count(item.value("id", std::string())) == 0)
				kept.push_back(item);
		document["presets"] = kept;
		return document;
	};
	const nlohmann::json made = PresetIndexJson(Nodes(), folder);
	EXPECT_EQ(without(index), without(made)) << "run rs flows index on the presets folder after changing a preset";
	EXPECT_EQ(index["presets"].size() - without(index)["presets"].size(), unavailable.size()) << "the index lists the presets this build cannot run";
	if (!unavailable.empty())
		EXPECT_FALSE(PresetIndexBlocker(Nodes(), folder).empty()) << "an index made here would be wrong, so rs flows index refuses";
	EXPECT_EQ(index.value("$schema", std::string()), SchemaId("flow-presets"));
	for (const nlohmann::json& item : index["presets"])
	{
		const std::vector<std::string> tags = item.value("tags", std::vector<std::string>{});
		if (unavailable.count(item.value("id", std::string())) != 0)
			continue;   // needs TestBench, which this build does not have
		if (std::find(tags.begin(), tags.end(), "flowpack") != tags.end())
			continue;   // drawn by another design: not every one has a one-line form
		const std::string dsl = item.value("dsl", std::string());
		ASSERT_FALSE(dsl.empty()) << item.value("id", std::string());
		const DslImport again = FlowFromDsl(Nodes(), dsl);
		ASSERT_NE(again.flow, nullptr) << dsl;
		EXPECT_TRUE(again.problems.empty()) << dsl << ": " << again.problems.front();
		std::string error;
		EXPECT_EQ(FlowToDsl(*again.flow, error), dsl) << "the one-line form round-trips";
	}
}

TEST(FlowPresets, FeedbackIsSavedAtomicallyWithItsSchema)
{
	const std::filesystem::path folder = Folder("feedback");
	const std::filesystem::path file = FeedbackFile(folder);
	FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, file);
	std::string error;
	EXPECT_FALSE(library.Feedback("pr-review-strict-small").has_value());
	ASSERT_TRUE(library.SetFeedback("pr-review-strict-small", 4, "Good packet; the context card is long", error)) << error;
	const std::optional<PresetFeedback> saved = library.Feedback("pr-review-strict-small");
	ASSERT_TRUE(saved.has_value());
	EXPECT_EQ(saved->rating, 4);
	EXPECT_EQ(saved->note, "Good packet; the context card is long");
	EXPECT_FALSE(saved->updated.empty());
	ASSERT_TRUE(library.SetFeedback("tests-flaky", 0, "Only a note", error)) << error;
	EXPECT_TRUE(std::filesystem::exists(file.string() + ".bak")) << "the previous good copy is kept";
	const nlohmann::json document = nlohmann::json::parse(ReadAll(file));
	EXPECT_EQ(document.value("$schema", std::string()), SchemaId("flow-feedback"));
	EXPECT_EQ(document["presets"].size(), 2u);
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("flow-feedback")), document).empty());
	EXPECT_FALSE(library.SetFeedback("pr-review-strict-small", 6, "", error));
	EXPECT_FALSE(library.SetFeedback("no-such-preset", 3, "", error));
	EXPECT_EQ(FlowPresetLibrary(Nodes(), { SourcePresetFolder() }, file).Feedback("tests-flaky")->note, "Only a note") << "read back by a new library";
	std::filesystem::remove_all(folder);
}

TEST(FlowPresets, ATeamPresetReplacesOrAddsByIdAndIsLinted)
{
	const std::filesystem::path root = Folder("team");
	const std::filesystem::path team = TeamPresetFolder(root);
	DslImport own = FlowFromDsl(Nodes(), "git.status>human.show:Ours");
	own.flow->name = "Ours";
	own.flow->section = "Team";
	own.flow->tags = { "team" };
	own.flow->description = "The team's own";
	ASSERT_TRUE(SaveFlow(*own.flow, team / "team" / "team-status.xml"));
	ASSERT_TRUE(SaveFlow(*own.flow, team / "pr" / "pr-review-strict-small.xml"));   // replaces the shipped one
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder(), team }, root / "feedback.json");
	ASSERT_TRUE(library.Find("team-status").has_value());
	EXPECT_TRUE(library.Find("team-status")->team);
	EXPECT_EQ(library.Find("pr-review-strict-small")->name, "Ours");
	EXPECT_EQ(library.WithTag("team").size(), 2u);
	const std::vector<std::string> sections = library.Sections();
	EXPECT_NE(std::find(sections.begin(), sections.end(), "Team"), sections.end());
	EXPECT_TRUE(LintFlowFile(Nodes(), library.Find("team-status")->file).Clean());
	std::filesystem::remove_all(root);
}

TEST(FlowPresets, AFileWithAnUnbuiltNodeIsUnavailableWithTheReason)
{
	const std::filesystem::path folder = Folder("unbuilt");
	const auto write = [&](const char* name, const char* type)
	{
		std::ofstream(folder / name, std::ios::binary) << "<APACE><flow><nodes><item><nodeType>NodeStart</nodeType></item><item><nodeType>" << type << "</nodeType></item></nodes></flow></APACE>";
		return (folder / name);
	};
	EXPECT_EQ(UnavailableReasonOfFile(Nodes(), write("plain.xml", "NodeEnd")), "");
	EXPECT_EQ(UnavailableReasonOfFile(Nodes(), write("future.xml", "NodeFromTheFuture")), "Needs the node NodeFromTheFuture, which is not in this build");
	EXPECT_TRUE(IsTestBenchNodeType("NodeRunSuite"));
	EXPECT_FALSE(IsTestBenchNodeType("NodeApproval"));
#ifndef REDSQUIRREL_WITH_TESTBENCH
	EXPECT_EQ(UnavailableReasonOfFile(Nodes(), write("bench.xml", "NodeHookLine")), kTestBenchNotInBuild);
#else
	EXPECT_EQ(UnavailableReasonOfFile(Nodes(), write("bench.xml", "NodeHookLine")), "");
#endif
	std::filesystem::remove_all(folder);
}
