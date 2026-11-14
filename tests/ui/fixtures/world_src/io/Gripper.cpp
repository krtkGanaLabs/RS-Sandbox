#include "Gripper.h"

namespace mach
{
// Switches the vacuum on.
void Gripper::Grip()
{
	mVacuum.Set(true);
	mHolding = true;
}

// Switches the vacuum off.
void Gripper::Release()
{
	mVacuum.Set(false);
	mHolding = false;
}

// True when the part sensor sees a part.
bool Gripper::HasPart() const
{
	return mPartSensor.Active();
}

// The commanded state.
bool Gripper::IsHolding() const
{
	return mHolding;
}

// Called every cycle.
void Gripper::FeedPartSensor(bool raw)
{
	mPartSensor.Feed(raw);
}

// True when the gripper holds but sees no part.
bool Gripper::Lost() const
{
	return (mHolding && !HasPart());
}
}
