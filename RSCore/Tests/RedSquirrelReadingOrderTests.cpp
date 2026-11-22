#include <algorithm>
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

namespace
{
	// A small synthetic repository: app uses core and ui, both use base; lonely is used by nothing; zeta and alpha tie.
	struct Synthetic
	{
		std::vector<std::string> names = { "alpha", "app", "base", "core", "lonely", "ui", "zeta" };
		std::vector<ReadingNode> nodes;
		Synthetic()
		{
			const auto at = [this](const std::string& name) { return static_cast<std::size_t>(std::find(names.begin(), names.end(), name) - names.begin()); };
			const std::vector<std::pair<std::size_t, std::size_t>> edges = { { at("app"), at("core") }, { at("app"), at("ui") }, { at("core"), at("base") }, { at("ui"), at("base") } };
			const std::vector<int> depth = DepthsFrom(names.size(), edges, { at("app") });
			const std::vector<int> leaned = { 0, 0, 2, 1, 0, 1, 0 };
			const std::vector<int> size = { 4, 9, 6, 30, 4, 12, 4 };
			for (std::size_t index = 0; index < names.size(); ++index)
				nodes.push_back({ names[index], names[index] == "app", depth[index], leaned[index], size[index] });
		}
		std::vector<std::string> Ordered() const
		{
			std::vector<std::string> ordered;
			for (const std::size_t index : ReadingOrder(nodes))
				ordered.push_back(names[index]);
			return ordered;
		}
	};
}

TEST(RedSquirrelReadingOrder, DepthsCountStepsFromTheNearestEntry)
{
	const std::vector<int> depth = DepthsFrom(4, { { 0, 1 }, { 1, 2 }, { 0, 2 } }, { 0 });
	EXPECT_EQ(depth[0], 0);
	EXPECT_EQ(depth[1], 1);
	EXPECT_EQ(depth[2], 1);   // the short way counts
	EXPECT_EQ(depth[3], -1);
}

TEST(RedSquirrelReadingOrder, EntryPointsComeFirstThenDepthThenWhatIsLeanedOnThenSize)
{
	const Synthetic repository;
	const std::vector<std::string> ordered = repository.Ordered();
	const std::vector<std::string> expected = { "app", "core", "ui", "base", "alpha", "lonely", "zeta" };
	// core and ui are both one step from app: core is leaned on as much (1) but is bigger; base is two steps away;
	// the unreached three follow, equal ones in the order given.
	ASSERT_EQ(ordered.size(), expected.size());
	for (std::size_t index = 0; index < expected.size(); ++index)
		EXPECT_EQ(ordered[index], expected[index]);
}

TEST(RedSquirrelReadingOrder, TheTourTheMapAndNextPreviousReadOneList)
{
	const Synthetic repository;
	const std::vector<std::string> ordered = repository.Ordered();   // the module map and the overview's cards
	std::vector<TourCandidate> candidates;
	for (const std::string& name : ordered)
		candidates.push_back({ name, name != "lonely" });
	std::vector<std::string> tour;   // what the walkthrough visits
	for (const std::size_t step : SelectTourSteps(candidates))
		tour.push_back(ordered[step]);
	ASSERT_EQ(tour.size(), 6u);
	for (std::size_t index = 0; index < tour.size(); ++index)
	{
		// the module pages' Next and Previous are the tour's neighbours
		const ReadingNeighbours around = NeighboursOf(tour, tour[index]);
		EXPECT_EQ(around.previous < tour.size() ? tour[around.previous] : std::string(), index == 0 ? std::string() : tour[index - 1]);
		EXPECT_EQ(around.next < tour.size() ? tour[around.next] : std::string(), index + 1 == tour.size() ? std::string() : tour[index + 1]);
	}
	EXPECT_EQ(tour.front(), "app");
}

TEST(RedSquirrelReadingOrder, EntryPointNamesAreTheProgramsMains)
{
	EXPECT_TRUE(IsEntryPointName("main"));
	EXPECT_TRUE(IsEntryPointName("app::wWinMain"));
	EXPECT_FALSE(IsEntryPointName("maintain"));
	EXPECT_FALSE(IsEntryPointName("Engine::run"));
}
