// Tests of the motion module
#include <gtest/gtest.h>
#include "../motion/AxisController.h"
#include "../motion/MultiAxis.h"
#include "../motion/Homing.h"
#include "../motion/Profile.h"

using namespace mach;

TEST(AxisController, RefusesMoveBeforeHoming)
{
	AxisController axis;
	axis.Configure("x", Limits(), nullptr);
	EXPECT_FALSE(axis.MoveTo(10.0));
}

TEST(AxisController, ReachesTarget)
{
	AxisController axis;
	axis.Configure("x", Limits(), nullptr);
	axis.SetHomed(true);
	ASSERT_TRUE(axis.MoveTo(20.0));
	for (int tick = 0; tick < 100; ++tick)
		axis.Step(0.1);
	EXPECT_TRUE(axis.InPosition());
	EXPECT_DOUBLE_EQ(axis.Position(), 20.0);
}

TEST(AxisController, RefusesTargetOutsideTheRange)
{
	AxisController axis;
	axis.Configure("x", Limits(), nullptr);
	axis.SetHomed(true);
	EXPECT_FALSE(axis.MoveTo(500.0));
}

TEST(MultiAxis, MovesAllAxes)
{
	AxisController first;
	AxisController second;
	first.Configure("x", Limits(), nullptr);
	second.Configure("y", Limits(), nullptr);
	first.SetHomed(true);
	second.SetHomed(true);
	MultiAxis group;
	group.Add(&first);
	group.Add(&second);
	ASSERT_TRUE(group.MoveAllTo({ 5.0, 6.0 }));
	for (int tick = 0; tick < 50; ++tick)
		group.Step(0.1);
	EXPECT_TRUE(group.AllInPosition());
}

TEST(MultiAxis, RejectsWrongTargetCount)
{
	MultiAxis group;
	AxisController axis;
	group.Add(&axis);
	EXPECT_FALSE(group.MoveAllTo({ 1.0, 2.0 }));
}

TEST(Homing, FinishesOnTheReferenceSensor)
{
	AxisController axis;
	axis.Configure("x", Limits(), nullptr);
	Homing homing;
	homing.Attach(&axis);
	homing.Start();
	EXPECT_FALSE(homing.Poll(false));
	EXPECT_TRUE(homing.Poll(true));
	EXPECT_TRUE(axis.IsHomed());
}

TEST(Profile, ShortMoveIsFasterThanLongMove)
{
	Profile profile;
	EXPECT_LT(profile.Duration(1.0), profile.Duration(100.0));
}
