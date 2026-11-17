#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	// One owner thread that runs "open this" style jobs one at a time, where only the newest request matters
	// (threading model, rule 6: what the person just clicked wins; a generation token cancels what they left).
	//
	//   LatestWinsWorker<Opened> worker;
	//   worker.Post([](const LatestWinsWorker<Opened>::Cancelled& cancelled) { ... if (cancelled()) return Opened{}; ... });   // UI thread, returns at once
	//   if (std::optional<Opened> done = worker.Take()) { ... }                                                                 // every frame, no waiting
	//
	// Post gives the job a generation. A job still queued when a newer one arrives never runs. A job that is running
	// sees cancelled() turn true and should stop early (it still returns a value, which is dropped). Only the result of
	// the newest generation is ever handed out by Take; older results are destroyed on the worker thread, not the
	// caller's. Post, Take, Cancel and Busy may be called from any thread. The destructor waits for the running job.
	template <class Result>
	class LatestWinsWorker
	{
	public:
		using Cancelled = std::function<bool()>;
		using Job = std::function<Result(const Cancelled&)>;

		LatestWinsWorker() = default;
		LatestWinsWorker(const LatestWinsWorker&) = delete;
		LatestWinsWorker& operator=(const LatestWinsWorker&) = delete;
		~LatestWinsWorker()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopping = true;
				latest.fetch_add(1);   // whatever runs now is cancelled
				queued.reset();
			}
			wake.notify_all();
			if (thread.joinable())
				thread.join();
		}

		// Queues a job as the newest request; returns its generation.
		std::uint64_t Post(Job job)
		{
			std::lock_guard<std::mutex> lock(mutex);
			const std::uint64_t generation = latest.fetch_add(1) + 1;
			finished.reset();   // an unread result of an older request is stale now
			queued = Queued{ generation, std::move(job) };
			if (!thread.joinable())
				thread = std::thread([this] { Run(); });
			wake.notify_all();
			return generation;
		}

		// Makes everything posted so far stale without posting anything: a queued job is dropped, a running one is cancelled.
		void Cancel()
		{
			std::lock_guard<std::mutex> lock(mutex);
			latest.fetch_add(1);
			queued.reset();
			finished.reset();
		}

		// The result of the newest request when it is done, once.
		std::optional<Result> Take()
		{
			std::lock_guard<std::mutex> lock(mutex);
			std::optional<Result> taken = std::move(finished);
			finished.reset();
			return taken;
		}

		// A request waits, runs, or has finished and not been taken.
		bool Busy() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return (queued.has_value() || (running && runningGeneration == latest.load()) || finished.has_value());
		}

		std::uint64_t Latest() const { return latest.load(); }

		// Blocks until nothing is queued or running (a finished result may wait for Take). Tests, CLI and shutdown, never from Draw.
		void WaitIdle()
		{
			std::unique_lock<std::mutex> lock(mutex);
			idle.wait(lock, [this] { return (!queued.has_value() && !running); });
		}

	private:
		struct Queued
		{
			std::uint64_t generation = 0;
			Job job;
		};

		void Run()
		{
			SetThreadRoleName("latest-wins worker");
			std::unique_lock<std::mutex> lock(mutex);
			for (;;)
			{
				wake.wait(lock, [this] { return (stopping || queued.has_value()); });
				if (stopping)
					return;
				Queued current = std::move(*queued);
				queued.reset();
				running = true;
				runningGeneration = current.generation;
				lock.unlock();
				const std::uint64_t generation = current.generation;
				std::optional<Result> result;
				try
				{
					result.emplace(current.job([this, generation] { return (latest.load() != generation); }));
				}
				catch (...)
				{
					result.reset();
				}
				lock.lock();
				running = false;
				runningGeneration = 0;
				if (result.has_value() && latest.load() == generation)
					finished.emplace(std::move(*result));
				else if (result.has_value())
				{
					// Stale: destroyed here, off the caller's thread and outside the lock.
					lock.unlock();
					result.reset();
					lock.lock();
				}
				idle.notify_all();
			}
		}

		mutable std::mutex mutex;
		std::condition_variable wake;
		std::condition_variable idle;
		std::optional<Queued> queued;
		std::optional<Result> finished;
		std::atomic<std::uint64_t> latest{ 0 };
		std::uint64_t runningGeneration = 0;
		bool running = false;
		bool stopping = false;
		std::thread thread;   // last: started by Post, joined by the destructor
	};
}
