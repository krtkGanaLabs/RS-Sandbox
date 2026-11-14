#pragma once
//
// Travel range and speed limit of an axis.
// Module: motion
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <algorithm>

namespace mach
{
class Limits
{
public:
	// The travel range of an axis.
	void SetRange(double minimum, double maximum);
	// True when the position is inside the range.
	bool Contains(double position) const;
	// Moves a position into the range.
	double Clamp(double position) const;
	// Speed limit in millimetres per second.
	void SetMaxSpeed(double speed);
	// The speed limit.
	double MaxSpeed() const;
	// Length of the travel range.
	double Span() const;

private:
	double mMinimum = -100.0;
	double mMaximum = 100.0;
	double mMaxSpeed = 50.0;
};
}
