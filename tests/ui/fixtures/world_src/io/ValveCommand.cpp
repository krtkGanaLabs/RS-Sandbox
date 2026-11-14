#include "ValveCommand.h"

namespace mach
{
// The valve to command.
void ValveCommand::Attach(ValveDriver* valve)
{
	mValve = valve;
}

// Runs 'open' or 'close'; false for any other command.
bool ValveCommand::Execute(const std::string& command)
{
	if (!mValve)
		return false;
	if (command == "open")
	{
		mValve->Open();
		return true;
	}
	if (command == "close")
	{
		mValve->Close();
		mTimer.Restart();
		return true;
	}
	return false;
}

// True when the closed sensor answered in time.
bool ValveCommand::WaitForClosed()
{
	if (!mValve)
		return false;
	return (mValve->IsClosedConfirmed() && !mTimer.Expired(mTimeout));
}

// True when the sensor did not answer in time.
bool ValveCommand::TimedOut() const
{
	return (mTimer.Expired(mTimeout) && !mValve->IsClosedConfirmed());
}

// Time the closed sensor may take.
void ValveCommand::SetTimeout(double seconds)
{
	mTimeout = seconds;
}
}
