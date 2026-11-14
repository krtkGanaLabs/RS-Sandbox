#include "Profile.h"

namespace mach
{
// The limits the profile has to respect.
void Profile::SetLimits(const Limits& limits)
{
	mLimits = limits;
}

// Acceleration in millimetres per second squared.
void Profile::SetAcceleration(double acceleration)
{
	mAcceleration = acceleration;
}

// Cruise speed, reduced to the limit.
double Profile::CruiseSpeed() const
{
	return (mCruiseSpeed < mLimits.MaxSpeed() ? mCruiseSpeed : mLimits.MaxSpeed());
}

// Seconds to reach the cruise speed.
double Profile::RampTime() const
{
	return (CruiseSpeed() / mAcceleration);
}

// Seconds a move of the distance takes.
double Profile::Duration(double distance) const
{
	const double ramp = RampTime();
	const double rampDistance = 0.5 * mAcceleration * ramp * ramp;
	const double length = std::fabs(distance);
	if (length <= 2.0 * rampDistance)
		return (2.0 * std::sqrt(length / mAcceleration));
	return (2.0 * ramp + (length - 2.0 * rampDistance) / CruiseSpeed());
}
}
