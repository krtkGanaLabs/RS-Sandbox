#include "Homing.h"

namespace mach
{
// The axis to home.
void Homing::Attach(AxisController* axis)
{
	mAxis = axis;
}

// Seconds before the homing fails.
void Homing::SetTimeout(double seconds)
{
	mTimeout = seconds;
}

// Starts the homing run.
void Homing::Start()
{
	mTimer.Restart();
}

// Called every cycle; true when the homing is done.
bool Homing::Poll(bool referenceSensor)
{
	if (!mAxis)
		return false;
	if (referenceSensor)
	{
		mAxis->SetHomed(true);
		return true;
	}
	return false;
}

// True when the homing took too long.
bool Homing::TimedOut() const
{
	return mTimer.Expired(mTimeout);
}
}
