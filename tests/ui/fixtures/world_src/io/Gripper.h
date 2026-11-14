#pragma once
//
// A vacuum gripper with a part sensor.
// Module: io
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "DigitalOutput.h"
#include "Sensor.h"

namespace mach
{
class Gripper
{
public:
	// Switches the vacuum on.
	void Grip();
	// Switches the vacuum off.
	void Release();
	// True when the part sensor sees a part.
	bool HasPart() const;
	// The commanded state.
	bool IsHolding() const;
	// Called every cycle.
	void FeedPartSensor(bool raw);
	// True when the gripper holds but sees no part.
	bool Lost() const;

private:
	DigitalOutput mVacuum;
	Sensor mPartSensor;
	bool mHolding = false;
};
}
