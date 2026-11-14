#pragma once
//
// A digital input with a debounce time.
// Module: io
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "../common/Timer.h"

namespace mach
{
class Sensor
{
public:
	// Changes shorter than this are ignored.
	void SetDebounce(double seconds);
	// Called every cycle with the raw input.
	void Feed(bool raw);
	// The debounced state.
	bool Active() const;
	// The raw state.
	bool RawActive() const;
	// The debounce time.
	double Debounce() const;
	// Name of the sensor.
	void SetName(const std::string& name);

private:
	std::string mName;
	bool mRaw = false;
	bool mStable = false;
	double mDebounce = 0.02;
	Timer mChanged;
};
}
