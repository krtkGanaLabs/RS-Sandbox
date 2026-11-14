#include "Units.h"

namespace mach
{
// Pulses per millimetre of one axis.
void Units::SetResolution(double pulsesPerMillimetre)
{
	mPulsesPerMillimetre = pulsesPerMillimetre;
}

// Millimetres to encoder pulses.
long Units::ToPulses(double millimetres) const
{
	return std::lround(millimetres * mPulsesPerMillimetre);
}

// Encoder pulses to millimetres.
double Units::ToMillimetres(long pulses) const
{
	return (static_cast<double>(pulses) / mPulsesPerMillimetre);
}

// Angle conversion.
double Units::DegreesToRadians(double degrees) const
{
	return (degrees * 3.14159265358979 / 180.0);
}

// Pulses per millimetre.
double Units::Resolution() const
{
	return mPulsesPerMillimetre;
}
}
