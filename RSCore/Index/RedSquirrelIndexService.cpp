#include "RedSquirrelIndexService.h"

#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	IndexService::IndexService(Database& database, RepositoryStore& repositories, const IndexStores& stores,
		ProfileStore& profiles, const IndexSettings& settings)
		: database(database), repositories(repositories), stores(stores), profiles(profiles), settings(settings)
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

	bool IndexService::Start(const std::string& repositoryId, bool full)
	{
		const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
		if (!repository)
			return false;
		std::lock_guard<std::mutex> lock(mutex);
		Repository& entry = Entry(repositoryId);
		if (entry.state.running)
			return false;
		if (entry.run.joinable())
			entry.run.join();   // the previous run has finished; reap its thread
		entry.state.running = true;
		entry.state.progress = { "queued", 0, 0 };
		entry.cancel = false;
		entry.run = std::jthread([this, repositoryId, record = *repository, full] { RunIndex(repositoryId, record, full); });
		return true;
	}

	void IndexService::RunIndex(const std::string& repositoryId, const RepositoryRecord& repository, bool full)
	{
		Repository* entry = nullptr;
		{
			std::lock_guard<std::mutex> lock(mutex);
			entry = &Entry(repositoryId);
		}
		IndexPipeline pipeline(stores, settings);
		std::optional<IndexChange> pending;   // handed out once the state and the Atlas cache are current
		pipeline.SetChangeHandler([&pending](const IndexChange& change) { pending = change; });
		IndexRun run;
		// Listed in the Activity drawer. Parsing keeps its own threads; the task only shows progress and stops the run.
		// The cancel function sets the flag directly: it must not take the service's lock, the task ends under it.
		TaskHub& hub = TaskHub::Instance();
		std::atomic<bool>* cancelFlag = &entry->cancel;
		ScopedTask task(hub, "Index " + repository.name, TaskKind::Index, [cancelFlag] { *cancelFlag = true; });
		try
		{
			if (hub.ShouldPause())
			{
				hub.Update(task.Id(), 0, 0, "Waiting: background work is held");
				hub.WaitWhilePaused(&entry->cancel);
			}
			run = pipeline.Run(repository, { full, 0 }, [&](const IndexProgress& progress)
			{
				hub.Update(task.Id(), progress.done, progress.total, progress.stage);
				std::lock_guard<std::mutex> lock(mutex);
				entry->state.progress = progress;
			}, &entry->cancel);
		}
		catch (const std::exception& error)
		{
			// Whatever went wrong, the run is over: "running" must not stay set, or the UI waits forever.
			run.status = IndexStatus::Failed;
			run.error = error.what();
			Log(LogLevel::Error, "Indexing " + repository.name + " stopped: " + run.error);
		}
		if (run.status == IndexStatus::Completed)
		{
			try
			{
				repositories.MarkIndexed(repositoryId);
				profiles.Save(repositoryId, BuildProfile(database.ForThisThread(), repositoryId, FromUtf8(repository.rootPath)));
			}
			catch (const std::exception& error)
			{
				Log(LogLevel::Warning, std::string("Refreshing the repository profile failed; the index is fine: ") + error.what());
			}
		}
		if (run.status == IndexStatus::Cancelled)
			task.End(TaskState::Cancelled);
		else if (run.status == IndexStatus::Failed)
			task.End(TaskState::Failed, run.error);
		{
			std::lock_guard<std::mutex> lock(mutex);
			entry->state.running = false;
			entry->state.lastRun = run;
			entry->atlas.reset();   // built again on the next request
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
			if (!subscriber->removed)
				subscriber->handler(change);
		}
	}

	void IndexService::Cancel(const std::string& repositoryId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		const auto found = entries.find(repositoryId);
		if (found != entries.end())
			found->second->cancel = true;
	}

	IndexState IndexService::State(const std::string& repositoryId)
	{
		std::lock_guard<std::mutex> lock(mutex);
		Repository& entry = Entry(repositoryId);
		if (!entry.state.lastRun && !entry.state.running)
			entry.state.lastRun = stores.runs.Latest(repositoryId);
		return entry.state;
	}

	void IndexService::Watch(const std::string& repositoryId)
	{
		if (!settings.watch)
			return;
		const std::optional<RepositoryRecord> repository = repositories.Get(repositoryId);
		if (!repository)
			return;
		std::lock_guard<std::mutex> lock(mutex);
		Repository& entry = Entry(repositoryId);
		if (entry.watcher)
			return;
		IndexWatcher::Callbacks callbacks;
		callbacks.filesChanged = [this, repositoryId]
		{
			if (!Start(repositoryId))
				return false;   // busy: asked again on the next poll
			std::lock_guard<std::mutex> lock(mutex);
			++Entry(repositoryId).state.fileChanges;
			return true;
		};
		callbacks.projectsChanged = [this, repositoryId]
		{
			std::lock_guard<std::mutex> lock(mutex);
			++Entry(repositoryId).state.projectChanges;
		};
		entry.watcher = std::make_unique<IndexWatcher>(FromUtf8(repository->rootPath), FileRules(settings), std::move(callbacks),
			settings.watchSettleSeconds);
		entry.watcher->Start(settings.watchIntervalSeconds);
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
		// Watchers first, so no new run starts; then cancel and wait for the runs. The joins happen
		// outside the lock, because a finishing run takes it to report its result.
		std::vector<Repository*> all;
		{
			std::lock_guard<std::mutex> lock(mutex);
			for (auto& [id, entry] : entries)
				all.push_back(entry.get());
		}
		for (Repository* entry : all)
			if (entry->watcher)
				entry->watcher->Stop();
		for (Repository* entry : all)
			entry->cancel = true;
		for (Repository* entry : all)
			if (entry->run.joinable())
				entry->run.join();
		std::lock_guard<std::mutex> lock(mutex);
		entries.clear();
	}
}
