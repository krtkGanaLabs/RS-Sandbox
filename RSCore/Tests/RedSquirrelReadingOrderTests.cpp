#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "RedSquirrelReadingOrder.h"

using namespace redsquirrel;

TEST(RedSquirrelReadingOrder, TestsToolingAndTheRootAreNotMainParts)
{
	EXPECT_TRUE(TourMain("core", "library"));
	EXPECT_TRUE(TourMain("app", "40 files \xC2\xB7 program"));
	EXPECT_FALSE(TourMain("tests", "tests"));
	EXPECT_FALSE(TourMain("scripts", "3 files \xC2\xB7 tooling"));
	EXPECT_FALSE(TourMain(".", "library"));
	EXPECT_FALSE(TourMain("", "library"));
}

TEST(RedSquirrelReadingOrder, TheTourTakesMainPartsFirstAndKeepsTheirOrder)
{
	const std::vector<TourCandidate> parts = { { "core", true }, { "tests", false }, { "axis", true }, { "tools", false }, { "app", true } };
	const std::vector<std::size_t> steps = SelectTourSteps(parts);
	ASSERT_EQ(steps.size(), 3u);
	EXPECT_EQ(steps[0], 0u);
	EXPECT_EQ(steps[1], 2u);
	EXPECT_EQ(steps[2], 4u);
}

TEST(RedSquirrelReadingOrder, AFewMainPartsAreFilledUpToThreeWithTheRest)
{
	const std::vector<TourCandidate> parts = { { "core", true }, { "tests", false }, { "tools", false }, { "docs", false } };
	const std::vector<std::size_t> steps = SelectTourSteps(parts);
	ASSERT_EQ(steps.size(), 3u);
	EXPECT_EQ(steps[0], 0u);
	EXPECT_EQ(steps[1], 1u);
	EXPECT_EQ(steps[2], 2u);
}

TEST(RedSquirrelReadingOrder, TheTourIsNeverEmptyWhenThereIsAPart)
{
	EXPECT_TRUE(SelectTourSteps({}).empty());
	const std::vector<std::size_t> steps = SelectTourSteps({ { "only", false } });
	ASSERT_EQ(steps.size(), 1u);
	EXPECT_EQ(steps[0], 0u);
}

TEST(RedSquirrelReadingOrder, TheTourStopsAtTheMostSteps)
{
	std::vector<TourCandidate> parts;
	for (int index = 0; index < 20; ++index)
		parts.push_back({ "m" + std::to_string(index), true });
	EXPECT_EQ(SelectTourSteps(parts, 12).size(), 12u);
}

TEST(RedSquirrelReadingOrder, NeighboursAreTheItemsAroundOne)
{
	const std::vector<std::string> names = { "a", "b", "c" };
	ReadingNeighbours middle = NeighboursOf(names, "b");
	EXPECT_EQ(middle.previous, 0u);
	EXPECT_EQ(middle.next, 2u);
	ReadingNeighbours first = NeighboursOf(names, "a");
	EXPECT_EQ(first.previous, 3u);   // none: names.size()
	EXPECT_EQ(first.next, 1u);
	ReadingNeighbours last = NeighboursOf(names, "c");
	EXPECT_EQ(last.next, 3u);
	ReadingNeighbours unknown = NeighboursOf(names, "z");
	EXPECT_EQ(unknown.previous, 3u);
	EXPECT_EQ(unknown.next, 3u);
}
