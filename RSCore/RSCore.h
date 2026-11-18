#pragma once

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelConversationStore.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelDocumentStore.h"
#include "RedSquirrelFactStore.h"
#include "RedSquirrelFileStore.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelGraphStore.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelIndexService.h"
#include "RedSquirrelIndexRunStore.h"
#include "RedSquirrelRepositoryStore.h"
#include "RedSquirrelProfile.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelSymbolStore.h"
#include "RedSquirrelWorkingSetStore.h"

namespace redsquirrel
{
	class RSCore;

	// A background job's hold on the core (a TaskHub job: a session's Atlas, a pack export or import). While one is held,
	// Stop waits; once Stop has begun, Use gives an empty one, so no job reaches a store after it is gone.
	class CoreUse
	{
	public:
		CoreUse() = default;
		~CoreUse();
		CoreUse(CoreUse&& other) noexcept : core(other.core) { other.core = nullptr; }
		CoreUse& operator=(CoreUse&&) = delete;
		CoreUse(const CoreUse&) = delete;
		CoreUse& operator=(const CoreUse&) = delete;

		explicit operator bool() const { return (core != nullptr); }
		const std::atomic<bool>* StopFlag() const;   // set once Stop begins: long work ends early

	private:
		friend class RSCore;
		explicit CoreUse(RSCore* core) : core(core) {}
		RSCore* core = nullptr;
	};

	// The one entry point for the standalone app and the APACE plugin. It owns the
	// database and every service; the services themselves are plain classes.
	// Start and Stop belong to the thread that owns the app; the accessors may be used
	// from any thread while it runs.
	class RSCore
	{
	public:
		static RSCore& Instance();

		void Start(const CoreSettings& settings);   // opens the database and brings its schema up to date
		void Stop();
		bool IsRunning() const { return started.load(std::memory_order_acquire); }   // true once Start has built every service (any thread)
		// For a job on the TaskHub: check it, and keep it for as long as the job uses the stores.
		CoreUse Use();

		const CoreSettings& Settings() const { return settings; }
		// index.db: files, symbols, graph, facts, index runs. Its read connections also see app.db's tables (attached as
		// "app"), so code that reads both with plain SQL keeps working.
		Database& GetDatabase() { return *database; }
		Database& IndexDatabase() { return *database; }
		// app.db: settings, conversations, memory, ADO copy, repositories, flow runs. Small, written often.
		Database& AppDatabase() { return *appDatabase; }
		RepositoryStore& Repositories() { return *repositories; }
		WorkingSetStore& WorkingSet() { return *workingSet; }
		FileStore& Files() { return *files; }
		SymbolStore& Symbols() { return *symbols; }
		IndexRunStore& IndexRuns() { return *indexRuns; }
		FactStore& Facts() { return *facts; }
		DocumentStore& Documents() { return *documents; }
		GraphStore& Graph() { return *graph; }
		ProfileStore& Profiles() { return *profiles; }
		ConversationStore& Conversations() { return *conversations; }
		FlowRunStore& FlowRuns() { return *flowRuns; }
		AppConfigStore& AppConfig() { return *appConfig; }
		IndexService& Indexing() { return *indexing; }
		IndexStores IndexingStores() { return { *files, *symbols, *facts, *documents, *graph, *indexRuns }; }

		RSCore(const RSCore&) = delete;
		RSCore& operator=(const RSCore&) = delete;

	private:
		RSCore() = default;
		~RSCore() = default;

		friend class CoreUse;
		std::mutex useMutex;
		std::condition_variable useEnded;
		int users = 0;
		bool accepting = false;
		std::atomic<bool> stopping{ false };
		std::atomic<bool> started{ false };   // set last by Start, first cleared by Stop: a thread that sees it may use every accessor

		CoreSettings settings;
		std::unique_ptr<Database> appDatabase;
		std::unique_ptr<Database> database;   // the index file; after appDatabase so it is destroyed first
		std::unique_ptr<RepositoryStore> repositories;
		std::unique_ptr<WorkingSetStore> workingSet;
		std::unique_ptr<FileStore> files;
		std::unique_ptr<SymbolStore> symbols;
		std::unique_ptr<IndexRunStore> indexRuns;
		std::unique_ptr<FactStore> facts;
		std::unique_ptr<DocumentStore> documents;
		std::unique_ptr<GraphStore> graph;
		std::unique_ptr<ProfileStore> profiles;
		std::unique_ptr<ConversationStore> conversations;
		std::unique_ptr<FlowRunStore> flowRuns;
		std::unique_ptr<AppConfigStore> appConfig;
		std::unique_ptr<IndexService> indexing;   // last: it uses everything above
	};
}
