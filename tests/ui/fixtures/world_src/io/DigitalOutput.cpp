#include "DigitalOutput.h"

namespace mach
{
// Name of the output.
void DigitalOutput::SetName(const std::string& name)
{
	mName = name;
}

// Switches the output.
void DigitalOutput::Set(bool state)
{
	if (state != mState)
		++mSwitchCount;
	mState = state;
}

// The current state.
bool DigitalOutput::Get() const
{
	return mState;
}

// How often the output changed.
int DigitalOutput::SwitchCount() const
{
	return mSwitchCount;
}

// The output name.
const std::string& DigitalOutput::Name() const
{
	return mName;
}
}
