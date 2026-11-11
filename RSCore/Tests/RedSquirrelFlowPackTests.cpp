#include <gtest/gtest.h>

#include <fstream>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowPack.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelPresetLibrary.h"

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

	const char* kCards = R"([
		{ "id": "hdr.R", "kind": "Header", "text": "You review a C++ change." },
		{ "id": "task.review_perf", "kind": "Prompt", "text": "Look for copies." },
		{ "id": "ftr.findings", "kind": "Footer", "text": "Answer JSON." },
		{ "id": "ctx.pr_bundle", "kind": "Context", "budgetTokens": 5000 },
		{ "id": "ctx.nothing", "kind": "Context" } ])";

	// A pack file in the other design's layout: <Flow>, <Nodes> with <Property>, <Links> with packed pins from 0.
	std::string PackXml(const std::string& type, const std::string& nodes, const std::string& links)
	{
		return "<?xml version='1.0'?><APACE FileType=\"" + type + "\" Version=\"1.0\"><Flow Id=\"R99\" Name=\"Perf review\" Place=\"PR\"/>"
			"<Nodes><Node Id=\"1\" Type=\"Start\" Position=\"X=40|Y=60\"/><Node Id=\"2\" Type=\"End\"/>" + nodes + "</Nodes><Links>" + links + "</Links></APACE>";
	}

	std::string Link(unsigned source, unsigned pin, unsigned target)
	{
		char text[96];
		std::snprintf(text, sizeof(text), "<Link out=\"0x%08X\" node=\"%u\" in=\"0x%08X\"/>", ((pin + 0x80u) << 24) | source, source, target);
		return text;
	}

	const char* kToolDiff = R"(<Node Id="3" Type="Tool"><Property Name="tool" Value="branch_diff"/><Property Name="args" Value="{}"/><Property Name="writes" Value="v3"/></Node>)";
	const char* kAgent = R"(<Node Id="4" Type="Agent"><Property Name="provider" Value="default"/><Property Name="cards" Value="hdr.R|task.review_perf|ftr.findings"/><Property Name="reads" Value="v3,feedback4"/><Property Name="writes" Value="v4"/><Property Name="maxVisits" Value="3"/></Node>)";
	const char* kApproval = R"(<Node Id="5" Type="Approval"><Property Name="value" Value="v4"/><Property Name="auto" Value="1"/><Property Name="noteTo" Value="feedback4"/></Node>)";
	const char* kPost = R"(<Node Id="6" Type="Tool"><Property Name="tool" Value="ado_post_comment"/><Property Name="args" Value="{&quot;input&quot;: &quot;{{v4}}&quot;}"/><Property Name="writes" Value="v6"/></Node>)";
}

TEST(FlowPack, CardsBecomePromptParts)
{
	std::vector<std::string> notes;
	const std::vector<PromptPart> parts = PackCards(kCards, notes);
	ASSERT_EQ(parts.size(), 4u);
	EXPECT_EQ(FindPromptPart(parts, PromptPartKind::Header, "task.review_perf")->text, "Look for copies.");
	EXPECT_NE(FindPromptPart(parts, PromptPartKind::Footer, "ftr.findings"), nullptr);
	const PromptPart* bundle = FindPromptPart(parts, PromptPartKind::Cards, "ctx.pr_bundle");
	ASSERT_NE(bundle, nullptr);
	EXPECT_EQ(bundle->budgetTokens, 5000);
	EXPECT_EQ(bundle->cards.front(), "story");
	EXPECT_EQ(notes.size(), 1u) << "a context card with no card set is named";
	std::vector<PromptPart> back;
	const std::filesystem::path file = std::filesystem::temp_directory_path() / "rs_pack_parts.json";
	std::ofstream(file) << PromptPartsJson(parts);
	EXPECT_TRUE(ReadPromptPartsFile(file, back));
	EXPECT_EQ(back.size(), parts.size());
	std::filesystem::remove(file);
}

TEST(FlowPack, AReviewWithItsApprovalIsReadyAndDryRuns)
{
	std::vector<std::string> notes;
	const std::vector<PromptPart> cards = PackCards(kCards, notes);
	const std::string xml = PackXml("RedSquirrelFlow", std::string(kToolDiff) + kAgent + kApproval + kPost,
		Link(1, 0, 3) + Link(3, 0, 4) + Link(4, 0, 5) + Link(5, 0, 6) + Link(5, 1, 4) + Link(6, 0, 2));
	PackFlow pack = ImportPackFlow(Nodes(), xml, "R99_perf_review", cards);
	ASSERT_NE(pack.flow, nullptr);
	EXPECT_EQ(pack.status, "ready") << pack.reason;
	EXPECT_EQ(pack.id, "pack-r99-perf-review");
	EXPECT_EQ(pack.section, "Flow pack: PR");
	EXPECT_EQ(pack.flow->stage, "beta");
	const FlowNode* agent = pack.flow->Find(4);
	ASSERT_NE(agent, nullptr);
	EXPECT_EQ(agent->Type(), "NodeAgent");
	EXPECT_EQ(agent->Text("instructions"), "You review a C++ change.\n\nLook for copies.\n\nAnswer JSON.");
	EXPECT_EQ(agent->maxVisits, 3);
	EXPECT_EQ(pack.flow->Find(6)->Type(), "NodePostComment");
	const FlowNode* approval = pack.flow->Find(5);
	EXPECT_TRUE(std::any_of(approval->connections.begin(), approval->connections.end(), [](const NodeLink& link) { return link.outputPin == kPin2 && link.target == 4; }))
		<< "Rejected goes back to the agent, with the note";
	const LintReport lint = LintFlow(*pack.flow);
	EXPECT_TRUE(lint.Clean()) << lint.Text();
	EXPECT_TRUE(lint.dryRunClean);
}

TEST(FlowPack, AMissingCommandOrNodeMakesItFutureAndItIsKept)
{
	const std::string xml = PackXml("RedSquirrelTest",
		R"(<Node Id="3" Type="Tool"><Property Name="tool" Value="make_context"/><Property Name="recipe" Value="code_slice"/><Property Name="writes" Value="v3"/></Node>
		   <Node Id="4" Type="Test/Teardown"><Property Name="stop" Value="1"/></Node>)",
		Link(1, 0, 3) + Link(3, 0, 4) + Link(4, 0, 2));
	PackFlow pack = ImportPackFlow(Nodes(), xml, "T99_sim", {});
	EXPECT_EQ(pack.status, "future");
	EXPECT_EQ(pack.missing, (std::vector<std::string>{ "make_context", "Test/Teardown" }));
	EXPECT_EQ(pack.section, "Flow pack: Integration");
	EXPECT_EQ(pack.flow->stage, "future");
	EXPECT_NE(std::find(pack.flow->tags.begin(), pack.flow->tags.end(), "future:make_context"), pack.flow->tags.end());
	EXPECT_NE(std::find(pack.flow->tags.begin(), pack.flow->tags.end(), "integration-suite"), pack.flow->tags.end());
	EXPECT_EQ(pack.flow->Find(3)->Type(), "NodePlaceholder");
	EXPECT_NE(pack.flow->Find(3)->Text("param").find("code_slice"), std::string::npos) << "the step keeps its settings";
	std::vector<PackFlow> flows;
	flows.push_back(std::move(pack));
	const std::string status = PackStatusMarkdown(flows);
	EXPECT_NE(status.find("| make_context | 1 | 0 |"), std::string::npos) << status;
}

TEST(FlowPack, PostingOrMotionWithoutApprovalIsRejected)
{
	const std::string post = PackXml("RedSquirrelFlow", std::string(kToolDiff) + R"(<Node Id="6" Type="Tool"><Property Name="tool" Value="ado_post_comment"/><Property Name="args" Value="{}"/></Node>)",
		Link(1, 0, 3) + Link(3, 0, 6) + Link(6, 0, 2));
	PackFlow posted = ImportPackFlow(Nodes(), post, "R98", {});
	EXPECT_EQ(posted.status, "reject");
	EXPECT_NE(posted.reason.find("ado_post_comment posts"), std::string::npos) << posted.reason;

	const std::string motion = PackXml("RedSquirrelTest",
		R"(<Node Id="3" Type="APACE/AppStart"><Property Name="mode" Value="Real"/></Node>
		   <Node Id="4" Type="APACE/HookLine"><Property Name="verb" Value="axis_move"/><Property Name="class" Value="motion"/></Node>)",
		Link(1, 0, 3) + Link(3, 0, 4) + Link(4, 0, 2));
	EXPECT_EQ(ImportPackFlow(Nodes(), motion, "T98", {}).status, "reject");
	std::string inSim = motion;
	inSim.replace(inSim.find("Real"), 4, "Sim");
	EXPECT_NE(ImportPackFlow(Nodes(), inSim, "T97", {}).status, "reject") << "motion after a start in simulation is allowed";

	const std::string push = PackXml("RedSquirrelFlow", R"(<Node Id="3" Type="Approval"><Property Name="value" Value="question"/></Node><Node Id="4" Type="Tool"><Property Name="tool" Value="git_push"/></Node>)",
		Link(1, 0, 3) + Link(3, 0, 4) + Link(3, 1, 2) + Link(4, 0, 2));
	EXPECT_NE(ImportPackFlow(Nodes(), push, "R97", {}).reason.find("never pushes"), std::string::npos);
}

TEST(FlowPack, TheImportedPackIsInTheLibraryEveryReadyOneDryRuns)
{
	const std::filesystem::path folder = SourcePresetFolder() / "flowpack";
	ASSERT_TRUE(std::filesystem::exists(folder / "flowdb_status.md"));
	const FlowPresetLibrary library(Nodes(), { SourcePresetFolder() }, std::filesystem::temp_directory_path() / "rs_pack_feedback.json");
	int ready = 0;
	int future = 0;
	for (const PresetEntry& entry : library.List())
	{
		if (std::find(entry.tags.begin(), entry.tags.end(), "flowpack") == entry.tags.end())
			continue;
		if (entry.stage == "future")
		{
			++future;
			EXPECT_TRUE(std::any_of(entry.tags.begin(), entry.tags.end(), [](const std::string& tag) { return tag.rfind("future:", 0) == 0; })) << entry.id;
			EXPECT_TRUE(LintFlowFile(Nodes(), entry.file).skipped) << entry.id;
			continue;
		}
		++ready;
		std::vector<std::string> warnings;
		const std::unique_ptr<FlowGraph> flow = library.Load(entry.id, &warnings);
		ASSERT_NE(flow, nullptr) << entry.id;
		const LintReport report = LintFlow(*flow, warnings);
		EXPECT_TRUE(report.Clean()) << report.Text();
		EXPECT_TRUE(report.dryRunClean) << entry.id << ": " << report.dryRunMessage;
	}
	EXPECT_GT(ready, 0);
	EXPECT_GT(future, 0);
	EXPECT_EQ(ready + future, static_cast<int>(library.InSection("Flow pack: Code").size() + library.InSection("Flow pack: PR").size() +
		library.InSection("Flow pack: Tests").size() + library.InSection("Flow pack: Integration").size()));
}
