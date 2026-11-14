#pragma once
//
// A stopwatch for timeouts and step durations.
// Module: common
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <chrono>

namespace mach
{
class Timer
{
public:
	// Starts counting from now.
	void Restart();
	// Seconds since the start.
	double ElapsedSeconds() const;
	// True when the time is over.
	bool Expired(double seconds) const;
	// Milliseconds since the start.
	double ElapsedMilliseconds() const;
	// Seconds left until the time is over, never negative.
	double Remaining(double seconds) const;

private:
	std::chrono::steady_clock::time_point mStart = std::chrono::steady_clock::now();
};
}
