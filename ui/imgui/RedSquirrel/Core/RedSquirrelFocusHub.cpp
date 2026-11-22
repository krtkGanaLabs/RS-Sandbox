#include "RedSquirrelFocusHub.h"

#include <atomic>
#include <cstdlib>
#include <condition_variable>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#include "RSCore.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelGuideMe.h"
#include "RedSquirrelRepositoryStore.h"

namespace redsquirrel
{
	namespace
	{
		constexpr double kRefreshSeconds = 4.0;

		// The one worker behind the singleton hub: requests run here in order, so git never runs on the UI thread.
		class FocusWorker
		{
		public:
			FocusWorker() : thread([this] { Run(); }) {}
			~FocusWorker() { Stop(); }
			// Finishes the queue, joins the thread; safe to call again. Later pushes are dropped.
			void Stop()
			{
				{
					std::scoped_lock lock(mutex);
					stopping = true;
				}
				wake.notify_all();
				if (thread.joinable())
					thread.join();
			}
			FocusWorker(const FocusWorker&) = delete;
			FocusWorker& operator=(const FocusWorker&) = delete;

			void Push(std::function<void()> task)
			{
				{
					std::scoped_lock lock(mutex);
					if (stopping)
						return;
					queue.push_back(std::move(task));
					++outstanding;
				}
				wake.notify_one();
			}
			bool Busy() const { return (outstanding.load() > 0); }

		private:
			void Run()
			{
				for (;;)
				{
					std::function<void()> task;
					{
						std::unique_lock lock(mutex);
						wake.wait(lock, [this] { return (stopping || !queue.empty()); });
						if (queue.empty())
							return;   // stopping, nothing left
						task = std::move(queue.front());
						queue.pop_front();
					}
					try
					{
						task();
					}
					catch (const std::exception& problem)
					{
						Log(LogLevel::Warning, std::string("A focus task stopped: ") + problem.what());
					}
					catch (...)
					{
						Log(LogLevel::Warning, "A focus task stopped: unknown error");
					}
					--outstanding;   // also after a throw, or Busy() stays true and Tick never refreshes again
				}
			}

			std::mutex mutex;
			std::condition_variable wake;
			std::deque<std::function<void()>> queue;
			std::atomic<int> outstanding{ 0 };
			bool stopping = false;
			std::thread thread;   // last: starts when everything above exists
		};

		FocusWorker& Worker()
		{
			static FocusWorker worker;
			return worker;
		}

		double lastRefreshAt = -1.0e9;   // UI thread only

		bool SamePath(const std::filesystem::path& left, const std::filesystem::path& right)
		{
			std::error_code ignored;
			return (left == right || std::filesystem::equivalent(left, right, ignored));
		}

		std::string RepositoryIdOf(const std::filesystem::path& root)
		{
			for (const RepositoryRecord& record : RSCore::Instance().Repositories().List())
				if (SamePath(record.rootPath, root))
					return record.id;
			return std::string();
		}
	}

	RedSquirrelFocusHub& RedSquirrelFocusHub::Instance()
	{
		static RedSquirrelFocusHub hub;
		Worker();   // created after the hub, so it stops (and joins) before the hub goes away
		return hub;
	}

	void RedSquirrelFocusHub::Shutdown()
	{
		Worker().Stop();
	}

	void RedSquirrelFocusHub::OpenRepository(const std::filesystem::path& repoRoot)
	{
		Worker().Push([this, repoRoot]
		{
			auto fresh = std::make_unique<FocusState>(repoRoot);
			std::scoped_lock lock(mutex);
			state = std::move(fresh);
			published = state->Current();
		});
	}

	FocusData RedSquirrelFocusHub::Snapshot() const
	{
		std::scoped_lock lock(mutex);
		return published;
	}

	FocusBrief RedSquirrelFocusHub::Brief() const
	{
		std::scoped_lock lock(mutex);
		FocusBrief brief;
		brief.kind = published.kind;
		brief.repoRoot = published.repoRoot;
		brief.branch = published.branch;
		brief.branchSha = published.branchSha;
		brief.pullRequest = published.pullRequest;
		brief.commitCount = published.commits.size();
		return brief;
	}

	void RedSquirrelFocusHub::SelectBranch(const std::string& branch)
	{
		Worker().Push([this, branch]
		{
			if (state == nullptr)
				return;
			const bool picked = state->SelectBranch(branch);
			std::string focusedBranch;
			{
				std::scoped_lock lock(mutex);
				published = state->Current();
				focusedBranch = published.branch;
			}
			if (picked)
				GuideEventBus::Instance().Emit("branch.focused", { { "branch", focusedBranch } });   // Guide me ticks its step
		});
	}

	void RedSquirrelFocusHub::SelectPullRequest(int pullRequest, const std::string& sourceBranch, const std::string& targetBranch)
	{
		Worker().Push([this, pullRequest, sourceBranch, targetBranch]
		{
			if (state == nullptr)
				return;
			const bool picked = state->SelectPullRequest(pullRequest, sourceBranch, targetBranch);
			std::string focusedBranch;
			{
				std::scoped_lock lock(mutex);
				published = state->Current();
				focusedBranch = published.branch;
			}
			if (picked)
				GuideEventBus::Instance().Emit("branch.focused", { { "branch", focusedBranch } });
		});
	}

	void RedSquirrelFocusHub::Clear()
	{
		Worker().Push([this]
		{
			if (state == nullptr)
				return;
			state->Clear();
			std::scoped_lock lock(mutex);
			published = state->Current();
		});
	}

	void RedSquirrelFocusHub::Open(const std::string& key)
	{
		if (key == "repo")
		{
			Clear();
		}
		else if (key.rfind("branch:", 0) == 0)
		{
			SelectBranch(key.substr(7));
		}
		else if (key.rfind("pr:", 0) == 0)
		{
			const int id = std::atoi(key.c_str() + 3);
			if (id <= 0)
				return;
			Worker().Push([this, id]
			{
				if (state == nullptr)
					return;
				const std::string repositoryId = RepositoryIdOf(state->Current().repoRoot);
				if (repositoryId.empty())
					return;
				const std::optional<ado::AdoSnapshot> snapshot = ado::AdoStore(RSCore::Instance().GetDatabase()).Load(repositoryId);
				if (!snapshot.has_value())
					return;
				const ado::MergeView* view = snapshot->FindPullRequest(id);
				if (view == nullptr)
					return;
				const bool picked = state->SelectPullRequest(id, view->pullRequest.sourceBranch, view->pullRequest.targetBranch);
				std::string focusedBranch;
				{
					std::scoped_lock lock(mutex);
					published = state->Current();
					focusedBranch = published.branch;
				}
				if (picked)
					GuideEventBus::Instance().Emit("branch.focused", { { "branch", focusedBranch } });
			});
		}
		// "chat:<id>": nothing to do until chats remember their focus.
	}

	void RedSquirrelFocusHub::Tick(double now)
	{
		if (now - lastRefreshAt < kRefreshSeconds || Worker().Busy())
			return;
		lastRefreshAt = now;
		Worker().Push([this]
		{
			if (state == nullptr || !state->Refresh())
				return;
			std::scoped_lock lock(mutex);
			published = state->Current();
		});
	}

	bool RedSquirrelFocusHub::Busy() const
	{
		return Worker().Busy();
	}
}
