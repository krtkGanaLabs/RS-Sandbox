#pragma once
//
// One digital output of the I/O card.
// Module: io
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>

namespace mach
{
class DigitalOutput
{
public:
	// Name of the output.
	void SetName(const std::string& name);
	// Switches the output.
	void Set(bool state);
	// The current state.
	bool Get() const;
	// How often the output changed.
	int SwitchCount() const;
	// The output name.
	const std::string& Name() const;

private:
	std::string mName;
	bool mState = false;
	int mSwitchCount = 0;
};
}
