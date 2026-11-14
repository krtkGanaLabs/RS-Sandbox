#pragma once
//
// A mutex-protected list of jobs for the cycle thread.
// Module: common
// Part of the invented machine code base of the demo world; it moves nothing real.
//

#include <deque>
#include <functional>
#include <mutex>

namespace mach
{
class WorkQueue
{
public:
	// Adds a job at the end.
	void Push(std::function<void()> job);
	// Runs the oldest job; false when the queue is empty.
	bool RunOne();
	// Number of waiting jobs.
	std::size_t Pending() const;
	// Runs all jobs.
	void Drain();
	// Drops the waiting jobs.
	void Clear();

private:
	mutable std::mutex mGuard;
	std::deque<std::function<void()>> mJobs;
};
}
