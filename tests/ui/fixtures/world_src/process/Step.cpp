#include "Step.h"

namespace mach
{
// Name and action of the step.
void Step::Define(const std::string& name, std::function<StepResult()> action)
{
	mName = name;
	mAction = std::move(action);
}

// Runs the action.
StepResult Step::Run()
{
	StepResult result;
	if (!mAction)
	{
		result.Fail("no action");
		return result;
	}
	return mAction();
}

// The step name.
const std::string& Step::Name() const
{
	return mName;
}

// True when the step has an action.
bool Step::IsDefined() const
{
	return static_cast<bool>(mAction);
}
}
