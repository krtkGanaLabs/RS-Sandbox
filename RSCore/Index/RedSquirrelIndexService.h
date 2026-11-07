#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelIndexWatcher.h"
#include "RedSquirrelProfile.h"

namespace redsquirrel
{
	struct IndexState
	{
		bool running = false;
		IndexProgress progress;
		std::optional<IndexRun> lastRun;
		int fileChanges = 0;      // counters the UI compares to know what to reload
		int projectChanges = 0;
	};

	// Runs index runs in the background, one at a time per repository, keeps the watcher and the
	// atlas of each repository, and refreshes the profile after every run. Any thread.
	class IndexService
	{
	public:
		IndexService(Database& database, RepositoryStore& repositories, const IndexStores& stores, ProfileStore& profiles,
			const IndexSettings& settings);
		~IndexService();
		IndexService(const IndexService&) = delete;
		IndexService& operator=(const IndexService&) = delete;

		bool Start(const std::string& repositoryId, bool full = false);   // false while one runs or when unknown
		void Cancel(const std::string& repositoryId);
		IndexState State(const std::string& repositoryId);
		void Watch(const std::string& repositoryId);   // reindex changes in the background from now on
		std::shared_ptr<const Atlas> AtlasOf(const std::string& repositoryId);
		void StopAll();

	private:
		struct Repository
		{
			IndexState state;
			std::atomic<bool> cancel{ false };
			std::jthread run;
			std::unique_ptr<IndexWatcher> watcher;
			std::shared_ptr<const Atlas> atlas;
		};

		Repository& Entry(const std::string& repositoryId);   // under the mutex
		void RunIndex(const std::string& repositoryId, const RepositoryRecord& repository, bool full);

		Database& database;
		RepositoryStore& repositories;
		IndexStores stores;
		ProfileStore& profiles;
		const IndexSettings& settings;
		std::mutex mutex;
		std::unordered_map<std::string, std::unique_ptr<Repository>> entries;
	};
}
