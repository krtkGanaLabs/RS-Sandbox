#include "RedSquirrelIndexService.h"

#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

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
		IndexRun run;
		try
		{
			run = pipeline.Run(repository, { full, 0 }, [&](const IndexProgress& progress)
			{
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
		std::lock_guard<std::mutex> lock(mutex);
		entry->state.running = false;
		entry->state.lastRun = run;
		entry->atlas.reset();   // built again on the next request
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
