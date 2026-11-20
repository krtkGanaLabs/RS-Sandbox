#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "RedSquirrelLog.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	// A page owns one UiTokenSource. Capture() when a request starts and hand the UiToken to ToUi; Bump() when the page
	// is left or a newer request starts, and every result of an older request is dropped before it runs. Copies of a
	// token share the source's counter, so a result may outlive the page.
	class UiToken
	{
	public:
		UiToken() = default;
		bool IsCurrent() const { return (counter && (counter->load() == captured)); }

	private:
		friend class UiTokenSource;
		UiToken(std::shared_ptr<std::atomic<unsigned long long>> sharedCounter, unsigned long long value)
			: counter(std::move(sharedCounter)), captured(value) {}
		std::shared_ptr<std::atomic<unsigned long long>> counter;
		unsigned long long captured = 0;
	};

	class UiTokenSource
	{
	public:
		UiToken Capture() const { return UiToken(counter, counter->load()); }
		void Bump() { counter->fetch_add(1); }

	private:
		std::shared_ptr<std::atomic<unsigned long long>> counter = std::make_shared<std::atomic<unsigned long long>>(0);
	};

	// Where the UI sends IO it does not wait for (threading model, rule 1): a click that saves a file or runs a query
	// posts the work here and goes on drawing. One worker runs the jobs in the order they were posted, so two saves of
	// the same file land in order. A job that has something to tell the screen (a save failed) calls ToUi; the window
	// runs those at the start of each frame (PumpUi). The destructor finishes the queued jobs, so nothing posted is lost
	// at exit. Header only: no build file to change.
	class UiBackground
	{
	public:
		static UiBackground& Instance()
		{
			static UiBackground instance;
			return instance;
		}

		// Any thread. label: shown nowhere, for the log of a slow job.
		void Post(std::function<void()> work)
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (stopping)
					return;   // after Shutdown: no new worker may start while statics go
				jobs.push_back(std::move(work));
				if (!worker.joinable())
					worker = std::thread([this] { Run(); });
			}
			wake.notify_one();
		}

		// Any thread (usually from a job): runs on the UI thread at the next PumpUi.
		void ToUi(std::function<void()> action)
		{
			std::lock_guard<std::mutex> lock(mutex);
			results.push_back(std::move(action));
		}

		// As ToUi, but the action is dropped when the token went stale (page left, newer request started) before it runs.
		void ToUi(const UiToken& token, std::function<void()> action)
		{
			ToUi([token, action = std::move(action)] { if (token.IsCurrent()) action(); });
		}

		// UI thread, once a frame.
		void PumpUi()
		{
			std::deque<std::function<void()>> ready;
			{
				std::lock_guard<std::mutex> lock(mutex);
				ready.swap(results);
			}
			for (std::function<void()>& action : ready)
			{
				try
				{
					action();
				}
				catch (const std::exception& problem)
				{
					Log(LogLevel::Error, std::string("A UI action stopped: ") + problem.what());
				}
				catch (...)
				{
					Log(LogLevel::Error, "A UI action stopped: unknown error");
				}
			}
		}

		// Blocks until the queue is empty. Tests and exit only, never from Draw.
		void WaitIdle()
		{
			std::unique_lock<std::mutex> lock(mutex);
			idle.wait(lock, [this] { return (jobs.empty() && !busy); });
		}

		~UiBackground() { Shutdown(); }

		// Finishes the queued jobs, then stops and joins the worker. Safe to call again; a job posted afterwards is dropped.
		// The app calls it before main returns, so no job runs while statics are being destroyed.
		void Shutdown()
		{
			{
				std::lock_guard<std::mutex> lock(mutex);
				stopping = true;
			}
			wake.notify_one();
			if (worker.joinable())
				worker.join();
		}

		// The app uses Instance(); tests make their own.
		UiBackground() = default;

	private:
		void Run()
		{
			SetThreadRoleName("ui background");
			std::unique_lock<std::mutex> lock(mutex);
			for (;;)
			{
				wake.wait(lock, [this] { return (!jobs.empty() || stopping); });
				if (jobs.empty())
					return;   // stopping, and everything posted has run
				std::function<void()> work = std::move(jobs.front());
				jobs.pop_front();
				busy = true;
				lock.unlock();
				try
				{
					work();
				}
				catch (const std::exception& problem)
				{
					Log(LogLevel::Error, std::string("A background job stopped: ") + problem.what());
				}
				catch (...)
				{
					Log(LogLevel::Error, "A background job stopped: unknown error");
				}
				lock.lock();
				busy = false;
				if (jobs.empty())
					idle.notify_all();
			}
		}

		std::mutex mutex;
		std::condition_variable wake;
		std::condition_variable idle;
		std::deque<std::function<void()>> jobs;
		std::deque<std::function<void()>> results;
		std::thread worker;
		bool busy = false;
		bool stopping = false;
	};
}
