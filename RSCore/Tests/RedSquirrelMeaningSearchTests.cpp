#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelCodeCommands.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSearch.h"
#include "RedSquirrelUtf8.h"

using namespace redsquirrel;

TEST(RedSquirrelMeaningSearch, NamesSplitIntoWordsTheWayPeopleSayThem)
{
	EXPECT_EQ(NameWords("ResetHoming"), (std::vector<std::string>{ "reset", "hom" }));
	EXPECT_EQ(NameWords("reset_homing"), (std::vector<std::string>{ "reset", "hom" }));
	EXPECT_EQ(NameWords("HTTPServer::Start"), (std::vector<std::string>{ "http", "server", "start" }));
	EXPECT_EQ(MeaningStem("axes"), "axe");   // close enough to meet "axe" and "axes"; "axis" is a synonym away
	EXPECT_EQ(MeaningStem("Callbacks"), "callback");
}

TEST(RedSquirrelMeaningSearch, TheBookMatchesQuestionShapesAndTakesTheSubject)
{
	const Phrasebook book;
	EXPECT_GE(book.Entries().size(), 30u);
	auto match = book.Find("Who calls `Axis::Home`?");
	ASSERT_TRUE(match);
	EXPECT_EQ(match->entry->id, "callers");
	EXPECT_EQ(match->subject, "axis::home");
	match = book.Find("please, where is the homing reset handled");
	ASSERT_TRUE(match);
	EXPECT_EQ(match->entry->id, "where_handled");
	EXPECT_EQ(match->subject, "homing reset");
	match = book.Find("what breaks if I change Axis::Home");
	ASSERT_TRUE(match);
	EXPECT_EQ(match->entry->id, "impact");
	match = book.Find("where is LinearAxis called from");
	ASSERT_TRUE(match);
	EXPECT_EQ(match->entry->id, "callers");
	EXPECT_EQ(match->subject, "linearaxis");
	EXPECT_FALSE(book.Find(""));

	// The team's book replaces a built-in shape by id and adds its own.
	Phrasebook team;
	team.Merge(Json::parse(R"({ "synonyms": { "bond": ["weld", "attach"] }, "entries": [
		{ "id": "nozzle", "patterns": ["which nozzle is {x}"], "slot": "text", "command": "search_symbols", "arguments": { "query": "{x}" } } ] })"), "team");
	match = team.Find("which nozzle is N3");
	ASSERT_TRUE(match);
	EXPECT_EQ(match->entry->source, "team");
	EXPECT_EQ(team.Synonyms().at("bond").size(), 2u);
}

TEST(RedSquirrelMeaningSearch, KeywordRequestsDropTheWordsThatCarryNoMeaning)
{
	const Phrasebook book;
	auto request = book.FindRequest("Get me the PR details for 1054 please");
	ASSERT_TRUE(request);
	EXPECT_EQ(request->object->id, "pr");
	EXPECT_EQ(request->subject, "1054");
	request = book.FindRequest("Please give me the details of User Story 1175.");
	ASSERT_TRUE(request);
	EXPECT_EQ(request->object->id, "story");
	EXPECT_EQ(request->subject, "1175");
	request = book.FindRequest("fetch branch feature/backend-timing-log");
	ASSERT_TRUE(request);
	EXPECT_EQ(request->object->id, "branch");
	EXPECT_EQ(request->subject, "feature/backend-timing-log");
	request = book.FindRequest("show me the file motion/Axis.cpp");
	ASSERT_TRUE(request);
	EXPECT_EQ(request->object->entry, "file");
	EXPECT_EQ(request->subject, "motion/axis.cpp");
	EXPECT_FALSE(book.FindRequest("where is homing reset handled"));
}

TEST(RedSquirrelMeaningSearch, CommandTextAndDataBothBecomeCards)
{
	const std::vector<MeaningCard> fromText = CardsFromCommand(nullptr,
		"# Derived\nllm_graph_input_embd  src/llama-graph.h:136\n# Symbols\nfunction path_str  ggml/src/ggml-backend-reg.cpp:95\n## README.md:3 Build\nBuild it.\n",
		"function");
	ASSERT_EQ(fromText.size(), 3u);
	EXPECT_EQ(fromText[0].group, "Derived");
	EXPECT_EQ(fromText[0].line, 136);
	EXPECT_EQ(fromText[1].kind, "function");
	EXPECT_EQ(fromText[1].title, "path_str");
	EXPECT_EQ(fromText[1].key, "symbol:path_str");
	EXPECT_EQ(fromText[2].kind, "doc");
	const std::vector<MeaningCard> fromData = CardsFromCommand(Json::parse(
		R"({ "Axis::Home": [ { "name": "main", "path": "app/main.cpp", "line": 2, "confidence": 0.55 } ] })"), "", "function");
	ASSERT_EQ(fromData.size(), 1u);
	EXPECT_EQ(fromData[0].group, "Axis::Home");
	EXPECT_NE(fromData[0].detail.find("uncertain, 55%"), std::string::npos);
}

namespace
{
	class MeaningTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_meaning";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "motion");
			std::filesystem::create_directories(folder / "repo" / "tests");
			std::ofstream(folder / "repo" / "motion" / "Axis.h", std::ios::binary)
				<< "class Axis { public: void ResetHoming(); void MoveAbsolute(double target); };\n";
			std::ofstream(folder / "repo" / "motion" / "Axis.cpp", std::ios::binary)
				<< "#include \"Axis.h\"\nvoid Axis::ResetHoming() {}\nvoid Axis::MoveAbsolute(double target) { ResetHoming(); }\n";
			std::ofstream(folder / "repo" / "tests" / "AxisTests.cpp", std::ios::binary)
				<< "#include \"../motion/Axis.h\"\nvoid TestHoming() { Axis axis; axis.ResetHoming(); }\n";
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore::Instance().Start(settings);
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			RSCore::Instance().Indexing().Start(repository.id);
			for (int attempt = 0; attempt < 200; ++attempt)
			{
				const IndexState state = RSCore::Instance().Indexing().State(repository.id);
				if (!state.running && state.lastRun)
					break;
				std::this_thread::sleep_for(std::chrono::milliseconds(25));
			}
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
	};
}

TEST_F(MeaningTest, QuestionsAreAnsweredFromTheIndexWithoutAModel)
{
	RSCore& core = RSCore::Instance();
	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	GraphQueries graph(core.GetDatabase(), 0.3);
	CommandRegistry registry({ repository.id, folder / "repo" }, nullptr);
	AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
	MeaningSearch meaning(core.GetDatabase(), registry, repository.id, folder / "repo");
	const Phrasebook book;

	MeaningAnswer answer = meaning.Answer("who calls ResetHoming", book);
	EXPECT_EQ(answer.entry, "callers");
	EXPECT_EQ(answer.subject, "Axis::ResetHoming");
	EXPECT_GE(answer.cards.size(), 2u);   // MoveAbsolute and the test
	EXPECT_NE(answer.summary.find("called by"), std::string::npos);
	EXPECT_EQ(answer.picture, "impact");
	EXPECT_FALSE(answer.next.empty());

	answer = meaning.Answer("tests for ResetHoming", book);
	ASSERT_EQ(answer.cards.size(), 1u);
	EXPECT_EQ(answer.cards[0].title, "TestHoming");

	// By meaning: neither "homing" nor "reset" is a whole name, yet ResetHoming is found first.
	answer = meaning.Answer("where is homing reset handled", book);
	EXPECT_EQ(answer.entry, "where_handled");
	ASSERT_FALSE(answer.cards.empty());
	EXPECT_EQ(answer.cards[0].title, "Axis::ResetHoming");
	bool hasFile = false;
	for (const MeaningCard& card : answer.cards)
		hasFile = hasFile || card.kind == "file";
	EXPECT_TRUE(hasFile);

	// A name nobody wrote: the closest one, said plainly.
	answer = meaning.Answer("who calls ResetHome", book);
	EXPECT_NE(answer.summary.find("closest"), std::string::npos);

	answer = meaning.Answer("zzqq wibble", book);
	EXPECT_FALSE(answer.understood);
}

TEST_F(MeaningTest, AnAnswerCarriesACardShapedByWhatItIsAbout)
{
	RSCore& core = RSCore::Instance();
	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	GraphQueries graph(core.GetDatabase(), 0.3);
	CommandRegistry registry({ repository.id, folder / "repo" }, nullptr);
	AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
	MeaningSearch meaning(core.GetDatabase(), registry, repository.id, folder / "repo");
	const Phrasebook book;

	// A one-line function: its line and where, nothing more.
	const MeaningAnswer answer = meaning.Answer("who calls ResetHoming", book);
	EXPECT_EQ(answer.card.layer, "line");
	EXPECT_EQ(answer.card.title, "Axis::ResetHoming");
	ASSERT_EQ(answer.card.code.size(), 1u);
	EXPECT_NE(answer.card.code[0].find("ResetHoming"), std::string::npos);
	EXPECT_EQ(answer.card.where, "motion/Axis.cpp:2");

	// A class: its members, and who uses it from outside.
	const AnswerCard axis = BuildAnswerCard(core.GetDatabase(), repository.id, folder / "repo", "symbol:Axis", 0.3);
	EXPECT_EQ(axis.layer, "class");
	bool hasMembers = false;
	for (const AnswerCardSection& section : axis.sections)
		hasMembers = hasMembers || (section.id == "members" && section.rows.size() == 2u);
	EXPECT_TRUE(hasMembers);

	// A file: the slice of its page; the same card back from JSON, and as Markdown for a brief.
	const AnswerCard file = BuildAnswerCard(core.GetDatabase(), repository.id, folder / "repo", "file:motion/Axis.cpp", 0.3);
	EXPECT_EQ(file.layer, "file");
	const AnswerCard back = AnswerCardFromJson(AnswerCardToJson(file));
	EXPECT_EQ(back.title, file.title);
	EXPECT_EQ(back.sections.size(), file.sections.size());
	EXPECT_NE(AnswerCardMarkdown(axis).find("Axis"), std::string::npos);
	EXPECT_EQ(MeaningAnswerFromJson(MeaningAnswerToJson(answer)).card.title, "Axis::ResetHoming");

	// Nothing known: no card.
	EXPECT_TRUE(BuildAnswerCard(core.GetDatabase(), repository.id, folder / "repo", "symbol:NoSuchName", 0.3).Empty());
	EXPECT_EQ(AnswerChoiceCard("Which one?", { { "A", "class", "symbol:A", -1.0 }, { "B", "file", "file:B", -1.0 } }).choices.size(), 2u);
}

TEST_F(MeaningTest, ACardCountsTestsApartAndSurvivesAnotherEncoding)
{
	// Ten lines, a Windows-1252 byte in its comment, called from a test and from code.
	std::ofstream(folder / "repo" / "motion" / "Long.cpp", std::ios::binary)
		<< "// Moves in steps (caf\xE9 style).\nint LongMove(int steps)\n{\n\tint done = 0;\n\twhile (done < steps)\n\t{\n\t\t++done;\n\t}\n\tdone += 1;\n\treturn done;\n}\n"
		   "int Driver() { return LongMove(4); }\n";
	std::ofstream(folder / "repo" / "tests" / "LongTests.cpp", std::ios::binary) << "int LongMove(int steps);\nvoid TestLongMove() { LongMove(3); }\n";
	RSCore& core = RSCore::Instance();
	core.Indexing().Start(repository.id);
	for (int attempt = 0; attempt < 200; ++attempt)
	{
		const IndexState state = core.Indexing().State(repository.id);
		if (!state.running && state.lastRun)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}
	const AnswerCard card = BuildAnswerCard(core.GetDatabase(), repository.id, folder / "repo", "symbol:LongMove", 0.3);
	EXPECT_EQ(card.layer, "function");
	for (const AnswerCardSection& section : card.sections)
	{
		if (section.id == "tests")
			EXPECT_EQ(section.rows.size() + static_cast<std::size_t>(section.more), 1u);
		if (section.id == "callers")
			for (const AnswerCardRow& row : section.rows)
				EXPECT_EQ(row.label.find("Test"), std::string::npos);
	}
	EXPECT_NO_THROW(AnswerCardToJson(card).dump());

	// A name with LIKE wildcards matches only itself.
	EXPECT_TRUE(BuildAnswerCard(core.GetDatabase(), repository.id, folder / "repo", "symbol:Long_ove", 0.3).Empty());
	EXPECT_EQ(Utf8Prefix("ab\xC3\xA9", 3), "ab");
	EXPECT_EQ(ValidUtf8("a\xE9"), "a\xEF\xBF\xBD");
}

TEST_F(MeaningTest, NamesThatDifferOnlyInWordsNotAskedAreOneFamilyCard)
{
	// Backends of one operation: a question without the backend's word cannot pick one, so they share a card.
	std::ofstream(folder / "repo" / "motion" / "Ops.cpp", std::ios::binary)
		<< "void ggml_softplus() {}\nvoid ggml_cl_softplus() {}\nvoid ggml_vk_softplus() {}\nvoid ggml_metal_softplus() {}\n"
		   "void ggml_relu() {}\nvoid softplus_table() {}\n";
	RSCore& core = RSCore::Instance();
	core.Indexing().Start(repository.id);
	for (int attempt = 0; attempt < 200; ++attempt)
	{
		const IndexState state = core.Indexing().State(repository.id);
		if (!state.running && state.lastRun)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}
	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	GraphQueries graph(core.GetDatabase(), 0.3);
	CommandRegistry registry({ repository.id, folder / "repo" }, nullptr);
	AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
	MeaningSearch meaning(core.GetDatabase(), registry, repository.id, folder / "repo");
	const Phrasebook book;

	const std::vector<MeaningCard> cards = meaning.Rank("ggml softplus", book, 5);
	ASSERT_FALSE(cards.empty());
	EXPECT_EQ(cards[0].title, "ggml_softplus");   // the name made of the asked words leads the family
	EXPECT_EQ(cards[0].variants.size(), 3u);      // cl, vk and metal
	EXPECT_NE(cards[0].detail.find("also "), std::string::npos);
	const auto isTitle = [&](const std::string& name)
	{ return std::any_of(cards.begin(), cards.end(), [&](const MeaningCard& card) { return card.title == name; }); };
	EXPECT_FALSE(isTitle("ggml_cl_softplus"));    // inside the family, not a card of its own
	EXPECT_TRUE(isTitle("softplus_table"));       // only one asked word: another family

	EXPECT_EQ(cards[0].familySize, 4u);
	EXPECT_EQ(cards[0].familyWords, (std::vector<std::string>{ "ggml", "softplu" }));   // the words as the search keeps them

	MeaningAnswer answer;
	answer.cards = cards;
	const MeaningAnswer back = MeaningAnswerFromJson(MeaningAnswerToJson(answer));
	EXPECT_EQ(back.cards[0].variants, cards[0].variants);
	EXPECT_EQ(back.cards[0].familySize, 4u);
	EXPECT_EQ(back.cards[0].familyWords, cards[0].familyWords);
}

TEST_F(MeaningTest, ABigFamilyCountsEveryNameAndListsTheClosestFirst)
{
	// More names than a card lists: it says how many, and the names holding more of the question's words come first.
	std::ofstream source(folder / "repo" / "motion" / "Draw.cpp", std::ios::binary);
	for (int index = 0; index < 40; ++index)
		source << "void DrawPanel" << index << "() {}\n";
	source << "void DrawOpenedFunction() {}\n";
	source.close();
	RSCore& core = RSCore::Instance();
	core.Indexing().Start(repository.id);
	for (int attempt = 0; attempt < 200; ++attempt)
	{
		const IndexState state = core.Indexing().State(repository.id);
		if (!state.running && state.lastRun)
			break;
		std::this_thread::sleep_for(std::chrono::milliseconds(25));
	}
	CodeSearch search(core.GetDatabase(), core.Files(), core.Symbols());
	GraphQueries graph(core.GetDatabase(), 0.3);
	CommandRegistry registry({ repository.id, folder / "repo" }, nullptr);
	AddCodeCommands(registry, { search, graph, core.Files(), core.Symbols(), repository.id, folder / "repo" });
	MeaningSearch meaning(core.GetDatabase(), registry, repository.id, folder / "repo");
	const Phrasebook book;

	const std::vector<MeaningCard> cards = meaning.Rank("draw functions logic", book, 5);
	ASSERT_FALSE(cards.empty());
	const MeaningCard& family = cards[0];
	EXPECT_EQ(family.familyWords, std::vector<std::string>{ "draw" });
	EXPECT_GE(family.familySize, 41u);
	EXPECT_EQ(family.variants.size(), 24u) << "the card stays short";
	const bool openedFirst = family.title == "DrawOpenedFunction" || (!family.variants.empty() && family.variants[0] == "DrawOpenedFunction");
	EXPECT_TRUE(openedFirst) << family.title << " · " << family.detail;
	EXPECT_NE(family.detail.find(" more"), std::string::npos) << family.detail;
}
