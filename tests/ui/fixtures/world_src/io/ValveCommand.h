#pragma once
//
// Open and Close commands for a valve.
// Module: io
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>
#include "ValveDriver.h"
#include "../common/Timer.h"

namespace mach
{
class ValveCommand
{
public:
	// The valve to command.
	void Attach(ValveDriver* valve);
	// Runs 'open' or 'close'; false for any other command.
	bool Execute(const std::string& command);
	// True when the closed sensor answered in time.
	bool WaitForClosed();
	// True when the sensor did not answer in time.
	bool TimedOut() const;
	// Time the closed sensor may take.
	void SetTimeout(double seconds);

private:
	ValveDriver* mValve = nullptr;
	double mTimeout = 2.0;
	Timer mTimer;
};
}
