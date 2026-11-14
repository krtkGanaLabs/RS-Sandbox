#pragma once
//
// Runs a flow again and again and keeps the counters.
// Module: process
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <chrono>
#include "ProcessFlow.h"
#include "../common/Timer.h"

namespace mach
{
class CycleRunner
{
public:
	// The flow to run.
	void Attach(ProcessFlow* flow);
	// Runs one cycle and counts it.
	bool RunOnce();
	// Number of cycles run.
	int Cycles() const;
	// Number of failed cycles.
	int Failures() const;
	// Seconds the last cycle took.
	double LastDuration() const;
	// Share of failed cycles.
	double FailureRate() const;

private:
	ProcessFlow* mFlow = nullptr;
	int mCycles = 0;
	int mFailures = 0;
	Timer mTimer;
};
}
