#include <gtest/gtest.h>

#include "RedSquirrelChartMath.h"

using namespace redsquirrel;

TEST(RedSquirrelChartMath, ShareIsThePartOfTheTotal)
{
	EXPECT_FLOAT_EQ(chart::Share(1, 4), 0.25f);
	EXPECT_FLOAT_EQ(chart::Share(9, 4), 1.0f);
	EXPECT_FLOAT_EQ(chart::Share(3, 0), 0.0f);
	EXPECT_FLOAT_EQ(chart::Share(-2, 4), 0.0f);
}

TEST(RedSquirrelChartMath, AxisTopIsTheNextRoundNumber)
{
	EXPECT_EQ(chart::NiceCeiling(0), 1);
	EXPECT_EQ(chart::NiceCeiling(1), 1);
	EXPECT_EQ(chart::NiceCeiling(2), 2);
	EXPECT_EQ(chart::NiceCeiling(3), 5);
	EXPECT_EQ(chart::NiceCeiling(7), 10);
	EXPECT_EQ(chart::NiceCeiling(604), 1000);
	EXPECT_EQ(chart::NiceCeiling(1200), 2000);
}

TEST(RedSquirrelChartMath, HeatAmountLiftsSmallValues)
{
	EXPECT_FLOAT_EQ(chart::HeatAmount(0, 9), 0.0f);
	EXPECT_FLOAT_EQ(chart::HeatAmount(9, 9), 1.0f);
	EXPECT_NEAR(chart::HeatAmount(1, 9), 0.3333f, 0.001f);
	EXPECT_FLOAT_EQ(chart::HeatAmount(20, 9), 1.0f);
	EXPECT_FLOAT_EQ(chart::HeatAmount(3, 0), 0.0f);
}

TEST(RedSquirrelChartMath, HeatRunsFromSlateToAmber)
{
	const Rgba quiet = chart::Heat(0.0f);
	const Rgba hot = chart::Heat(1.0f);
	EXPECT_NEAR(quiet.red, 0.137f, 0.001f);
	EXPECT_NEAR(hot.red, 0.941f, 0.001f);
	EXPECT_NEAR(hot.blue, 0.290f, 0.001f);
	EXPECT_NEAR(chart::Heat(-3.0f).red, quiet.red, 0.001f);
	EXPECT_NEAR(chart::Heat(7.0f).red, hot.red, 0.001f);
	// Warmer all the way: red never falls as the amount rises.
	float before = quiet.red;
	for (int step = 1; step <= 20; ++step)
	{
		const float red = chart::Heat(static_cast<float>(step) / 20.0f).red;
		EXPECT_GE(red, before - 0.0001f);
		before = red;
	}
}

TEST(RedSquirrelChartMath, SplitWidthsFillTheBarAndSkipNothing)
{
	const std::vector<float> widths = chart::SplitWidths({ 2, 0, 1, 1 }, 104.0f, 2.0f);
	ASSERT_EQ(widths.size(), 4u);
	EXPECT_FLOAT_EQ(widths[0], 50.0f);
	EXPECT_FLOAT_EQ(widths[1], 0.0f);
	EXPECT_FLOAT_EQ(widths[2], 25.0f);
	EXPECT_FLOAT_EQ(widths[0] + widths[2] + widths[3] + 2.0f * 2.0f, 104.0f);
	for (const float width : chart::SplitWidths({ 0, 0 }, 100.0f, 2.0f))
		EXPECT_FLOAT_EQ(width, 0.0f);
}
