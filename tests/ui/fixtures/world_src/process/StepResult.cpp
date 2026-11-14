#include "StepResult.h"

namespace mach
{
// Marks the step as failed.
void StepResult::Fail(const std::string& message)
{
	mOk = false;
	mMessage = message;
}

// True when the step went well.
bool StepResult::Ok() const
{
	return mOk;
}

// The failure message.
const std::string& StepResult::Message() const
{
	return mMessage;
}

// Back to the success state.
void StepResult::Reset()
{
	mOk = true;
	mMessage.clear();
}

// Text for the log.
std::string StepResult::Describe() const
{
	return (mOk ? std::string("ok") : "failed: " + mMessage);
}
}
