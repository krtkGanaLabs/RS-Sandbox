#include "Timer.h"

namespace mach
{
// Starts counting from now.
void Timer::Restart()
{
	mStart = std::chrono::steady_clock::now();
}

// Seconds since the start.
double Timer::ElapsedSeconds() const
{
	const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - mStart;
	return elapsed.count();
}

// True when the time is over.
bool Timer::Expired(double seconds) const
{
	return (ElapsedSeconds() >= seconds);
}

// Milliseconds since the start.
double Timer::ElapsedMilliseconds() const
{
	return (ElapsedSeconds() * 1000.0);
}

// Seconds left until the time is over, never negative.
double Timer::Remaining(double seconds) const
{
	const double left = seconds - ElapsedSeconds();
	return (left > 0.0 ? left : 0.0);
}
}
