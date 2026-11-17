#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	// Runs fn(index) for every index below count, spread over the calling thread and up to `helpers` jobs on the TaskHub
	// pool (normal lane). The caller works too, so the loop finishes even when the pool is busy or too small to start a
	// helper (an index run is itself a job on the pool). Returns when every started call has ended; a helper that has not
	// started by then finds the loop closed and does nothing. fn must be safe to call from several threads, for different
	// indexes. cancel: no new index is begun once it is set (calls in flight finish).
	inline void ParallelForOnHub(TaskHub& hub, std::size_t count, int helpers, const std::atomic<bool>* cancel,
		const std::function<void(std::size_t)>& fn, const std::string& title = "Index worker")
	{
		struct Loop
		{
			std::mutex mutex;
			std::condition_variable idle;
			int active = 0;
			bool closed = false;
			std::atomic<std::size_t> next{ 0 };
		};
		auto loop = std::make_shared<Loop>();
		const auto work = [&fn, count, cancel](Loop& state)
		{
			for (std::size_t index = state.next++; index < count; index = state.next++)
			{
				if (cancel != nullptr && cancel->load())
					return;
				fn(index);
			}
		};
		// The helpers only touch `fn` between registering as active and leaving, and the caller waits for that below.
		const int wanted = (std::min)(helpers, static_cast<int>((std::min)(count, static_cast<std::size_t>(64))) - 1);
		for (int helper = 0; helper < wanted; ++helper)
		{
			SubmitOptions options;
			options.lane = TaskLane::Normal;
			hub.Submit(title, TaskKind::Index, [loop, work](TaskContext&)
			{
				{
					std::lock_guard<std::mutex> lock(loop->mutex);
					if (loop->closed)
						return;
					++loop->active;
				}
				try
				{
					work(*loop);
				}
				catch (...)
				{
				}
				{
					std::lock_guard<std::mutex> lock(loop->mutex);
					--loop->active;
				}
				loop->idle.notify_all();
			}, options);
		}
		std::exception_ptr failure;
		try
		{
			work(*loop);
		}
		catch (...)
		{
			failure = std::current_exception();
			loop->next.store(count);   // the helpers stop too
		}
		{
			std::unique_lock<std::mutex> lock(loop->mutex);
			loop->closed = true;
			loop->idle.wait(lock, [&loop] { return (loop->active == 0); });
		}
		if (failure)
			std::rethrow_exception(failure);
	}
}
