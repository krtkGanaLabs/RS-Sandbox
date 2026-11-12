#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelUserData.h"

using namespace redsquirrel;

namespace
{
	// An invented team file with three cards and one rule that checks one of them.
	const char* kTeamFile = R"({ "rules": [ { "id": "no-goto-here", "kind": "banned-api", "names": ["longjmp"] } ],
		"guidelines": [
			{ "id": "G-NAM-01", "title": "Names say what they hold", "text": "No single letters outside short loops.", "tags": ["Naming"],
			  "source": { "doc": "Example style guide", "section": "3.1" } },
			{ "id": "G-THR-01", "title": "Join every thread", "text": "A thread is joined before its owner goes away.\nNo detach.", "tags": ["threading"] },
			{ "id": "G-ERR-02", "title": "No jumps out of functions", "tags": ["errors", "threading"], "checkable": true, "checks": ["no-goto-here"] } ] })";

	std::filesystem::path Folder(const char* name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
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

	std::vector<std::string> Ids(const std::vector<GuidelineCard>& cards)
	{
		std::vector<std::string> ids;
		for (const GuidelineCard& card : cards)
			ids.push_back(card.id);
		return ids;
	}
}

TEST(Guidelines, CardsAreReadCheckedAndMergedByLayer)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kTeamFile, RuleSource::Team));
	ASSERT_TRUE(set.notes.empty()) << set.notes.front();
	ASSERT_EQ(set.guidelines.size(), 3u);
	const GuidelineCard* naming = set.FindGuideline("G-NAM-01");
	ASSERT_NE(naming, nullptr);
	EXPECT_EQ(naming->tags, std::vector<std::string>{ "naming" });   // kept in lower case
	EXPECT_FALSE(naming->checkable);
	EXPECT_EQ(naming->citation.Label(), "Example style guide \xC2\xA7" "3.1");
	EXPECT_EQ(set.FindGuideline("G-ERR-02")->checks, std::vector<std::string>{ "no-goto-here" });
	EXPECT_EQ(GuidelineTags(set), (std::vector<std::string>{ "errors", "naming", "threading" }));

	// The person's file: a card of their own, a clearer text for a team card, and three that do not check out.
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "guidelines": [
		{ "id": "G-NAM-01", "text": "Say what it holds: speedLimit, not s." },
		{ "id": "MY-UI-1", "title": "Buttons say what they do", "tags": ["ui"] },
		{ "id": "bad id", "title": "x" },
		{ "id": "G-BAD-01", "tags": ["Not A Tag!"] },
		{ "id": "G-REF-01", "title": "Points at nothing", "checks": ["no-such-rule"] },
		{ "id": "MY-UI-1", "title": "twice" } ] })", RuleSource::Personal));
	EXPECT_EQ(set.FindGuideline("G-NAM-01")->text, "Say what it holds: speedLimit, not s.");
	EXPECT_EQ(set.FindGuideline("G-NAM-01")->title, "Names say what they hold");   // left out: kept
	EXPECT_EQ(set.FindGuideline("MY-UI-1")->source, RuleSource::Personal);
	EXPECT_EQ(set.FindGuideline("bad id"), nullptr);
	EXPECT_EQ(set.FindGuideline("G-BAD-01"), nullptr);
	ASSERT_NE(set.FindGuideline("G-REF-01"), nullptr);   // kept, with a note
	EXPECT_EQ(set.notes.size(), 4u);
	EXPECT_EQ(set.guidelines.size(), 5u);
}

TEST(Guidelines, NoRulesFileChangesNothing)
{
	const std::filesystem::path repo = Folder("rs_guidelines_none");
	const RuleSet set = LoadRules(repo, {});
	EXPECT_EQ(Ids(set.guidelines), (std::vector<std::string>{ "test-design-method", "test-design-techniques", "branch-and-pr-workflow", "backlog-and-board",
		"pr-description-contents", "pr-merge-type" }));   // the built-in cards, nothing from a file
	EXPECT_TRUE(set.notes.empty());
	EXPECT_EQ(GuidelinesMarkdown(SelectGuidelines(set, { "naming" }), "Use plain names."), "Use plain names.");
	EXPECT_EQ(GuidelinesMarkdown({}, ""), "");
	const PrFlow* review = FindPrFlow("Review");
	ASSERT_NE(review, nullptr);
	EXPECT_TRUE(review->guidelineTags.empty());
	const std::vector<PacketCard> cards = OrderCards(*review, "", "", "", "", "", GuidelinesMarkdown({}, ""));
	EXPECT_EQ(cards[6].text, "No guidelines page is pinned (Settings, Wiki).");   // the card's old empty text
	const nlohmann::json packet = PacketJson(*review, cards, "story/1", "main", "now", ContextDepth::Small, PrContext());
	EXPECT_FALSE(packet.contains("guidelineTags"));
	std::filesystem::remove_all(repo);
}

TEST(Guidelines, ThePacketCardTakesTheCardsOfTheFlowsTags)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kTeamFile, RuleSource::Team));
	EXPECT_EQ(Ids(SelectGuidelines(set, { "threading" })), (std::vector<std::string>{ "G-THR-01", "G-ERR-02" }));
	EXPECT_EQ(Ids(SelectGuidelines(set, { "NAMING", "ui" })), std::vector<std::string>{ "G-NAM-01" });
	EXPECT_EQ(SelectGuidelines(set, {}).size(), 3u);   // no tags: every card
	EXPECT_TRUE(SelectGuidelines(set, { "process" }).empty());
	EXPECT_EQ(Ids(ChecklistCards(set, { "threading" })), std::vector<std::string>{ "G-THR-01" });   // the checkable one is the rules' job

	const std::string text = GuidelinesMarkdown(SelectGuidelines(set, { "threading" }), "Pinned page text.", { "threading" });
	EXPECT_NE(text.find("for threading, 2 cards"), std::string::npos);
	EXPECT_NE(text.find("- **G-THR-01 Join every thread** · threading"), std::string::npos);
	EXPECT_NE(text.find("  A thread is joined before its owner goes away.\n  No detach."), std::string::npos);
	EXPECT_EQ(text.find("G-NAM-01"), std::string::npos);
	EXPECT_NE(text.find("### Guidelines page\n\nPinned page text."), std::string::npos);

	PrFlow flow = *FindPrFlow("Review");
	flow.guidelineTags = { "threading" };
	const std::vector<PacketCard> cards = OrderCards(flow, "", "", "", "", "", text);
	EXPECT_TRUE(cards[6].on);
	EXPECT_NE(PacketText(flow, cards).find("## Guidelines\n\nThe team's guideline cards for threading"), std::string::npos);
	const nlohmann::json packet = PacketJson(flow, cards, "story/1", "main", "now", ContextDepth::Small, PrContext());
	EXPECT_EQ(packet["guidelineTags"], nlohmann::json::array({ "threading" }));
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("packet")), packet).empty());
	EXPECT_EQ(ParseTagList("Naming, threading ui;naming"), (std::vector<std::string>{ "naming", "threading", "ui" }));
	EXPECT_EQ(JoinTagList({ "naming", "ui" }), "naming, ui");
}

TEST(Guidelines, AFlowKeepsItsTagsInItsFile)
{
	PrFlow flow = *FindPrFlow("Self-review");
	flow.name = "Threads only";
	flow.guidelineTags = { "threading", "errors" };
	std::string error;
	const std::optional<PrFlow> fromXml = PrFlowFromXml(PrFlowToXml(flow), error);
	ASSERT_TRUE(fromXml.has_value()) << error;
	EXPECT_EQ(fromXml->guidelineTags, flow.guidelineTags);

	const std::unique_ptr<FlowGraph> graph = PrFlowToGraph(PrFlowRegistry(), flow);
	ASSERT_NE(graph, nullptr);
	const std::optional<PrFlow> fromGraph = PrFlowFromGraph(*graph);
	ASSERT_TRUE(fromGraph.has_value());
	EXPECT_EQ(fromGraph->guidelineTags, flow.guidelineTags);

	const std::filesystem::path repo = Folder("rs_guidelines_flow");
	ASSERT_TRUE(SavePrFlow(repo, flow, error)) << error;
	bool found = false;
	for (const PrFlow& loaded : LoadPrFlows(repo))
		if (loaded.name == "Threads only")
		{
			found = true;
			EXPECT_EQ(loaded.guidelineTags, flow.guidelineTags);
		}
	EXPECT_TRUE(found);
	std::filesystem::remove_all(repo);
}

TEST(Guidelines, SavingRulesKeepsTheCardsAndSavingCardsKeepsTheRules)
{
	const std::filesystem::path folder = Folder("rs_guidelines_save");
	const std::filesystem::path file = folder / "rules.json";
	std::ofstream(file, std::ios::binary) << kTeamFile;
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, ReadAll(file), RuleSource::Team));
	std::vector<Rule> own;
	for (const Rule& rule : set.rules)
		if (rule.kind != RuleKind::Static)
			own.push_back(rule);
	own.front().names = { "longjmp", "setjmp" };
	std::string error;
	ASSERT_TRUE(SaveRulesFile(file, own, error)) << error;
	RuleSet again = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(again, ReadAll(file), RuleSource::Team));
	EXPECT_EQ(again.guidelines.size(), 3u);
	EXPECT_EQ(again.Find("no-goto-here")->names.size(), 2u);

	std::vector<GuidelineCard> cards = again.guidelines;
	cards.pop_back();
	cards.front().title = "Names tell what they hold";
	ASSERT_TRUE(SaveGuidelinesFile(file, cards, error)) << error;
	RuleSet third = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(third, ReadAll(file), RuleSource::Team));
	EXPECT_EQ(third.guidelines.size(), 2u);
	EXPECT_EQ(third.FindGuideline("G-NAM-01")->title, "Names tell what they hold");
	EXPECT_EQ(third.Find("no-goto-here")->names.size(), 2u);
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("rules")), nlohmann::json::parse(ReadAll(file))).empty());

	cards.front().id = "not valid";
	EXPECT_FALSE(SaveGuidelinesFile(file, cards, error));
	EXPECT_NE(error.find("not valid"), std::string::npos);
	// A file of cards alone is a rules file; one with neither list is not.
	RuleSet cardsOnly = DefaultRules();
	EXPECT_TRUE(ApplyRulesFile(cardsOnly, R"({ "guidelines": [] })", RuleSource::Team));
	EXPECT_FALSE(ApplyRulesFile(cardsOnly, R"({ "version": 1 })", RuleSource::Team));
	EXPECT_FALSE(ApplyRulesFile(cardsOnly, R"({ "guidelines": {} })", RuleSource::Team));
	std::filesystem::remove_all(folder);
}

TEST(Guidelines, TheReviewChecklistIsKeptPerPullRequestInUserData)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kTeamFile, RuleSource::Team));
	const std::vector<GuidelineCard> cards = ChecklistCards(set, {});
	ASSERT_EQ(cards.size(), 2u);
	const std::filesystem::path folder = Folder("rs_guidelines_checklist");
	{
		UserDataStore store;
		store.Open(folder);
		const PrChecklist fresh = LoadPrChecklist(store, "repo-1", "1234", cards);
		ASSERT_EQ(fresh.items.size(), 2u);
		EXPECT_EQ(fresh.Count(ChecklistState::Open), 2);
		EXPECT_FALSE(fresh.Done());
		ASSERT_TRUE(SetChecklistItem(store, "repo-1", "1234", "G-NAM-01", ChecklistState::Ok, ""));
		ASSERT_TRUE(SetChecklistItem(store, "repo-1", "1234", "G-THR-01", ChecklistState::NotOk, "The worker in Start is never joined."));
		EXPECT_FALSE(SetChecklistItem(store, "repo-1", "", "G-THR-01", ChecklistState::Ok, ""));
	}
	// Written at once, atomically, with its schema: a new store reads it back.
	ASSERT_TRUE(std::filesystem::exists(folder / "pr-checklist.json"));
	const nlohmann::json saved = nlohmann::json::parse(ReadAll(folder / "pr-checklist.json"));
	EXPECT_EQ(saved.value("$schema", std::string()), "rs-schema/pr-checklist.schema.json");
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("pr-checklist")), saved).empty());
	UserDataStore again;
	again.Open(folder);
	const PrChecklist back = LoadPrChecklist(again, "repo-1", "1234", cards);
	EXPECT_TRUE(back.Done());
	EXPECT_EQ(back.items[0].state, ChecklistState::Ok);
	EXPECT_EQ(back.items[1].state, ChecklistState::NotOk);
	EXPECT_EQ(back.items[1].note, "The worker in Start is never joined.");
	EXPECT_GT(back.items[1].when, 0);
	EXPECT_EQ(LoadPrChecklist(again, "repo-1", "story-99", cards).Count(ChecklistState::Open), 2);   // another pull request starts open
	const std::string text = ChecklistMarkdown(back);
	EXPECT_NE(text.find("1 ok, 1 not ok, 0 open"), std::string::npos);
	EXPECT_NE(text.find("- [x] G-THR-01 Join every thread: not-ok (The worker in Start is never joined.)"), std::string::npos);
	ChecklistState state = ChecklistState::Open;
	EXPECT_TRUE(ChecklistStateFromName("not-ok", state));
	EXPECT_EQ(state, ChecklistState::NotOk);
	EXPECT_FALSE(ChecklistStateFromName("maybe", state));
	std::filesystem::remove_all(folder);
}

TEST(Guidelines, ADamagedChecklistOrRulesFileIsNeverAProblemOrOverwritten)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kTeamFile, RuleSource::Team));
	const std::vector<GuidelineCard> cards = ChecklistCards(set, {});
	const std::filesystem::path folder = Folder("rs_guidelines_damaged");
	{
		UserDataStore store;
		store.Open(folder);
		store.SetAt("pr-checklist", { "repositories", "repo-1", "7" }, nlohmann::json{ { "G-NAM-01", { { "state", 3 }, { "note", { 1, 2 } }, { "when", "soon" } } },
			{ "G-THR-01", "not an object" } });
		const PrChecklist list = LoadPrChecklist(store, "repo-1", "7", cards);
		ASSERT_EQ(list.items.size(), 2u);
		EXPECT_EQ(list.items[0].state, ChecklistState::Open);
		EXPECT_EQ(list.items[0].note, "");
		EXPECT_EQ(list.items[0].when, 0);
		EXPECT_EQ(list.items[1].state, ChecklistState::Open);
	}
	const std::filesystem::path file = folder / "rules.json";
	std::ofstream(file, std::ios::binary) << "{ \"rules\": [ broken";
	std::string error;
	EXPECT_FALSE(SaveRulesFile(file, {}, error));
	EXPECT_NE(error.find("damaged"), std::string::npos);
	EXPECT_FALSE(SaveGuidelinesFile(file, set.guidelines, error));
	EXPECT_EQ(ReadAll(file), "{ \"rules\": [ broken");   // left for the person to repair
	std::filesystem::remove(file);
	EXPECT_TRUE(SaveGuidelinesFile(file, set.guidelines, error)) << error;   // a missing file is fine
	std::filesystem::remove_all(folder);
}

TEST(Guidelines, BuiltInCardsAreShortGenericAndTheirChecksExist)
{
	const RuleSet set = LoadRules({}, {});
	for (const GuidelineCard& card : set.guidelines)
	{
		EXPECT_TRUE(ValidateGuideline(card).empty()) << card.id;
		std::istringstream words(card.text);
		std::string word;
		int count = 0;
		while (words >> word)
			++count;
		EXPECT_GT(count, 10) << card.id;
		EXPECT_LE(count, 250) << card.id;
		EXPECT_EQ(card.text.find("http"), std::string::npos) << card.id;   // no internal addresses
		for (const std::string& check : card.checks)
			EXPECT_NE(set.Find(check), nullptr) << card.id << " names " << check;
	}
	const GuidelineCard* method = set.FindGuideline("test-design-method");
	ASSERT_NE(method, nullptr);
	EXPECT_NE(method->text.find("TD1"), std::string::npos);
	EXPECT_NE(method->text.find("TD3"), std::string::npos);
	const GuidelineCard* board = set.FindGuideline("backlog-and-board");
	ASSERT_NE(board, nullptr);
	for (const char* tag : { "ToDescribe", "ToReview", "ToDiscuss" })
		EXPECT_NE(board->text.find(tag), std::string::npos) << tag;
	// The review checklist lists the two process cards a person judges; a team file can still change a card by id.
	const std::vector<GuidelineCard> checklist = ChecklistCards(set, { "checklist" });
	EXPECT_EQ(Ids(checklist), (std::vector<std::string>{ "pr-description-contents", "pr-merge-type" }));
	RuleSet team = LoadRules({}, {});
	ASSERT_TRUE(ApplyRulesFile(team, R"({ "guidelines": [ { "id": "pr-merge-type", "title": "Squash only" } ] })", RuleSource::Team));
	EXPECT_EQ(team.FindGuideline("pr-merge-type")->title, "Squash only");
	EXPECT_EQ(team.guidelines.size(), set.guidelines.size());
}
