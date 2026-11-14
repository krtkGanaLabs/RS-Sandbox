// Tests of the io module
#include <gtest/gtest.h>
#include "../io/ValveCommand.h"
#include "../io/Gripper.h"
#include "../io/Sensor.h"

using namespace mach;

TEST(ValveCommand, OpensTheValve)
{
	ValveDriver valve;
	ValveCommand command;
	command.Attach(&valve);
	EXPECT_TRUE(command.Execute("open"));
	EXPECT_TRUE(valve.IsOpen());
}

TEST(ValveCommand, RefusesUnknownCommands)
{
	ValveDriver valve;
	ValveCommand command;
	command.Attach(&valve);
	EXPECT_FALSE(command.Execute("blow"));
}

TEST(Gripper, LostPartIsDetected)
{
	Gripper gripper;
	gripper.Grip();
	EXPECT_TRUE(gripper.Lost());
}

TEST(Sensor, StartsInactive)
{
	Sensor sensor;
	EXPECT_FALSE(sensor.Active());
}
