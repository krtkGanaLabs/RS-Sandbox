#include "RedSquirrelTaskHub.h"

#include <optional>

#include <algorithm>
#include <exception>
#include <set>

#include "RedSquirrelLog.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace redsquirrel
{
	const char* TaskKindName(TaskKind kind)
	{
		switch (kind)
		{
		case TaskKind::Index: return "index";
		case TaskKind::Ado: return "ado";
		case TaskKind::Git: return "git";
		case TaskKind::Checks: return "checks";
		case TaskKind::Atlas: return "atlas";
		case TaskKind::Flow: return "flow";
		case TaskKind::Export: return "export";
		case TaskKind::Model: return "model";
		}
		return "checks";
	}

	const char* TaskLaneName(TaskLane lane)
	{
		switch (lane)
		{
		case TaskLane::Interactive: return "interactive";
		case TaskLane::Normal: return "normal";
		case TaskLane::Background: return "background";
		}
		return "normal";
	}

	TaskLane DefaultLane(TaskKind kind)
	{
		switch (kind)
		{
		case TaskKind::Index:
		case TaskKind::Checks:
		case TaskKind::Model:
			return TaskLane::Background;
		default:
			return TaskLane::Normal;
		}
	}

	namespace
	{
		const double kNormalAgeSeconds = 10.0;
		std::mutex clockMutex;
		std::function<double()> testClock;
		thread_local TaskHub* currentWorkerHub = nullptr;   // set on the pool's own threads
		thread_local bool currentWorkerParked = false;
	}

	const char* TaskStateName(TaskState state)
	{
		switch (state)
		{
		case TaskState::Queued: return "queued";
		case TaskState::Running: return "running";
		case TaskState::Done: return "done";
		case TaskState::Failed: return "failed";
		case TaskState::Cancelled: return "cancelled";
		}
		return "queued";
	}

	bool IsFinished(TaskState state)
	{
		return (state == TaskState::Done || state == TaskState::Failed || state == TaskState::Cancelled);
	}

	bool LowerCurrentThreadPriority()
	{
#ifdef _WIN32
		return (SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) != 0);
#elif defined(__linux__)
		// On Linux the "nice" value is per thread, so this lowers only the calling thread.
		return (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 5) == 0);
#else
		return false;
#endif
	}

	bool TaskContext::ShouldPause() const
	{
		return (hub != nullptr && hub->ShouldPause());
	}

	bool TaskContext::WaitWhilePaused() const
	{
		return (hub != nullptr && hub->WaitWhilePaused(flag.get()));
	}

	void TaskContext::Progress(int done, int total, const std::string& message) const
	{
		if (hub != nullptr)
			hub->Update(id, done, total, message);
	}

	void TaskContext::Message(const std::string& message) const
	{
		if (hub == nullptr)
			return;
		TaskInfo info;
		if (hub->Find(id, info))
			hub->Update(id, info.done, info.total, message);
	}

	void TaskContext::Fail(const std::string& message) const
	{
		if (hub == nullptr)
			return;
		std::lock_guard<std::mutex> lock(hub->mutex);
		const auto found = hub->active.find(id);
		if (found != hub->active.end())
		{
			found->second->failed = true;
			found->second->info.message = message;
			hub->Touch();
		}
	}

	TaskHub& TaskHub::Instance()
	{
		static TaskHub hub;
		return hub;
	}

	TaskHub::TaskHub(const TaskHubSettings& settings)
	{
		Configure(settings);
	}

	TaskHub::~TaskHub()
	{
		Shutdown();
	}

	void TaskHub::Shutdown()
	{
		std::vector<std::function<void()>> cancels;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopping = true;
			for (auto& [id, entry] : active)
			{
				entry->flag->store(true);
				if (entry->cancel)
					cancels.push_back(entry->cancel);
			}
		}
		for (const std::function<void()>& cancel : cancels)
			cancel();
		paused = false;
		wake.notify_all();
		resumed.notify_all();
		std::map<int, std::thread> toJoin;
		{
			std::lock_guard<std::mutex> lock(mutex);
			toJoin.swap(workers);
		}
		std::vector<std::string> joinLines;
		for (auto& [number, worker] : toJoin)
		{
			if (!worker.joinable())
				continue;
			const auto joinStart = std::chrono::steady_clock::now();
			worker.join();
			const long long milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - joinStart).count();
			const std::string line = "task worker " + std::to_string(number) + " joined after " + std::to_string(milliseconds) + " ms";
			joinLines.push_back(line);
			Log(LogLevel::Info, line);
		}
		std::lock_guard<std::mutex> lock(mutex);
		shutdownJoins = std::move(joinLines);
	}

	std::vector<std::string> TaskHub::LastShutdownJoins() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return shutdownJoins;
	}

	void TaskHub::SetClockForTests(std::function<double()> clock)
	{
		std::lock_guard<std::mutex> lock(clockMutex);
		testClock = std::move(clock);
	}

	double TaskHub::Now()
	{
		{
			std::lock_guard<std::mutex> lock(clockMutex);
			if (testClock)
				return testClock();
		}
		return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
	}

	void TaskHub::Configure(const TaskHubSettings& newSettings)
	{
		std::lock_guard<std::mutex> lock(mutex);
		settings = newSettings;
		settings.backgroundThreads = std::clamp(settings.backgroundThreads, 1, 4);
		settings.historyLimit = (std::max)(1, settings.historyLimit);
		poolSize = settings.backgroundThreads;
		while (static_cast<int>(history.size()) > settings.historyLimit)
			history.pop_back();
		if (!queue.empty())
			EnsureWorkers();
		Touch();
		wake.notify_all();   // a smaller pool lets its extra workers leave
	}

	TaskHubSettings TaskHub::Settings() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return settings;
	}

	void TaskHub::ReapWorkers()
	{
		for (const int number : exitedWorkers)
		{
			const auto found = workers.find(number);
			if (found != workers.end())
			{
				found->second.join();   // it has left its loop; only its return is left
				workers.erase(found);
			}
		}
		exitedWorkers.clear();
	}

	void TaskHub::EnsureWorkers()
	{
		if (stopping)
			return;
		ReapWorkers();
		while (liveWorkers < TargetWorkersLocked())
		{
			const int number = nextWorker++;
			++liveWorkers;
			workers.emplace(number, std::thread([this, number] { WorkerLoop(number); }));
		}
	}

	TaskId TaskHub::Submit(const std::string& title, TaskKind kind, Job job)
	{
		SubmitOptions options;
		options.lane = DefaultLane(kind);
		return Submit(title, kind, std::move(job), options);
	}

	TaskId TaskHub::Submit(const std::string& title, TaskKind kind, Job job, const SubmitOptions& options)
	{
		std::unique_lock<std::mutex> lock(mutex);
		if (!options.key.empty() && !stopping)
		{
			// The same key while the first is still queued: one job. A better lane carries over.
			for (const std::shared_ptr<Entry>& queued : queue)
				if (queued->key == options.key && !queued->flag->load())
				{
					if (options.lane < queued->info.lane)
					{
						queued->info.lane = options.lane;
						Touch();
						wake.notify_one();
					}
					return queued->info.id;
				}
		}
		auto entry = std::make_shared<Entry>();
		entry->info.id = nextId++;
		entry->info.title = title;
		entry->info.kind = kind;
		entry->info.queuedAt = Now();
		entry->info.cancellable = true;
		entry->info.lane = options.lane;
		entry->key = options.key;
		entry->stallSeconds = options.stallSeconds;
		entry->logAction = options.logAction;
		entry->actionSource = options.actionSource;
		entry->job = std::move(job);
		entry->onPool = true;
		active[entry->info.id] = entry;
		if (stopping)
		{
			// The hub is going away: nothing new starts.
			Job dropped = std::move(entry->job);
			const TaskId id = entry->info.id;
			FinishLocked(*entry, TaskState::Cancelled, "Stopped at exit");
			lock.unlock();
			dropped = nullptr;
			return id;
		}
		queue.push_back(entry);
		EnsureWorkers();
		Touch();
		wake.notify_all();
		return entry->info.id;
	}

	TaskId TaskHub::Register(const std::string& title, TaskKind kind, std::function<void()> cancel)
	{
		std::lock_guard<std::mutex> lock(mutex);
		auto entry = std::make_shared<Entry>();
		entry->info.id = nextId++;
		entry->info.title = title;
		entry->info.kind = kind;
		entry->info.state = TaskState::Running;
		entry->info.queuedAt = Now();
		entry->info.startedAt = entry->info.queuedAt;
		entry->info.lastProgressAt = entry->info.startedAt;
		entry->info.cancellable = static_cast<bool>(cancel);
		entry->cancel = std::move(cancel);
		active[entry->info.id] = entry;
		Touch();
		return entry->info.id;
	}

	void TaskHub::LogAction(TaskId id, ActionSource source)
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = active.find(id);
		if (found == active.end())
			return;
		found->second->logAction = true;
		found->second->actionSource = source;
	}

	TaskContext TaskHub::Context(TaskId id)
	{
		TaskContext context;
		context.hub = this;
		context.id = id;
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = active.find(id);
		context.flag = (found != active.end() ? found->second->flag : std::make_shared<std::atomic<bool>>(false));
		return context;
	}

	void TaskHub::Update(TaskId id, int done, int total, const std::string& message)
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = active.find(id);
		if (found == active.end())
			return;
		found->second->info.done = done;
		found->second->info.total = total;
		found->second->info.lastProgressAt = Now();
		if (!message.empty())
			found->second->info.message = message;
		Touch();
	}

	void TaskHub::FinishLocked(Entry& entry, TaskState state, const std::string& message)
	{
		entry.over.store(true);
		entry.info.state = state;
		entry.info.finishedAt = Now();
		entry.info.stalled = false;
		if (!message.empty())
			entry.info.message = message;
		if (state == TaskState::Done && entry.info.total > 0)
			entry.info.done = entry.info.total;
		history.push_front(entry.info);
		while (static_cast<int>(history.size()) > settings.historyLimit)
			history.pop_back();
		active.erase(entry.info.id);
		Touch();
		if (entry.logAction)
		{
			// The one entry per user-visible job (RedSquirrelActionLog.h). The record call only takes a short lock of its own.
			ActionEntry logged;
			logged.source = entry.actionSource;
			logged.kind = ActionKind::Job;
			logged.target = entry.info.title;
			logged.result = TaskStateName(state);
			if (state == TaskState::Failed && !entry.info.message.empty())
				logged.result += ": " + entry.info.message.substr(0, 160);
			logged.durationMillis = (entry.info.startedAt > 0.0 ? static_cast<std::int64_t>((entry.info.finishedAt - entry.info.startedAt) * 1000.0) : 0);
			logged.note = TaskKindName(entry.info.kind);
			ActionRecord(std::move(logged));
		}
	}

	void TaskHub::Finish(TaskId id, TaskState state, const std::string& message)
	{
		std::shared_ptr<Entry> entry;
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = active.find(id);
			if (found == active.end())
				return;
			entry = found->second;
			FinishLocked(*entry, state, message);
		}
		// A Cancel that is calling the cancel function right now finishes first: the owner may be destroyed after this.
		std::lock_guard<std::mutex> wait(entry->cancelMutex);
	}

	bool TaskHub::Cancel(TaskId id)
	{
		std::shared_ptr<Entry> entry;
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = active.find(id);
			if (found == active.end())
				return false;
			entry = found->second;
			entry->flag->store(true);
			Touch();
		}
		resumed.notify_all();   // a job waiting for the pause to end notices
		wake.notify_all();      // a queued job is dropped by a worker
		if (entry->cancel)
		{
			std::lock_guard<std::mutex> guard(entry->cancelMutex);   // not under the hub's lock: the function may take its own
			if (!entry->over.load())
				entry->cancel();
		}
		return true;
	}

	void TaskHub::CancelAll()
	{
		std::vector<TaskId> ids;
		{
			std::lock_guard<std::mutex> lock(mutex);
			for (const auto& [id, entry] : active)
				ids.push_back(id);
		}
		for (const TaskId id : ids)
			Cancel(id);
	}

	void TaskHub::Pause()
	{
		paused = true;
		std::lock_guard<std::mutex> lock(mutex);
		Touch();
	}

	void TaskHub::Resume()
	{
		paused = false;
		{
			std::lock_guard<std::mutex> lock(mutex);
			Touch();
		}
		wake.notify_all();
		resumed.notify_all();
	}

	bool TaskHub::WaitWhilePaused(const std::atomic<bool>* cancel)
	{
		std::unique_lock<std::mutex> lock(mutex);
		// Wakes now and then to look at the caller's flag: whoever sets it (an IndexService cancel) cannot notify this hub.
		while (paused.load() && !stopping && !(cancel != nullptr && cancel->load()))
			resumed.wait_for(lock, std::chrono::milliseconds(200));
		return !(stopping || (cancel != nullptr && cancel->load()));
	}

	int TaskHub::TargetWorkersLocked() const
	{
		return (poolSize + (std::min)(parked, kMaxExtraWorkers));
	}

	TaskHub::ParkScope::ParkScope(TaskHub& hub) : hub(hub)
	{
		if (currentWorkerHub != &hub || currentWorkerParked)
			return;   // not a worker of this hub, or already parked by an outer scope
		active = true;
		currentWorkerParked = true;
		std::lock_guard<std::mutex> lock(hub.mutex);
		++hub.parked;
		if (!hub.queue.empty())
			hub.EnsureWorkers();   // work is waiting: the extra worker starts now
		hub.Touch();
		hub.wake.notify_all();
	}

	TaskHub::ParkScope::~ParkScope()
	{
		if (!active)
			return;
		currentWorkerParked = false;
		{
			std::lock_guard<std::mutex> lock(hub.mutex);
			--hub.parked;
			hub.Touch();
		}
		hub.wake.notify_all();   // idle extra workers leave
	}

	int TaskHub::ParkedCount() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return parked;
	}

	int TaskHub::LiveWorkerCount() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		return liveWorkers;
	}

	void TaskHub::WorkerLoop(int number)
	{
		currentWorkerHub = this;
		bool lowered = false;
		std::unique_lock<std::mutex> lock(mutex);
		for (;;)
		{
			wake.wait(lock, [&]
			{
				// A cancelled job in the queue is dropped even while paused, so Cancel works on a held queue.
				return (stopping || liveWorkers > TargetWorkersLocked() || PickLocked(number) != queue.end());
			});
			if (stopping || liveWorkers > TargetWorkersLocked())
			{
				std::vector<Job> dropped;   // destroyed outside the lock: what a job captured may call back into the hub
				if (stopping)
				{
					for (const std::shared_ptr<Entry>& entry : queue)
					{
						dropped.push_back(std::move(entry->job));
						FinishLocked(*entry, TaskState::Cancelled, "Stopped at exit");
					}
					queue.clear();
					idle.notify_all();
				}
				--liveWorkers;
				exitedWorkers.push_back(number);
				lock.unlock();
				dropped.clear();
				return;
			}
			std::shared_ptr<Entry> entry;
			Job discarded;
			const auto picked = PickLocked(number);
			if (picked != queue.end())
			{
				if ((*picked)->flag->load())
				{
					discarded = std::move((*picked)->job);
					FinishLocked(**picked, TaskState::Cancelled, "Cancelled before it started");
					queue.erase(picked);
					idle.notify_all();
				}
				else
				{
					entry = *picked;
					queue.erase(picked);
				}
			}
			if (discarded)
			{
				lock.unlock();
				discarded = nullptr;
				lock.lock();
			}
			if (!entry)
				continue;
			entry->info.state = TaskState::Running;
			entry->info.startedAt = Now();
			entry->info.lastProgressAt = entry->info.startedAt;
			++running;
			Touch();
			const bool lower = settings.belowNormalPriority;
			Job job = std::move(entry->job);
			lock.unlock();
			if (lower && !lowered)
				lowered = LowerCurrentThreadPriority();
			TaskContext context;
			context.hub = this;
			context.id = entry->info.id;
			context.flag = entry->flag;
			std::string error;
			try
			{
				std::optional<ActionSourceScope> asked;   // what the job starts is logged as the person's, the chain's ...
				if (entry->logAction)
					asked.emplace(entry->actionSource);
				job(context);
			}
			catch (const std::exception& problem)
			{
				error = problem.what();
				if (error.empty())
					error = "Failed";
			}
			catch (...)
			{
				error = "Failed";
			}
			job = nullptr;   // what the job captured goes now, with no lock held
			lock.lock();
			--running;
			TaskState state = TaskState::Done;
			if (!error.empty() || entry->failed)
				state = TaskState::Failed;
			else if (entry->flag->load())
				state = TaskState::Cancelled;
			FinishLocked(*entry, state, error);
			idle.notify_all();
		}
	}

	bool TaskHub::IsReservedWorker(int number) const
	{
		if (poolSize < 2)
			return false;   // a pool of one takes Background work when nothing else waits
		const std::set<int> gone(exitedWorkers.begin(), exitedWorkers.end());
		for (const auto& [workerNumber, worker] : workers)
			if (gone.count(workerNumber) == 0)
				return (workerNumber == number);   // the lowest live worker (0 unless it left in a shrink)
		return false;
	}

	std::deque<std::shared_ptr<TaskHub::Entry>>::iterator TaskHub::PickLocked(int number)
	{
		for (auto it = queue.begin(); it != queue.end(); ++it)
			if ((*it)->flag->load())
				return it;
		if (paused.load())
			return queue.end();
		const double now = Now();
		const bool reserved = IsReservedWorker(number);
		auto best = queue.end();
		int bestRank = 3;
		for (auto it = queue.begin(); it != queue.end(); ++it)
		{
			int rank = static_cast<int>((*it)->info.lane);
			if ((*it)->info.lane == TaskLane::Normal && now - (*it)->info.queuedAt > kNormalAgeSeconds)
				rank = 0;   // waited long enough: taken like an Interactive one
			if (rank == 2 && reserved)
				continue;
			if (rank < bestRank)
			{
				best = it;
				bestRank = rank;
			}
		}
		return best;
	}

	TaskInfo TaskHub::InfoLocked(const Entry& entry) const
	{
		TaskInfo info = entry.info;
		info.stalled = (info.state == TaskState::Running && entry.stallSeconds > 0.0 && Now() - info.lastProgressAt > entry.stallSeconds);
		return info;
	}

	TaskSnapshot TaskHub::Snapshot() const
	{
		std::lock_guard<std::mutex> lock(mutex);
		TaskSnapshot snapshot;
		for (const auto& [id, entry] : active)
			snapshot.active.push_back(InfoLocked(*entry));   // the map is ordered by id, so oldest first
		snapshot.history.assign(history.begin(), history.end());
		snapshot.paused = paused.load();
		snapshot.poolSize = poolSize;
		snapshot.revision = revision.load();
		return snapshot;
	}

	int TaskHub::RunningCount() const
	{
		int count = 0;
		for (const auto& [id, entry] : active)
			if (entry->info.state == TaskState::Running)
				++count;
		return count;
	}

	const TaskInfo* TaskHub::Peek(TaskId id) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = active.find(id);
		return (found == active.end() ? nullptr : &found->second->info);
	}

	bool TaskHub::Find(TaskId id, TaskInfo& info) const
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = active.find(id);
		if (found != active.end())
		{
			info = InfoLocked(*found->second);
			return true;
		}
		for (const TaskInfo& finished : history)
			if (finished.id == id)
			{
				info = finished;
				return true;
			}
		return false;
	}

	bool TaskHub::WaitForIdle(double timeoutSeconds)
	{
		std::unique_lock<std::mutex> lock(mutex);
		return idle.wait_for(lock, std::chrono::duration<double>(timeoutSeconds), [this]
		{
			return (queue.empty() && running == 0);
		});
	}

	ScopedTask::ScopedTask(TaskHub& hub, const std::string& title, TaskKind kind, std::function<void()> cancel)
		: hub(hub), id(hub.Register(title, kind, std::move(cancel))), exceptionsAtStart(std::uncaught_exceptions())
	{
	}

	ScopedTask::~ScopedTask()
	{
		if (!ended)
			hub.Finish(id, (std::uncaught_exceptions() > exceptionsAtStart ? TaskState::Failed : TaskState::Done));
	}

	void ScopedTask::End(TaskState state, const std::string& message)
	{
		ended = true;
		hub.Finish(id, state, message);
	}
}
