#pragma once
//
// Reference run of one axis.
// Module: motion
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <vector>
#include "AxisController.h"
#include "../common/Timer.h"

namespace mach
{
class Homing
{
public:
	// The axis to home.
	void Attach(AxisController* axis);
	// Seconds before the homing fails.
	void SetTimeout(double seconds);
	// Starts the homing run.
	void Start();
	// Called every cycle; true when the homing is done.
	bool Poll(bool referenceSensor);
	// True when the homing took too long.
	bool TimedOut() const;

private:
	AxisController* mAxis = nullptr;
	double mTimeout = 10.0;
	Timer mTimer;
};
}
