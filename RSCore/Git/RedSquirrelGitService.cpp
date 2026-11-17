#include "RedSquirrelGitService.h"

#include <algorithm>
#include <utility>

#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace
	{
		ProcessResult Stopped()
		{
			ProcessResult result;
			result.errors = "git service stopped";
			return result;
		}
	}

	GitService::GitService(std::filesystem::path repositoryRoot, int workers, Runner runnerToUse)
		: root(std::move(repositoryRoot)), workerLimit(std::clamp(workers, 1, kMostWorkers)), runner(std::move(runnerToUse))
	{
		if (!runner)
		{
			const std::filesystem::path folder = root;
			runner = [folder](const std::vector<std::string>& args, const std::atomic<bool>& stop)
			{
				return RunProcess("git", args, folder, {}, std::chrono::seconds(30), { { "LC_ALL", "C" } }, &stop);
			};
		}
	}

	GitService::~GitService()
	{
		std::deque<Task> abandoned;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopping = true;
			cancel.store(true);
			for (auto& queue : queues)
			{
				for (Task& task : queue)
					abandoned.push_back(std::move(task));
				queue.clear();
			}
		}
		wake.notify_all();
		for (Task& task : abandoned)
			task.done.set_value(Stopped());
		for (std::thread& worker : workers)
			worker.join();
	}

	std::future<ProcessResult> GitService::Run(std::vector<std::string> args, GitPriority priority)
	{
		Task task;
		task.args = std::move(args);
		std::future<ProcessResult> result = task.done.get_future();
		std::unique_lock<std::mutex> lock(mutex);
		if (stopping)
		{
			lock.unlock();
			task.done.set_value(Stopped());
			return result;
		}
		queues[static_cast<int>(priority)].push_back(std::move(task));
		// A worker is started only when more commands wait than workers are free and the limit is not reached.
		if (static_cast<int>(queues[0].size() + queues[1].size() + queues[2].size()) > idleWorkers && static_cast<int>(workers.size()) < workerLimit)
			workers.emplace_back([this] { WorkerLoop(); });
		lock.unlock();
		wake.notify_one();
		return result;
	}

	void GitService::Invalidate()
	{
		generation.fetch_add(1);
	}

	std::size_t GitService::QueuedCount() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return (queues[0].size() + queues[1].size() + queues[2].size());
	}

	void GitService::WorkerLoop()
	{
		SetThreadRoleName("git worker");
		for (;;)
		{
			Task task;
			{
				std::unique_lock<std::mutex> lock(mutex);
				for (;;)
				{
					bool found = false;
					for (auto& queue : queues)
					{
						if (!queue.empty())
						{
							task = std::move(queue.front());
							queue.pop_front();
							found = true;
							break;
						}
					}
					if (found)
						break;
					if (stopping)
						return;
					++idleWorkers;
					wake.wait(lock);
					--idleWorkers;
				}
			}
			running.fetch_add(1);
			try
			{
				task.done.set_value(runner(task.args, cancel));
			}
			catch (...)
			{
				task.done.set_exception(std::current_exception());
			}
			running.fetch_sub(1);
		}
	}
}
