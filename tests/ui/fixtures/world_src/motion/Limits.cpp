#include "Limits.h"

namespace mach
{
// The travel range of an axis.
void Limits::SetRange(double minimum, double maximum)
{
	mMinimum = minimum;
	mMaximum = maximum;
}

// True when the position is inside the range.
bool Limits::Contains(double position) const
{
	return (position >= mMinimum && position <= mMaximum);
}

// Moves a position into the range.
double Limits::Clamp(double position) const
{
	return std::clamp(position, mMinimum, mMaximum);
}

// Speed limit in millimetres per second.
void Limits::SetMaxSpeed(double speed)
{
	mMaxSpeed = speed;
}

// The speed limit.
double Limits::MaxSpeed() const
{
	return mMaxSpeed;
}

// Length of the travel range.
double Limits::Span() const
{
	return (mMaximum - mMinimum);
}
}
