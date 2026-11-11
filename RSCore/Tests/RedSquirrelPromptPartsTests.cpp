#include <gtest/gtest.h>

#include <fstream>
#include <set>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowLint.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelPromptParts.h"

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
}

TEST(PromptParts, EveryPartFitsItsBudgetAndNamesKnownCards)
{
	std::set<std::string> seen;
	int headers = 0;
	int footers = 0;
	int sets = 0;
	for (const PromptPart& part : BuiltInPromptParts())
	{
		EXPECT_TRUE(seen.insert(std::string(PromptPartKindName(part.kind)) + "/" + part.id).second) << part.id;
		EXPECT_GT(part.budgetTokens, 0) << part.id;
		EXPECT_FALSE(part.title.empty()) << part.id;
		if (part.kind == PromptPartKind::Cards)
		{
			++sets;
			EXPECT_FALSE(part.cards.empty()) << part.id;
			for (const std::string& card : part.cards)
				EXPECT_NE(FindPromptCard(card.substr(0, card.find(':'))), nullptr) << part.id << " " << card;
		}
		else
		{
			part.kind == PromptPartKind::Header ? ++headers : ++footers;
			EXPECT_LE(EstimateTokens(part.text), part.budgetTokens) << part.id;
		}
	}
	EXPECT_GE(headers, 20);
	for (const char* footer : { "findings_json", "steps_json", "short_md", "checklist", "reply_drafts" })
		EXPECT_NE(FindPromptPart(BuiltInPromptParts(), PromptPartKind::Footer, footer), nullptr) << footer;
	for (const char* cards : { "pr.small", "pr.full", "story", "changes", "callers", "tests", "history", "checks", "guidelines", "ui" })
		EXPECT_NE(FindPromptPart(BuiltInPromptParts(), PromptPartKind::Cards, cards), nullptr) << cards;
	EXPECT_GE(footers, 5);
	EXPECT_GE(sets, 10);
}

TEST(PromptParts, CardsAreCutToTheirBudgetAndMissingOnesSaySo)
{
	const std::vector<PromptPart>& parts = BuiltInPromptParts();
	PromptRequest request;
	request.header = FindPromptPart(parts, PromptPartKind::Header, "review.strict");
	request.cards = FindPromptPart(parts, PromptPartKind::Cards, "pr.small");
	request.footer = FindPromptPart(parts, PromptPartKind::Footer, "findings_json");
	request.guidelineTags = { "threads", "units" };
	std::string longContext;
	for (int line = 0; line < 4000; ++line)
		longContext += "context line " + std::to_string(line) + "\n";
	const std::map<std::string, std::string> values = { { "packet.card.story", "Story 1189: gate MCP" }, { "packet.card.context", longContext },
		{ "packet.card.changes", "diff --git a/x b/x" } };
	const AssembledPrompt prompt = AssemblePrompt(request, values);
	EXPECT_EQ(prompt.text.rfind(request.header->text, 0), 0u) << "the header comes first";
	EXPECT_NE(prompt.text.find("## Story\n\nStory 1189: gate MCP"), std::string::npos);
	EXPECT_NE(prompt.text.find("No pull request in the Azure DevOps copy"), std::string::npos) << "an empty card says why";
	EXPECT_NE(prompt.text.find("## Guidelines (tags: threads, units)"), std::string::npos) << "the guideline slot takes tags";
	ASSERT_EQ(prompt.cut.size(), 1u);
	EXPECT_NE(prompt.cut.front().find("context (cut to 4000 of"), std::string::npos) << prompt.cut.front();
	EXPECT_NE(prompt.text.find("## Not included (budget)"), std::string::npos);
	EXPECT_EQ(prompt.text.substr(prompt.text.size() - request.footer->text.size() - 1), request.footer->text + "\n") << "the footer comes last";
	EXPECT_LE(prompt.tokens, 10000 + 1000);
	EXPECT_EQ(prompt.missing, (std::vector<std::string>{ "pr", "checks", "guidelines" }));

	request.budgetTokens = 300;   // the request's budget wins over the set's
	const AssembledPrompt tight = AssemblePrompt(request, values);
	EXPECT_TRUE(std::any_of(tight.cut.begin(), tight.cut.end(), [](const std::string& cut) { return cut.find("left out: budget") != std::string::npos; }));
}

TEST(PromptParts, APromptStepRunsInADryRunAndTheStudioReadsIt)
{
	DslImport imported = FlowFromDsl(Nodes(), "pr.context:small>prompt:self.strict/self.small/short_md>llm.prompt>human.show");
	ASSERT_NE(imported.flow, nullptr);
	EXPECT_TRUE(imported.problems.empty()) << imported.problems.front();
	imported.flow->name = "Self-review, small";
	const LintReport lint = LintFlow(*imported.flow);
	EXPECT_TRUE(lint.Clean()) << lint.Text();

	FlowContext context;
	context.dryRun = true;
	FlowRun run(*imported.flow, std::move(context));
	run.Start();
	run.WaitUntilStopped();
	const RunSnapshot snapshot = run.Snapshot();
	ASSERT_EQ(snapshot.status, RunStatus::Finished) << snapshot.message;
	ASSERT_EQ(snapshot.values.count("prompt"), 1u) << "the prompt is made offline, even in a dry run";
	EXPECT_NE(snapshot.values.at("prompt").find("Review my change below"), std::string::npos);
	EXPECT_NE(snapshot.values.at("prompt").find("No story"), std::string::npos);

	const std::optional<PrFlow> studio = PrFlowFromGraph(*imported.flow);
	ASSERT_TRUE(studio.has_value());
	EXPECT_NE(studio->header.find("Review my change below"), std::string::npos);
	EXPECT_EQ(studio->cardsOn, (std::vector<std::string>{ "header", "story", "changes", "context", "checks", "guidelines", "extra" }));
}

TEST(PromptParts, LlmPromptTakesAHeaderPartAsItsInstructions)
{
	const DslImport imported = FlowFromDsl(Nodes(), "git.diff>llm.prompt:review_perf>human.show");
	ASSERT_NE(imported.flow, nullptr);
	for (const auto& node : imported.flow->Nodes())
	{
		if (node->Type() == "NodePrompt")
		{
			EXPECT_EQ(node->Text("instructions"), FindPromptPart(BuiltInPromptParts(), PromptPartKind::Header, "review_perf")->text);
		}
	}
	const DslImport plain = FlowFromDsl(Nodes(), "git.diff>llm.prompt:Be_brief>human.show");
	for (const auto& node : plain.flow->Nodes())
	{
		if (node->Type() == "NodePrompt")
		{
			EXPECT_EQ(node->Text("instructions"), "Be_brief") << "not a part: the words as they are";
		}
	}
}

TEST(PromptParts, TheTeamsPartsFileAddsAndReplacesParts)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "rs_prompt_parts";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(PromptPartsFile(root).parent_path());
	std::ofstream(PromptPartsFile(root)) << R"({ "parts": [
		{ "id": "review.strict", "kind": "header", "text": "Our own strict review." },
		{ "id": "ours", "kind": "footer", "text": "Answer in German." },
		{ "id": "bad" } ] })";
	std::vector<std::string> notes;
	const std::vector<PromptPart> parts = LoadPromptParts(root, &notes);
	EXPECT_EQ(FindPromptPart(parts, PromptPartKind::Header, "review.strict")->text, "Our own strict review.");
	EXPECT_NE(FindPromptPart(parts, PromptPartKind::Footer, "ours"), nullptr);
	EXPECT_EQ(notes.size(), 1u);

	FlowRegistry registry;
	RegisterAgentNodes(registry);
	FlowGraph flow(registry);
	FlowNode* node = flow.Add("NodePromptParts");
	node->Property("footer")->value = "ours";
	AgentServices services;
	services.root = root;
	FlowContext context;
	context.services = &services;
	ASSERT_EQ(node->Execute(context).state, NodeState::Done);
	EXPECT_NE(context.values["prompt"].find("Our own strict review."), std::string::npos);
	EXPECT_NE(context.values["prompt"].find("Answer in German."), std::string::npos);
	node->Property("footer")->value = "nope";
	EXPECT_EQ(node->Execute(context).state, NodeState::Error);
	EXPECT_FALSE(node->Problems().empty());
	std::filesystem::remove_all(root);
}
