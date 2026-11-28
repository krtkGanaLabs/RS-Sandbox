#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelActionLog.h"

namespace redsquirrel
{
	// Every background job of RedSquirrel (indexing, checks, Atlas, Azure DevOps, git, flows, exports) is listed here, so the
	// Activity drawer shows what runs, how far it is and lets the person stop it. Jobs that are short enough to run on the
	// shared pool are submitted; work that keeps its own threads (indexing) registers a task and reports into it.
	enum class TaskKind { Index, Ado, Git, Checks, Atlas, Flow, Export, Model };
	enum class TaskState { Queued, Running, Done, Failed, Cancelled };

	// Lanes: what the person just clicked runs before anything in the background. Interactive is a click that waits for
	// its answer (open a PR page, git status of the branch shown, a fetch the person asked for); Normal is ordinary work
	// (Atlas, exports, flows); Background is long work nobody waits on (indexing, analysers, nightly flows, sync on a timer).
	// One worker never takes Background work, so a click always finds a free worker; a Normal job waiting over 10 s is
	// taken like an Interactive one, so nothing starves.
	enum class TaskLane { Interactive, Normal, Background };
	const char* TaskLaneName(TaskLane lane);     // "interactive", "normal", "background"
	TaskLane DefaultLane(TaskKind kind);         // Index: Background; Checks: Background; Model: Background; Git, Ado: Normal; others Normal

	// How a job is submitted. key: jobs with the same non-empty key are one job while the first is still queued (a second
	// Submit returns the queued one's id and its job is dropped), e.g. "git.status:<repo>". stallSeconds: a running job that
	// reports no progress for this long shows as stalled in the Activity drawer (never killed); 0 = never.
	struct SubmitOptions
	{
		TaskLane lane = TaskLane::Normal;
		std::string key;
		double stallSeconds = 0.0;
		// A job the person can see and asked for (a chain, a test run, Bench, an agent job, a My runs card): it gets one entry in the
		// action log when it ends, and what it starts is logged with this source. Housekeeping jobs (indexing, syncs, status) leave it off.
		bool logAction = false;
		ActionSource actionSource = ActionSource::Person;
	};

	const char* TaskKindName(TaskKind kind);     // "index", "ado", "git", "checks", "atlas", "flow", "export", "model"
	const char* TaskStateName(TaskState state);  // "queued", "running", "done", "failed", "cancelled"
	bool IsFinished(TaskState state);

	// Below-normal priority for the calling thread, so background work does not slow the UI or APACE. Where the platform
	// has no such call it does nothing. Returns false when it could not be set.
	bool LowerCurrentThreadPriority();

	using TaskId = std::uint64_t;

	struct TaskInfo
	{
		TaskId id = 0;
		std::string title;
		TaskKind kind = TaskKind::Checks;
		TaskState state = TaskState::Queued;
		int done = 0;
		int total = 0;               // 0: unknown, show a busy bar
		double queuedAt = 0.0;       // seconds since 1970
		double startedAt = 0.0;      // 0 until it runs
		double finishedAt = 0.0;     // 0 until it ends
		std::string message;         // the last thing it said
		bool cancellable = false;
		TaskLane lane = TaskLane::Normal;
		double lastProgressAt = 0.0; // the last Update/Progress/Message, or startedAt
		bool stalled = false;        // running, and silent for longer than its stallSeconds
	};

	struct TaskSnapshot
	{
		std::vector<TaskInfo> active;    // queued and running, oldest first
		std::vector<TaskInfo> history;   // finished, newest first, at most the activity history setting
		bool paused = false;
		int poolSize = 0;
		std::uint64_t revision = 0;      // changes with every update; the UI redraws only when it moved
	};

	// From Settings › Performance (background_threads, background_priority, activity_history, pause_when_apace_busy).
	struct TaskHubSettings
	{
		int backgroundThreads = 3;         // 1 to 4: one is kept free of Background work, so two index runs can go at once
		bool belowNormalPriority = true;
		int historyLimit = 25;
		bool pauseWhenApaceBusy = true;    // the host reads this and calls Pause() and Resume(); the hub only holds the flag
	};

	class TaskHub;

	// What a job on the pool (or a registered task) gets to report and to ask.
	class TaskContext
	{
	public:
		TaskId Id() const { return id; }
		bool Cancelled() const { return (flag != nullptr && flag->load()); }
		// The flag Cancel sets, for work that looks at a plain flag (the index pipeline); null outside a task.
		const std::atomic<bool>* CancelFlag() const { return flag.get(); }
		bool ShouldPause() const;
		// Blocks while the hub is paused; false when the task was cancelled meanwhile.
		bool WaitWhilePaused() const;
		void Progress(int done, int total, const std::string& message = std::string()) const;
		void Message(const std::string& message) const;
		void Fail(const std::string& message) const;   // ends as Failed instead of Done

	private:
		friend class TaskHub;
		TaskHub* hub = nullptr;
		TaskId id = 0;
		std::shared_ptr<std::atomic<bool>> flag;
	};

	class TaskHub
	{
	public:
		using Job = std::function<void(TaskContext&)>;

		static TaskHub& Instance();   // the app's; tests make their own
		explicit TaskHub(const TaskHubSettings& settings = TaskHubSettings());
		~TaskHub();
		// Cancels what runs, refuses new jobs and joins every worker. The app calls it before statics are destroyed; safe to call again.
		void Shutdown();
		// One line per worker the last Shutdown joined ("task worker 3 joined after 12 ms"); the same lines go to the log. For tests and the exit log.
		std::vector<std::string> LastShutdownJoins() const;
		TaskHub(const TaskHub&) = delete;
		TaskHub& operator=(const TaskHub&) = delete;

		// Pool size and priority apply to jobs that start afterwards; a smaller pool lets its extra workers go when idle.
		void Configure(const TaskHubSettings& settings);
		TaskHubSettings Settings() const;

		// Runs on the shared pool. A job that is cancelled before it starts never runs and ends as Cancelled.
		TaskId Submit(const std::string& title, TaskKind kind, Job job);   // lane = DefaultLane(kind), no key
		TaskId Submit(const std::string& title, TaskKind kind, Job job, const SubmitOptions& options);

		// Work that keeps its own threads: listed as running at once. cancel is called (without the hub's lock) by Cancel().
		TaskId Register(const std::string& title, TaskKind kind, std::function<void()> cancel = nullptr);
		// Marks a registered task as user-visible (see SubmitOptions::logAction): its end is written to the action log.
		void LogAction(TaskId id, ActionSource source);
		TaskContext Context(TaskId id);   // to report into a registered task
		void Update(TaskId id, int done, int total, const std::string& message = std::string());
		void Finish(TaskId id, TaskState state = TaskState::Done, const std::string& message = std::string());

		bool Cancel(TaskId id);   // false when it is unknown or over
		void CancelAll();

		// Queued jobs wait; running ones go on unless they look at ShouldPause().
		void Pause();
		void Resume();
		// Test hook: replaces the clock (seconds since 1970) used for ageing, progress marks and stall checks. Empty restores
		// the system clock. Only the tests call this.
		static void SetClockForTests(std::function<double()> clock);

		bool Paused() const { return paused.load(); }
		bool ShouldPause() const { return paused.load(); }
		bool WaitWhilePaused(const std::atomic<bool>* cancel = nullptr);

		TaskSnapshot Snapshot() const;
		bool Find(TaskId id, TaskInfo& info) const;
		// For the rail badge, which asks every frame: jobs that run now (queued ones are not counted), without building a snapshot.
		int RunningCount() const;
		// The info of an active task without copying it; null when it is unknown or over.
		const TaskInfo* Peek(TaskId id) const;
		// True when anything changed since `seen` (a Revision() read earlier).
		bool Changed(std::uint64_t seen) const { return (revision.load() != seen); }
		std::uint64_t Revision() const { return revision.load(); }
		// Waits until no submitted job is queued or running; false on timeout. For tests and for quitting.
		bool WaitForIdle(double timeoutSeconds);

		// While alive, the calling pool worker counts as parked: a job that waits for a person holds its thread but not a
		// slot of the Background capacity. The hub may start one temporary extra worker per parked one (at most
		// kMaxExtraWorkers); they leave when idle once the scope ends. Off a worker thread of this hub it does nothing.
		class ParkScope
		{
		public:
			explicit ParkScope(TaskHub& hub);
			~ParkScope();
			ParkScope(const ParkScope&) = delete;
			ParkScope& operator=(const ParkScope&) = delete;

		private:
			TaskHub& hub;
			bool active = false;
		};
		static constexpr int kMaxExtraWorkers = 4;
		int ParkedCount() const;        // workers parked right now; for tests
		int LiveWorkerCount() const;    // pool workers alive, extra ones included; for tests

	private:
		friend class TaskContext;
		struct Entry
		{
			TaskInfo info;
			std::shared_ptr<std::atomic<bool>> flag = std::make_shared<std::atomic<bool>>(false);
			std::function<void()> cancel;
			Job job;
			bool failed = false;
			bool onPool = false;
			std::string key;
			double stallSeconds = 0.0;
			bool logAction = false;
			ActionSource actionSource = ActionSource::Person;
			std::mutex cancelMutex;            // held while cancel runs, so Finish can wait for a call in flight
			std::atomic<bool> over{ false };
		};

		void WorkerLoop(int number);
		void ReapWorkers();                                   // under the mutex
		void EnsureWorkers();                                 // under the mutex
		void Touch() { ++revision; }
		void FinishLocked(Entry& entry, TaskState state, const std::string& message);   // under the mutex
		static double Now();
		std::deque<std::shared_ptr<Entry>>::iterator PickLocked(int number);   // under the mutex; end() when nothing may start
		int TargetWorkersLocked() const;                                      // under the mutex: the pool plus one extra per parked worker, capped
		bool IsReservedWorker(int number) const;                              // under the mutex: never takes Background work
		TaskInfo InfoLocked(const Entry& entry) const;                        // under the mutex: info with the stall mark set

		mutable std::mutex mutex;
		std::condition_variable wake;        // new job, resume, shutdown
		std::condition_variable resumed;
		std::condition_variable idle;
		TaskHubSettings settings;
		std::map<TaskId, std::shared_ptr<Entry>> active;
		std::deque<std::shared_ptr<Entry>> queue;
		std::deque<TaskInfo> history;
		std::vector<std::string> shutdownJoins;   // under mutex
		std::map<int, std::thread> workers;   // by worker number; exited ones are reaped when the pool grows again
		std::vector<int> exitedWorkers;
		int liveWorkers = 0;
		int nextWorker = 0;
		int poolSize = 2;
		int parked = 0;                      // workers inside a ParkScope
		int running = 0;                     // pool jobs in progress
		bool stopping = false;
		TaskId nextId = 1;
		std::atomic<bool> paused{ false };
		std::atomic<std::uint64_t> revision{ 1 };
	};

	// Registers a task for its scope: Done at the end unless it was marked otherwise (an exception leaves it Failed).
	class ScopedTask
	{
	public:
		ScopedTask(TaskHub& hub, const std::string& title, TaskKind kind, std::function<void()> cancel = nullptr);
		~ScopedTask();
		ScopedTask(const ScopedTask&) = delete;
		ScopedTask& operator=(const ScopedTask&) = delete;

		TaskId Id() const { return id; }
		void Progress(int done, int total, const std::string& message = std::string()) { hub.Update(id, done, total, message); }
		void End(TaskState state, const std::string& message = std::string());

	private:
		TaskHub& hub;
		TaskId id;
		bool ended = false;
		int exceptionsAtStart;
	};
}
