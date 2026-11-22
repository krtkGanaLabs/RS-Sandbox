#include "RedSquirrelIndexService.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <string>

#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	// Lives in the hub's job: when the hub lets go of the job (after it ran, or dropped before it started because it
	// was cancelled or the hub stops), the repository's turn ends and the next one waiting is submitted.
	struct IndexService::Ticket
	{
		IndexService* service = nullptr;
		std::string repositoryId;
		bool ran = false;

		~Ticket()
		{
			if (service != nullptr)
				service->TurnEnded(repositoryId, ran);
		}
	};

	IndexService::IndexService(Database& database, RepositoryStore& repositories, const IndexStores& stores,
		ProfileStore& profiles, const IndexSettings& settings, TaskHub& hub)
		: database(database), repositories(repositories), stores(stores), profiles(profiles), settings(settings), hub(hub)
	{
	}

	IndexService::~IndexService()
	{
		StopAll();
	}

	IndexService::Repository& IndexService::Entry(const std::string& repositoryId)
	{
		std::unique_ptr<Repository>& entry = entries[repositoryId];
		if (!entry)
			entry = std::make_unique<Repository>();
		return *entry;
	}

	bool IndexService::QueueLocked(const std::string& repositoryId, const std::string& name, bool full, SeedFacts seed)
	{
		Repository& entry = Entry(repositoryId);
		if (entry.state.running)
			return false;
		entry.state.running = true;
		entry.state.queued = true;
		entry.state.progress = { "queued", 0, 0 };
		entry.full = full;
		entry.seed = std::move(seed);
		entry.name = name;
		entry.cancelAsked = false;
		waiting.push_back(repositoryId);
		PublishStatusLocked();
		return true;
	}

	bool IndexService::Start(const std::string& repositoryId, bool full)
	{
		const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
		if (!repository)
			return false;
		bool queued = false;
		{
			std::lock_guard<std::mutex> lock(mutex);
			queued = QueueLocked(repositoryId, repository->name, full);
		}
		if (queued)
			SubmitNext();
		return queued;
	}

	bool IndexService::StartFrom(const std::string& repositoryId, SeedFacts seed)
	{
		const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
		if (!repository)
			return false;
		bool queued = false;
		{
			std::lock_guard<std::mutex> lock(mutex);
			queued = QueueLocked(repositoryId, repository->name, false, std::move(seed));
		}
		if (queued)
			SubmitNext();
		return queued;
	}

	int IndexService::StartAll(const std::vector<std::string>& repositoryIds, bool full)
	{
		std::vector<RepositoryRecord> known;
		for (const std::string& id : repositoryIds)
			if (const std::optional<RepositoryRecord> repository = repositories.Get(id))
				known.push_back(*repository);
		int queued = 0;
		{
			std::lock_guard<std::mutex> lock(mutex);
			for (const RepositoryRecord& repository : known)
				if (QueueLocked(repository.id, repository.name, full))
					++queued;
		}
		if (queued > 0)
			SubmitNext();
		return queued;
	}

	void IndexService::SubmitNext()
	{
		const int cap = RunCap();
		for (;;)
		{
			std::string repositoryId;
			std::string name;
			bool full = false;
			SeedFacts seed;
			{
				std::lock_guard<std::mutex> lock(mutex);
				if (stopping || activeRuns >= cap || waiting.empty())
					return;
				repositoryId = waiting.front();
				waiting.pop_front();
				Repository& entry = Entry(repositoryId);
				entry.state.queued = false;
				entry.turnOpen = true;
				name = entry.name;
				full = entry.full;
				seed = std::move(entry.seed);
				++activeRuns;
				++outstanding;
				PublishStatusLocked();
			}
			auto ticket = std::make_shared<Ticket>();
			ticket->service = this;
			ticket->repositoryId = repositoryId;
			const TaskId task = hub.Submit("Index " + name, TaskKind::Index, [this, ticket, repositoryId, full, seed](TaskContext& context)
			{
				ticket->ran = true;
				RunIndex(repositoryId, full, seed, context);
			},
			SubmitOptions{ TaskLane::Background, std::string(), 0.0 });
			bool cancelNow = false;
			{
				std::lock_guard<std::mutex> lock(mutex);
				Repository& entry = Entry(repositoryId);
				if (entry.turnOpen)
				{
					entry.task = task;
					cancelNow = entry.cancelAsked;   // Stop came before the task had an id
				}
			}
			if (cancelNow)
				hub.Cancel(task);
		}   // the next waiting repository, while there is room
	}

	int IndexService::RunCap() const
	{
		// The hub keeps one worker free of Background work, so the runs it can carry at once are its pool less one.
		const int backgroundWorkers = (std::max)(1, hub.Settings().backgroundThreads - 1);
		return (std::min)(kMaxConcurrentRuns, backgroundWorkers);
	}

	void IndexService::TurnEnded(const std::string& repositoryId, bool ran)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			Repository& entry = Entry(repositoryId);
			entry.task = 0;
			entry.turnOpen = false;
			if (!ran)
			{
				// Dropped before it started (Stop on a held queue, or the hub going away): nothing ran, nothing changed.
				entry.state.running = false;
				entry.state.stopping = false;
				entry.state.progress = { "cancelled", 0, 0 };
				PublishStatusLocked();
			}
			--activeRuns;
		}
		SubmitNext();
		{
			std::lock_guard<std::mutex> lock(mutex);
			--outstanding;
		}
		turnEnded.notify_all();
	}

	void IndexService::RunIndex(const std::string& repositoryId, bool full, SeedFacts seed, const TaskContext& context)
	{
		IndexRun run;
		const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
		std::optional<IndexChange> pending;   // handed out once the state and the Atlas cache are current
		if (!repository)
		{
			run.status = IndexStatus::Failed;
			run.error = "The repository is no longer known";
		}
		else
		{
			{
				// The hub has given it a worker: it no longer waits (the line shows "Queued" only for runs that have not started).
				std::lock_guard<std::mutex> lock(mutex);
				Entry(repositoryId).state.progress = { "scanning", 0, 0 };
				PublishStatusLocked();
			}
			IndexPipeline pipeline(stores, settings);
			pipeline.SetHub(hub);
			pipeline.SetChangeHandler([&pending](const IndexChange& change) { pending = change; });
			try
			{
				// The phase and its count go to the Activity drawer and to the state the UI reads; nothing waits on the UI.
				auto lastPublished = std::chrono::steady_clock::now();
				std::string lastStage = "scanning";
				run = pipeline.Run(*repository, { full, 0, std::move(seed) }, [&](const IndexProgress& progress)
				{
					context.Progress(progress.done, progress.total, IndexStageLabel(progress.stage));
					std::lock_guard<std::mutex> lock(mutex);
					Entry(repositoryId).state.progress = progress;
					// The board is a copy of every repository's state: a new phase is published at once, a count at most ten times a second.
					const auto now = std::chrono::steady_clock::now();
					if (progress.stage != lastStage || now - lastPublished >= std::chrono::milliseconds(100))
					{
						lastStage = progress.stage;
						lastPublished = now;
						PublishStatusLocked();
					}
				}, context.CancelFlag());
			}
			catch (const std::exception& error)
			{
				// Whatever went wrong, the run is over: "running" must not stay set, or the UI waits forever.
				run.status = IndexStatus::Failed;
				run.error = error.what();
				Log(LogLevel::Error, "Indexing " + repository->name + " stopped: " + run.error);
			}
			if (run.status == IndexStatus::Completed)
			{
				try
				{
					repositories.MarkIndexed(repositoryId);
					profiles.Save(repositoryId, BuildProfile(database.ForThisThread(), repositoryId, FromUtf8(repository->rootPath)));
				}
				catch (const std::exception& error)
				{
					Log(LogLevel::Warning, std::string("Refreshing the repository profile failed; the index is fine: ") + error.what());
				}
			}
		}
		if (run.status == IndexStatus::Failed)
			context.Fail(run.error);
		{
			std::lock_guard<std::mutex> lock(mutex);
			Repository& entry = Entry(repositoryId);
			entry.state.running = false;
			entry.state.queued = false;
			entry.state.stopping = false;
			entry.state.progress = { run.status == IndexStatus::Completed ? "completed" : IndexStatusName(run.status), run.filesParsed, run.filesTotal };
			entry.state.lastRun = run;
			entry.atlas.reset();   // built again on the next request; until then readers keep the last one
			PublishStatusLocked();
		}
		if (pending)
			Publish(*pending);
	}

	int IndexService::Subscribe(IndexChangeHandler handler)
	{
		auto subscriber = std::make_shared<Subscriber>();
		subscriber->handler = std::move(handler);
		std::lock_guard<std::mutex> lock(subscriberMutex);
		subscribers[nextSubscription] = std::move(subscriber);
		return nextSubscription++;
	}

	void IndexService::Unsubscribe(int subscription)
	{
		std::shared_ptr<Subscriber> subscriber;
		{
			std::lock_guard<std::mutex> lock(subscriberMutex);
			const auto found = subscribers.find(subscription);
			if (found == subscribers.end())
				return;
			subscriber = found->second;
			subscribers.erase(found);
		}
		std::lock_guard<std::mutex> wait(subscriber->calling);   // a call in flight finishes first
		subscriber->removed = true;
	}

	void IndexService::Publish(const IndexChange& change)
	{
		std::vector<std::shared_ptr<Subscriber>> handlers;
		{
			std::lock_guard<std::mutex> lock(subscriberMutex);
			for (const auto& [id, subscriber] : subscribers)
				handlers.push_back(subscriber);
		}
		for (const std::shared_ptr<Subscriber>& subscriber : handlers)   // no lock of the service is held while a handler runs
		{
			std::lock_guard<std::mutex> calling(subscriber->calling);
			if (subscriber->removed)
				continue;
			try
			{
				subscriber->handler(change);
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("An index change handler stopped: ") + problem.what());   // the others still get the change
			}
			catch (...)
			{
				Log(LogLevel::Warning, "An index change handler stopped: unknown error");
			}
		}
	}

	void IndexService::Cancel(const std::string& repositoryId)
	{
		TaskId task = 0;
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = entries.find(repositoryId);
			if (found == entries.end())
				return;
			Repository& entry = *found->second;
			if (entry.state.queued)
			{
				// Still waiting for another repository's run: it leaves the line and never starts.
				waiting.erase(std::remove(waiting.begin(), waiting.end(), repositoryId), waiting.end());
				entry.state.queued = false;
				entry.state.running = false;
				entry.state.progress = { "cancelled", 0, 0 };
				PublishStatusLocked();
				return;
			}
			entry.cancelAsked = true;
			entry.state.stopping = entry.state.running;   // shown as "Stopping..." until the run has ended
			task = entry.task;
			PublishStatusLocked();
		}
		if (task != 0)
			hub.Cancel(task);   // fire and forget: the hub's flag is the one the pipeline looks at
	}

	void IndexService::PublishStatusLocked()
	{
		auto board = std::make_shared<IndexStatusBoard>();
		for (const auto& [id, entry] : entries)
			board->byRepository.emplace(id, entry->state);
		// Who is ahead of whom: the runs going now, then the line in order. Only the line moves, so only it is rewritten.
		int ahead = activeRuns;
		for (const std::string& id : waiting)
		{
			const auto found = board->byRepository.find(id);
			if (found != board->byRepository.end())
				found->second.queuePosition = ahead;
			++ahead;
		}
		statusBoard.Publish(std::move(board));
	}

	std::shared_ptr<const IndexStatusBoard> IndexService::StatusBoard() const
	{
		return statusBoard.Get();
	}

	std::uint64_t IndexService::StatusVersion() const
	{
		return statusBoard.Version();
	}

	IndexState IndexService::Snapshot(const std::string& repositoryId)
	{
		// No lock: the board is an immutable copy the service replaces whenever a state changes.
		const std::shared_ptr<const IndexStatusBoard> board = statusBoard.Get();
		if (!board)
			return IndexState();
		const auto found = board->byRepository.find(repositoryId);
		return (found == board->byRepository.end() ? IndexState() : found->second);
	}

	IndexState IndexService::State(const std::string& repositoryId)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			Repository& entry = Entry(repositoryId);
			if (entry.state.lastRun || entry.state.running)
				return entry.state;
		}
		// The last run from before this start, read without the lock: a run's progress must never wait on a read.
		std::optional<IndexRun> latest = stores.runs.Latest(repositoryId);
		std::lock_guard<std::mutex> lock(mutex);
		Repository& entry = Entry(repositoryId);
		if (!entry.state.lastRun && !entry.state.running)
		{
			entry.state.lastRun = std::move(latest);
			PublishStatusLocked();
		}
		return entry.state;
	}

	void IndexService::Watch(const std::string& repositoryId)
	{
		if (!settings.watch)
			return;
		{
			std::lock_guard<std::mutex> lock(mutex);
			Repository& entry = Entry(repositoryId);
			if (stopping || entry.watcher || entry.watchAsked)
				return;
			entry.watchAsked = true;
			++outstanding;   // StopAll waits for the setup as for a run
		}
		// Ends the setup's share of `outstanding` however the hub lets go of the job (ran, or dropped when cancelled).
		struct SetupDone
		{
			IndexService* service = nullptr;
			std::string repositoryId;
			~SetupDone()
			{
				{
					std::lock_guard<std::mutex> lock(service->mutex);
					Repository& entry = service->Entry(repositoryId);
					entry.watchAsked = false;
					entry.watchTask = 0;
					--service->outstanding;
				}
				service->turnEnded.notify_all();
			}
		};
		auto done = std::make_shared<SetupDone>();
		done->service = this;
		done->repositoryId = repositoryId;
		const TaskId task = hub.Submit("Watch for changes", TaskKind::Index, [this, repositoryId, done](TaskContext& context)
		{
			if (context.Cancelled())
				return;
			const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
			if (!repository)
				return;
			IndexWatcher::Callbacks callbacks;
			callbacks.filesChanged = [this, repositoryId]
			{
				if (!Start(repositoryId))
					return false;   // busy: asked again on the next poll
				std::lock_guard<std::mutex> lock(mutex);
				++Entry(repositoryId).state.fileChanges;
				PublishStatusLocked();
				return true;
			};
			callbacks.projectsChanged = [this, repositoryId]
			{
				std::lock_guard<std::mutex> lock(mutex);
				++Entry(repositoryId).state.projectChanges;
				PublishStatusLocked();
			};
			// The first look at the whole tree happens here, without the lock: Snapshot is read every frame.
			// The task's flag ends the walk early when StopAll cancels it, so a big tree never holds up the app's stop.
			auto watcher = std::make_unique<IndexWatcher>(FromUtf8(repository->rootPath), FileRules(settings), std::move(callbacks),
				settings.watchSettleSeconds, nullptr, context.CancelFlag());
			std::lock_guard<std::mutex> lock(mutex);
			Repository& entry = Entry(repositoryId);
			if (stopping || context.Cancelled() || watcher->Stopped() || entry.watcher)
				return;   // the unused watcher goes after the lock, it never started
			entry.watcher = std::move(watcher);
			entry.watcher->Start(settings.watchIntervalSeconds);
		},
		SubmitOptions{ TaskLane::Background, std::string(), 0.0 });
		std::lock_guard<std::mutex> lock(mutex);
		Repository& entry = Entry(repositoryId);
		if (entry.watchAsked)
			entry.watchTask = task;
	}

	std::shared_ptr<const Atlas> IndexService::AtlasOf(const std::string& repositoryId)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			if (const std::shared_ptr<const Atlas>& cached = Entry(repositoryId).atlas)
				return cached;
		}
		auto atlas = std::make_shared<const Atlas>(BuildAtlas(database.ForThisThread(), repositoryId));
		std::lock_guard<std::mutex> lock(mutex);
		Entry(repositoryId).atlas = atlas;
		return atlas;
	}

	void IndexService::StopAll()
	{
		// Watchers first, so no new run starts; then the waiting line goes, the runs on the hub are cancelled, and this
		// waits until the hub has let go of each (a run takes the lock to report its result, so no lock is held here).
		// `stopping` first, in the same lock as the watchers are listed: a watcher set up meanwhile is not installed.
		std::vector<IndexWatcher*> watchers;
		{
			std::lock_guard<std::mutex> lock(mutex);
			stopping = true;
			for (auto& [id, entry] : entries)
				if (entry->watcher)
					watchers.push_back(entry->watcher.get());
		}
		for (IndexWatcher* watcher : watchers)
			watcher->Stop();
		std::vector<TaskId> tasks;
		{
			std::lock_guard<std::mutex> lock(mutex);
			for (const std::string& id : waiting)
			{
				Repository& entry = Entry(id);
				entry.state.queued = false;
				entry.state.running = false;
			}
			waiting.clear();
			PublishStatusLocked();
			for (auto& [id, entry] : entries)
			{
				entry->cancelAsked = true;
				if (entry->task != 0)
					tasks.push_back(entry->task);
				if (entry->watchTask != 0)
					tasks.push_back(entry->watchTask);
			}
		}
		for (const TaskId task : tasks)
			hub.Cancel(task);
		std::unique_lock<std::mutex> lock(mutex);
		turnEnded.wait(lock, [this] { return (outstanding == 0); });
		// Listed again: nothing new can have come (stopping was set first), but no watcher may outlive this.
		for (auto& [id, entry] : entries)
			if (entry->watcher)
				entry->watcher->Stop();
		entries.clear();
		PublishStatusLocked();
		stopping = false;
	}
}
