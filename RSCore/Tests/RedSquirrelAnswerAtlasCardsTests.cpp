#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelAnswerAtlasCards.h"

using namespace redsquirrel;

namespace
{
	AnswerCard FunctionCard(const std::string& name, const std::string& path, int callers, int callees)
	{
		AnswerCard card;
		card.layer = "function";
		card.kind = "function";
		card.title = name;
		card.key = "symbol:" + name;
		card.relPath = path;
		card.line = 12;
		card.where = path + ":12 \xC2\xB7 6 lines";
		card.purpose = "Moves the axis to its home position. Then it waits.";
		AnswerCardSection callerSection;
		callerSection.id = "callers";
		callerSection.rows.resize(static_cast<std::size_t>(callers));
		AnswerCardSection calleeSection;
		calleeSection.id = "callees";
		calleeSection.rows.resize(1);
		calleeSection.more = callees - 1;
		card.sections = { callerSection, calleeSection };
		return card;
	}

	// An index that knows a few names.
	std::function<AnswerCard(const std::string&)> FakeIndex(std::vector<std::string>* asked = nullptr)
	{
		return [asked](const std::string& key) -> AnswerCard
		{
			if (asked != nullptr)
				asked->push_back(key);
			static const std::map<std::string, AnswerCard> known = {
				{ "symbol:Axis::Home", FunctionCard("Axis::Home", "motion/Axis.cpp", 3, 4) },
				{ "symbol:Axis::Move", FunctionCard("Axis::Move", "motion/Axis.cpp", 5, 2) },
				{ "symbol:Axis::Stop", FunctionCard("Axis::Stop", "motion/Axis.cpp", 1, 1) },
				{ "symbol:Axis::Reset", FunctionCard("Axis::Reset", "motion/Axis.cpp", 0, 0) },
				{ "symbol:Axis::Park", FunctionCard("Axis::Park", "motion/Axis.cpp", 0, 0) } };
			const auto found = known.find(key);
			if (found != known.end())
				return found->second;
			if (key == "file:motion/Axis.cpp")
			{
				AnswerCard file;
				file.layer = "file";
				file.kind = "file";
				file.title = "motion/Axis.cpp";
				file.key = key;
				file.relPath = "motion/Axis.cpp";
				return file;
			}
			if (key == "symbol:Ambiguous")
				return AnswerChoiceCard("Ambiguous", {});
			return {};
		};
	}
}

TEST(AnswerAtlasCards, KeysAreWrittenOneWay)
{
	EXPECT_EQ(NormalizeAnswerCardKey("Axis::Home()"), "symbol:Axis::Home");
	EXPECT_EQ(NormalizeAnswerCardKey("  symbol:Axis::Home "), "symbol:Axis::Home");
	EXPECT_EQ(NormalizeAnswerCardKey("motion\\Axis.cpp"), "file:motion/Axis.cpp");
	EXPECT_EQ(NormalizeAnswerCardKey("Axis.cpp"), "file:Axis.cpp");
	EXPECT_EQ(NormalizeAnswerCardKey("module:motion"), "module:motion");
	EXPECT_EQ(NormalizeAnswerCardKey("not a name"), "");
	EXPECT_EQ(NormalizeAnswerCardKey("a+b"), "");
	EXPECT_EQ(NormalizeAnswerCardKey(""), "");
}

TEST(AnswerAtlasCards, CandidatesFollowTheTextThenTheCitedFilesAndSkipCodeBlocks)
{
	const std::string text = "Call `Axis::Move()` after `Axis::Home`; see `motion/Axis.cpp`.\n```cpp\n`ignored`\nAxis::Stop();\n```\nThen `Axis::Home` again and `two words`.";
	const std::vector<std::string> keys = AnswerCandidateKeys(text, { "motion/Axis.cpp", "other/File.h" });
	EXPECT_EQ(keys, (std::vector<std::string>{ "symbol:Axis::Move", "symbol:Axis::Home", "file:motion/Axis.cpp", "symbol:Axis::Home", "file:motion/Axis.cpp", "file:other/File.h" }));
}

TEST(AnswerAtlasCards, PickingDedupesKeepsTheOrderSkipsUnknownAndStopsAtTheMaximum)
{
	std::vector<std::string> asked;
	const std::vector<AtlasMiniCard> cards = PickAnswerCards({ "Axis::Move()", "Nowhere::Known", "symbol:Axis::Move", "Axis::Home", "Ambiguous", "motion/Axis.cpp", "Axis::Stop", "Axis::Reset" },
		FakeIndex(&asked), 4);
	ASSERT_EQ(cards.size(), 4u);
	EXPECT_EQ(cards[0].key, "symbol:Axis::Move");
	EXPECT_EQ(cards[1].key, "symbol:Axis::Home");
	EXPECT_EQ(cards[2].key, "file:motion/Axis.cpp");
	EXPECT_EQ(cards[3].key, "symbol:Axis::Stop");
	// A repeat is not asked twice, and nothing is asked once the maximum is reached.
	EXPECT_EQ(std::count(asked.begin(), asked.end(), "symbol:Axis::Move"), 1);
	EXPECT_EQ(std::count(asked.begin(), asked.end(), "symbol:Axis::Reset"), 0);
}

TEST(AnswerAtlasCards, OnlyUnknownNamesGiveNoCardsAndZeroMaximumGivesNone)
{
	EXPECT_TRUE(PickAnswerCards({ "Nowhere", "Ambiguous", "two words", "" }, FakeIndex()).empty());
	EXPECT_TRUE(PickAnswerCards({ "Axis::Home" }, FakeIndex(), 0).empty());
	EXPECT_TRUE(PickAnswerCards({}, FakeIndex()).empty());
}

TEST(AnswerAtlasCards, TheMiniCardKeepsNameWhereFactAndCounts)
{
	const std::vector<AtlasMiniCard> cards = PickAnswerCards({ "Axis::Home", "motion/Axis.cpp" }, FakeIndex());
	ASSERT_EQ(cards.size(), 2u);
	EXPECT_EQ(cards[0].title, "Axis::Home");
	EXPECT_EQ(cards[0].kind, "function");
	EXPECT_EQ(cards[0].relPath, "motion/Axis.cpp");
	EXPECT_EQ(cards[0].line, 12);
	EXPECT_EQ(cards[0].fact, "Moves the axis to its home position.");
	EXPECT_EQ(cards[0].callers, 3);
	EXPECT_EQ(cards[0].callees, 4);
	EXPECT_EQ(cards[1].callers, -1);   // a file has no callers list
	EXPECT_EQ(cards[1].where, "motion/Axis.cpp");
}

TEST(AnswerAtlasCards, TwoSpellingsOfOnePageGiveOneCard)
{
	const auto index = [](const std::string& key) -> AnswerCard
	{
		AnswerCard card = FunctionCard("Axis::Home", "motion/Axis.cpp", 1, 1);
		if (key == "symbol:Home")
			return card;   // the short name leads to the same page
		return (key == "symbol:Axis::Home" ? card : AnswerCard());
	};
	EXPECT_EQ(PickAnswerCards({ "Home", "Axis::Home" }, index).size(), 1u);
}

TEST(AnswerAtlasCards, MeaningAnswerKeysSkipQuestionsAndTheCardAlreadyDrawn)
{
	MeaningAnswer answer;
	answer.card.layer = "function";
	answer.card.key = "symbol:Axis::Home";
	MeaningCard drawn;
	drawn.key = "symbol:Axis::Home";
	MeaningCard question;
	question.key = "ask:who calls it";
	question.kind = "question";
	MeaningCard other;
	other.key = "symbol:Axis::Move";
	MeaningCard noKey;
	answer.cards = { drawn, question, noKey, other };
	EXPECT_EQ(MeaningCandidateKeys(answer), (std::vector<std::string>{ "symbol:Axis::Move" }));
}

TEST(AnswerAtlasCards, CardsSurviveJson)
{
	const std::vector<AtlasMiniCard> cards = PickAnswerCards({ "Axis::Home", "motion/Axis.cpp" }, FakeIndex());
	const std::vector<AtlasMiniCard> back = AtlasMiniCardsFromJson(Json::parse(AtlasMiniCardsToJson(cards).dump()));
	ASSERT_EQ(back.size(), cards.size());
	EXPECT_EQ(back[0].key, cards[0].key);
	EXPECT_EQ(back[0].callers, 3);
	EXPECT_EQ(back[1].callers, -1);
	EXPECT_TRUE(AtlasMiniCardsFromJson(Json::parse("{}")).empty());
}
