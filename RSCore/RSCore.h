#pragma once

#include <memory>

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
		bool IsRunning() const { return database != nullptr; }

		const CoreSettings& Settings() const { return settings; }
		Database& GetDatabase() { return *database; }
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

		CoreSettings settings;
		std::unique_ptr<Database> database;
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
