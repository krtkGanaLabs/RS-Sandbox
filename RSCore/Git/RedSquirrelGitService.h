#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	// Interactive: what the person just clicked. Normal: a page's data. Background: warming, prefetch.
	// A higher priority starts first; within one priority the order is first come first served.
	enum class GitPriority { Interactive = 0, Normal = 1, Background = 2 };

	// All git work for one repository root (threading model, rule 2). Callers never start `git` themselves: they
	// queue arguments and get a future. At most kMostWorkers git processes run at once, on threads this service
	// owns (not the TaskHub, which is for CPU work). Never call Run().get() on the UI thread; post a continuation.
	//
	// Planned on top of this (not here yet): a Batch helper (one `for-each-ref`, one `log` with a rich --format),
	// a persistent `git cat-file --batch`, and a result cache keyed by arguments and cleared by Invalidate().
	// Lock order: mutex only; no lock is held while git runs.
	class GitService
	{
	public:
		static constexpr int kMostWorkers = 3;

		// How one git command runs. The default runs RunProcess("git", args, root) with LC_ALL=C; tests pass their own.
		// cancel becomes true when the service stops.
		using Runner = std::function<ProcessResult(const std::vector<std::string>& args, const std::atomic<bool>& cancel)>;

		explicit GitService(std::filesystem::path repositoryRoot, int workers = kMostWorkers, Runner runner = {});
		~GitService();   // cancels queued and running commands, joins the workers
		GitService(const GitService&) = delete;
		GitService& operator=(const GitService&) = delete;

		const std::filesystem::path& Root() const { return root; }

		// Queue `git <args>` in the root. A command queued after the service stopped completes at once with
		// exitCode -1 and errors "git service stopped".
		std::future<ProcessResult> Run(std::vector<std::string> args, GitPriority priority = GitPriority::Normal);

		// Stub of the cache API: results will be dropped when .git changes. Today it only bumps CacheGeneration().
		void Invalidate();
		std::uint64_t CacheGeneration() const { return generation.load(); }

		int RunningCount() const { return running.load(); }
		std::size_t QueuedCount() const;

	private:
		struct Task
		{
			std::vector<std::string> args;
			std::promise<ProcessResult> done;
		};

		void WorkerLoop();

		std::filesystem::path root;
		int workerLimit;
		Runner runner;
		mutable std::mutex mutex;
		std::condition_variable wake;
		std::deque<Task> queues[3];
		std::vector<std::thread> workers;
		int idleWorkers = 0;
		bool stopping = false;
		std::atomic<bool> cancel{ false };
		std::atomic<int> running{ 0 };
		std::atomic<std::uint64_t> generation{ 0 };
	};
}
