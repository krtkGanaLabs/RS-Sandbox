#include "WorkQueue.h"

namespace mach
{
// Adds a job at the end.
void WorkQueue::Push(std::function<void()> job)
{
	const std::lock_guard<std::mutex> lock(mGuard);
	mJobs.push_back(std::move(job));
}

// Runs the oldest job; false when the queue is empty.
bool WorkQueue::RunOne()
{
	std::function<void()> job;
	{
		const std::lock_guard<std::mutex> lock(mGuard);
		if (mJobs.empty())
			return false;
		job = std::move(mJobs.front());
		mJobs.pop_front();
	}
	job();
	return true;
}

// Number of waiting jobs.
std::size_t WorkQueue::Pending() const
{
	const std::lock_guard<std::mutex> lock(mGuard);
	return mJobs.size();
}

// Runs all jobs.
void WorkQueue::Drain()
{
	while (RunOne())
	{
	}
}

// Drops the waiting jobs.
void WorkQueue::Clear()
{
	const std::lock_guard<std::mutex> lock(mGuard);
	mJobs.clear();
}
}
