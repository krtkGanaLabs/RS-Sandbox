#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "RedSquirrelAtlasRules.h"

using namespace redsquirrel;

TEST(RedSquirrelAtlasRules, OnlyAOneFileModuleFoldsIntoItsFile)
{
	EXPECT_FALSE(ModuleFoldsIntoFile(0));
	EXPECT_TRUE(ModuleFoldsIntoFile(1));
	EXPECT_FALSE(ModuleFoldsIntoFile(2));
}

TEST(RedSquirrelAtlasRules, SmallFunctionsAreShortAndLittleCalled)
{
	EXPECT_TRUE(IsSmallFunction(5, 1));
	EXPECT_FALSE(IsSmallFunction(6, 0));
	EXPECT_FALSE(IsSmallFunction(3, 2));
}

TEST(RedSquirrelAtlasRules, ASectionNeedsRowsOrLeftOutRows)
{
	AtlasSection section;
	EXPECT_FALSE(SectionHasContent(section));
	section.hidden = 2;
	EXPECT_TRUE(SectionHasContent(section));
	section.hidden = 0;
	section.rows.push_back({ "file", "a.h", "a.h", "", "", "a.h", 0 });
	EXPECT_TRUE(SectionHasContent(section));
}

TEST(RedSquirrelAtlasRules, ASentenceThatOnlyRepeatsTheNameSaysNothing)
{
	EXPECT_TRUE(SentenceRepeatsName("Path str", "fs::path_str"));
	EXPECT_TRUE(SentenceRepeatsName("", "x"));
	EXPECT_FALSE(SentenceRepeatsName("Joins two paths.", "fs::path_str"));
}

TEST(RedSquirrelAtlasRules, TheHonestLineUsesOnlyKnownFacts)
{
	AtlasHonestFacts facts;
	EXPECT_EQ(HonestLine(facts), "");
	facts.functions = 3;
	facts.callers = { "Run", "Main" };
	facts.changedSubject = "fix(axis): clear";
	facts.changedWhen = "2 days ago";
	EXPECT_EQ(HonestLine(facts), "3 functions, called from `Run` and `Main`; changed last in \"fix(axis): clear\", 2 days ago.");
	facts.callers = { "A", "B", "C", "D" };
	facts.changedSubject.clear();
	EXPECT_EQ(HonestLine(facts), "3 functions, called from `A`, `B` and 2 more.");
	AtlasHonestFacts lines;
	lines.lines = 1;
	EXPECT_EQ(HonestLine(lines), "1 line.");
}

TEST(RedSquirrelAtlasRules, CountsLeaveZeroOut)
{
	EXPECT_EQ(CountsLine({ { 2, { "file", "files" } }, { 0, { "class", "classes" } }, { 1, { "function", "functions" } } }),
		"2 files \xC2\xB7 1 function");
	EXPECT_EQ(CountsLine({ { 0, { "class", "classes" } } }), "");
}

TEST(RedSquirrelAtlasRules, TidyTakesEmptyCardsOutAndKeepsTheirNotes)
{
	AtlasPage page;
	page.name = "Widget";
	page.sections.push_back({ "used_by", "Who uses it", "Nothing outside it calls into it.", {}, 0, "" });
	AtlasSection inside{ "inside", "Inside", "", {}, 0, "" };
	inside.rows.push_back({ "symbol", "Widget", "Widget", "class", "", "w.h", 3 });
	page.sections.push_back(inside);
	page.sections.push_back({ "uses", "What it uses", "", {}, 0, "" });
	AtlasHonestFacts facts;
	facts.classes = 1;
	TidyPage(page, facts);
	ASSERT_EQ(page.sections.size(), 1u);
	EXPECT_EQ(page.sections[0].id, "inside");
	ASSERT_EQ(page.quiet.size(), 1u);
	EXPECT_EQ(page.quiet[0], "Nothing outside it calls into it.");
	ASSERT_EQ(page.sentences.size(), 1u);   // no sentence of its own: the honest line stands in
	EXPECT_EQ(page.sentences[0], "1 class.");
}
