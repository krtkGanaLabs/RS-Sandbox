#include "ProcessFlow.h"

namespace mach
{
// Where the flow writes its messages.
void ProcessFlow::SetLog(Logger* log)
{
	mLog = log;
}

// Appends a step.
void ProcessFlow::AddStep(Step step)
{
	mSteps.push_back(std::move(step));
}

// Runs all steps; stops at the first failed step.
bool ProcessFlow::RunCycle()
{
	mCurrent = 0;
	while (mCurrent < mSteps.size())
	{
		const StepResult result = mSteps[mCurrent].Run();
		if (!result.Ok())
		{
			if (mLog)
				mLog->Error(mSteps[mCurrent].Name() + " " + result.Describe());
			return false;
		}
		++mCurrent;
	}
	return true;
}

// Index of the running or failed step.
std::size_t ProcessFlow::CurrentIndex() const
{
	return mCurrent;
}

// Number of steps.
std::size_t ProcessFlow::StepCount() const
{
	return mSteps.size();
}

// Removes all steps.
void ProcessFlow::Clear()
{
	mSteps.clear();
	mCurrent = 0;
}
}
