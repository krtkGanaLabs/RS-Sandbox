#pragma once
//
// Runs the steps of a recipe in order.
// Module: process
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <vector>
#include "Step.h"
#include "Recipe.h"
#include "../common/Logger.h"

namespace mach
{
class ProcessFlow
{
public:
	// Where the flow writes its messages.
	void SetLog(Logger* log);
	// Appends a step.
	void AddStep(Step step);
	// Runs all steps; stops at the first failed step.
	bool RunCycle();
	// Index of the running or failed step.
	std::size_t CurrentIndex() const;
	// Number of steps.
	std::size_t StepCount() const;
	// Removes all steps.
	void Clear();

private:
	std::vector<Step> mSteps;
	std::size_t mCurrent = 0;
	Logger* mLog = nullptr;
};
}
