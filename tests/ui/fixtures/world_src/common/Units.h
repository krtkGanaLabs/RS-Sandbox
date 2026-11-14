#pragma once
//
// Conversions between machine and drive units.
// Module: common
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <cmath>

namespace mach
{
class Units
{
public:
	// Pulses per millimetre of one axis.
	void SetResolution(double pulsesPerMillimetre);
	// Millimetres to encoder pulses.
	long ToPulses(double millimetres) const;
	// Encoder pulses to millimetres.
	double ToMillimetres(long pulses) const;
	// Angle conversion.
	double DegreesToRadians(double degrees) const;
	// Pulses per millimetre.
	double Resolution() const;

private:
	double mPulsesPerMillimetre = 1000.0;
};
}
