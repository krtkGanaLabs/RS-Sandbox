#pragma once

#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

#include "RedSquirrelLog.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	// A value the UI shows that is read off the UI thread (a file, a query, git): the UI asks for a refresh and keeps
	// drawing the last snapshot until the new one is published (threading model, rules 1 and 4).
	//
	//   AsyncSnapshot<Ratings> ratings;
	//   ratings.Request([file] { return std::make_shared<const Ratings>(ReadRatings(file)); });   // UI thread, returns at once
	//   if (const auto shown = ratings.Get()) { ... }                                                // every frame, no IO
	//
	// One worker at a time: a Request while one runs is remembered and runs afterwards, a newer Request replaces an
	// older remembered one (the builds are "read the current state", so only the latest matters). Request and Get may
	// be called from any thread. The destructor waits for the worker.
	template <class T>
	class AsyncSnapshot
	{
	public:
		using Build = std::function<std::shared_ptr<const T>()>;

		AsyncSnapshot() = default;
		AsyncSnapshot(const AsyncSnapshot&) = delete;
		AsyncSnapshot& operator=(const AsyncSnapshot&) = delete;
		~AsyncSnapshot() { Wait(); }

		void Request(Build build)
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (running)
			{
				pending = std::move(build);
				return;
			}
			if (worker.valid())
				worker.get();
			running = true;
			worker = std::async(std::launch::async, [this, first = std::move(build)]() mutable { Work(std::move(first)); });
		}

		std::shared_ptr<const T> Get() const { return snapshot.Get(); }
		std::uint64_t Version() const { return snapshot.Version(); }
		// True from Request until its snapshot is published (and nothing newer waits).
		bool Busy() const
		{
			std::lock_guard<std::mutex> lock(mutex);
			return running;
		}
		// Blocks until no build runs. Tests and shutdown only, never from Draw.
		void Wait()
		{
			std::future<void> done;
			{
				std::lock_guard<std::mutex> lock(mutex);
				done = std::move(worker);
			}
			if (done.valid())
				done.wait();
		}
		// The caller already holds the value (it just changed it): shows it at once and bumps the version.
		void Publish(std::shared_ptr<const T> value) { snapshot.Publish(std::move(value)); }

	private:
		void Work(Build next)
		{
			SetThreadRoleName("ui loader");
			for (;;)
			{
				std::shared_ptr<const T> value;
				try
				{
					value = next();
				}
				catch (const std::exception& problem)
				{
					Log(LogLevel::Warning, std::string("A snapshot build stopped: ") + problem.what());   // the last snapshot stays; Busy() must still end
				}
				catch (...)
				{
					Log(LogLevel::Warning, "A snapshot build stopped: unknown error");
				}
				if (value != nullptr)
					snapshot.Publish(std::move(value));
				std::lock_guard<std::mutex> lock(mutex);
				if (!pending)
				{
					running = false;
					return;
				}
				next = std::move(pending);
				pending = nullptr;
			}
		}

		mutable std::mutex mutex;
		Snapshot<T> snapshot;
		Build pending;
		bool running = false;
		std::future<void> worker;
	};
}
