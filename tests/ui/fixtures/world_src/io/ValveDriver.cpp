#include "ValveDriver.h"

namespace mach
{
// Switches the valve on.
void ValveDriver::Open()
{
	mOutput.Set(true);
	mOpen = true;
}

// Switches the valve off.
void ValveDriver::Close()
{
	mOutput.Set(false);
	mOpen = false;
}

// The commanded state.
bool ValveDriver::IsOpen() const
{
	return mOpen;
}

// True when the closed sensor answered.
bool ValveDriver::IsClosedConfirmed() const
{
	return mClosedSensor.Active();
}

// Called every cycle with the sensor input.
void ValveDriver::FeedClosedSensor(bool raw)
{
	mClosedSensor.Feed(raw);
}

// How often the valve switched.
int ValveDriver::SwitchCount() const
{
	return mOutput.SwitchCount();
}
}
