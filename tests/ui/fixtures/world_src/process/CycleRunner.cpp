#include "CycleRunner.h"

namespace mach
{
// The flow to run.
void CycleRunner::Attach(ProcessFlow* flow)
{
	mFlow = flow;
}

// Runs one cycle and counts it.
bool CycleRunner::RunOnce()
{
	if (!mFlow)
		return false;
	mTimer.Restart();
	const bool ok = mFlow->RunCycle();
	++mCycles;
	if (!ok)
		++mFailures;
	return ok;
}

// Number of cycles run.
int CycleRunner::Cycles() const
{
	return mCycles;
}

// Number of failed cycles.
int CycleRunner::Failures() const
{
	return mFailures;
}

// Seconds the last cycle took.
double CycleRunner::LastDuration() const
{
	return mTimer.ElapsedSeconds();
}

// Share of failed cycles.
double CycleRunner::FailureRate() const
{
	return (mCycles == 0 ? 0.0 : static_cast<double>(mFailures) / mCycles);
}
}
