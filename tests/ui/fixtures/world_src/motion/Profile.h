#pragma once
//
// Trapezoid speed profile of a move.
// Module: motion
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <cmath>
#include "Limits.h"

namespace mach
{
class Profile
{
public:
	// The limits the profile has to respect.
	void SetLimits(const Limits& limits);
	// Acceleration in millimetres per second squared.
	void SetAcceleration(double acceleration);
	// Cruise speed, reduced to the limit.
	double CruiseSpeed() const;
	// Seconds to reach the cruise speed.
	double RampTime() const;
	// Seconds a move of the distance takes.
	double Duration(double distance) const;

private:
	double mAcceleration = 500.0;
	double mCruiseSpeed = 40.0;
	Limits mLimits;
};
}
