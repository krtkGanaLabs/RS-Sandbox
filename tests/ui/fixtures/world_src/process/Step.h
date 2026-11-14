#pragma once
//
// One step of a process flow.
// Module: process
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <functional>
#include <string>
#include "StepResult.h"

namespace mach
{
class Step
{
public:
	// Name and action of the step.
	void Define(const std::string& name, std::function<StepResult()> action);
	// Runs the action.
	StepResult Run();
	// The step name.
	const std::string& Name() const;
	// True when the step has an action.
	bool IsDefined() const;

private:
	std::string mName;
	std::function<StepResult()> mAction;
};
}
