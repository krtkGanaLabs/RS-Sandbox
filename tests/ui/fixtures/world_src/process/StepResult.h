#pragma once
//
// Outcome of one process step.
// Module: process
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <string>

namespace mach
{
class StepResult
{
public:
	// Marks the step as failed.
	void Fail(const std::string& message);
	// True when the step went well.
	bool Ok() const;
	// The failure message.
	const std::string& Message() const;
	// Back to the success state.
	void Reset();
	// Text for the log.
	std::string Describe() const;

private:
	bool mOk = true;
	std::string mMessage;
};
}
