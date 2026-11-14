#include "Sensor.h"

namespace mach
{
// Changes shorter than this are ignored.
void Sensor::SetDebounce(double seconds)
{
	mDebounce = seconds;
}

// Called every cycle with the raw input.
void Sensor::Feed(bool raw)
{
	if (raw != mRaw)
	{
		mRaw = raw;
		mChanged.Restart();
	}
	if (mChanged.Expired(mDebounce))
		mStable = mRaw;
}

// The debounced state.
bool Sensor::Active() const
{
	return mStable;
}

// The raw state.
bool Sensor::RawActive() const
{
	return mRaw;
}

// The debounce time.
double Sensor::Debounce() const
{
	return mDebounce;
}

// Name of the sensor.
void Sensor::SetName(const std::string& name)
{
	mName = name;
}
}
