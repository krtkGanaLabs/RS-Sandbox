#pragma once
//
// A pneumatic valve with a closed sensor.
// Module: io
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "DigitalOutput.h"
#include "Sensor.h"

namespace mach
{
class ValveDriver
{
public:
	// Switches the valve on.
	void Open();
	// Switches the valve off.
	void Close();
	// The commanded state.
	bool IsOpen() const;
	// True when the closed sensor answered.
	bool IsClosedConfirmed() const;
	// Called every cycle with the sensor input.
	void FeedClosedSensor(bool raw);
	// How often the valve switched.
	int SwitchCount() const;

private:
	DigitalOutput mOutput;
	Sensor mClosedSensor;
	bool mOpen = false;
};
}
