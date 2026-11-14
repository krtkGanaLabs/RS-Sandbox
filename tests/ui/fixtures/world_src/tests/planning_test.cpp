// Tests of the planning module
#include <gtest/gtest.h>
#include "../planning/PathPlanner.h"

using namespace mach;

TEST(PathPlanner, FindsAStraightRoute)
{
	Grid grid;
	grid.Resize(5, 1);
	PathPlanner planner;
	planner.SetGrid(&grid);
	const Route route = planner.Plan(0, 4);
	EXPECT_EQ(route.Length(), 5u);
}

TEST(PathPlanner, GoesAroundABlockedCell)
{
	Grid grid;
	grid.Resize(3, 3);
	grid.Block(1, 1);
	PathPlanner planner;
	planner.SetGrid(&grid);
	EXPECT_EQ(planner.Cost(0, 8), 4);
}

TEST(PathPlanner, NoRouteWhenBlocked)
{
	Grid grid;
	grid.Resize(3, 1);
	grid.Block(1, 0);
	PathPlanner planner;
	planner.SetGrid(&grid);
	EXPECT_TRUE(planner.Plan(0, 2).Empty());
}

TEST(Collision, SegmentCrossesABlockedCell)
{
	Grid grid;
	grid.Resize(4, 1);
	grid.Block(2, 0);
	Collision collision;
	EXPECT_FALSE(collision.SegmentFree(grid, 0, 0, 3, 0));
}
