#pragma once
//
// One simulated axis with limits and a speed profile.
// Module: motion
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "Limits.h"
#include "Profile.h"
#include "../common/Logger.h"

namespace mach
{
class AxisController
{
public:
	// Name, limits and log of the axis.
	void Configure(const std::string& name, const Limits& limits, Logger* log);
	// Starts an absolute move; false when the target is outside the range.
	bool MoveTo(double target);
	// Advances the simulated drive.
	void Step(double seconds);
	// Called by the homing when the reference is known.
	void SetHomed(bool homed);
	// True when the target is reached.
	bool InPosition() const;
	// Current position in millimetres.
	double Position() const;
	// True after a successful homing.
	bool IsHomed() const;

private:
	std::string mName;
	double mPosition = 0.0;
	double mTarget = 0.0;
	bool mHomed = false;
	Limits mLimits;
	Profile mProfile;
	Logger* mLog = nullptr;
};
}
