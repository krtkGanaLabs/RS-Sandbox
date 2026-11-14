#include "AxisController.h"

namespace mach
{
// Name, limits and log of the axis.
void AxisController::Configure(const std::string& name, const Limits& limits, Logger* log)
{
	mName = name;
	mLimits = limits;
	mProfile.SetLimits(limits);
	mLog = log;
}

// Starts an absolute move; false when the target is outside the range.
bool AxisController::MoveTo(double target)
{
	if (!mHomed || !mLimits.Contains(target))
	{
		if (mLog)
			mLog->Error(mName + ": move refused");
		return false;
	}
	mTarget = target;
	return true;
}

// Advances the simulated drive.
void AxisController::Step(double seconds)
{
	const double distance = mTarget - mPosition;
	const double maxStep = mProfile.CruiseSpeed() * seconds;
	if (distance > maxStep)
		mPosition += maxStep;
	else if (distance < -maxStep)
		mPosition -= maxStep;
	else
		mPosition = mTarget;
}

// Called by the homing when the reference is known.
void AxisController::SetHomed(bool homed)
{
	mHomed = homed;
	mPosition = 0.0;
	mTarget = 0.0;
}

// True when the target is reached.
bool AxisController::InPosition() const
{
	return (mPosition == mTarget);
}

// Current position in millimetres.
double AxisController::Position() const
{
	return mPosition;
}

// True after a successful homing.
bool AxisController::IsHomed() const
{
	return mHomed;
}
}
