#include "RSCore.h"

#include "RedSquirrelAppSettings.h"
#include "RedSquirrelIndexVersion.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelMigrations.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	RSCore& RSCore::Instance()
	{
		static RSCore core;
		return core;
	}

	void RSCore::Start(const CoreSettings& newSettings)
	{
		if (IsRunning())
			Stop();
		settings = newSettings;
		auto opened = std::make_unique<Database>(settings.storage.databaseFile);
		ApplyMigrations(opened->ForThisThread());
		CheckIndexSchema(opened->ForThisThread());   // a new install picks up this index; only a real schema change rebuilds
		database = std::move(opened);
		repositories = std::make_unique<RepositoryStore>(*database);
		workingSet = std::make_unique<WorkingSetStore>(*database);
		files = std::make_unique<FileStore>(*database);
		symbols = std::make_unique<SymbolStore>(*database);
		indexRuns = std::make_unique<IndexRunStore>(*database);
		facts = std::make_unique<FactStore>(*database);
		documents = std::make_unique<DocumentStore>(*database);
		graph = std::make_unique<GraphStore>(*database);
		profiles = std::make_unique<ProfileStore>(*database);
		conversations = std::make_unique<ConversationStore>(*database);
		flowRuns = std::make_unique<FlowRunStore>(*database);
		appConfig = std::make_unique<AppConfigStore>(*database);
		ApplyPerformanceSettings(*appConfig, settings.index);
		TaskHub::Instance().Configure(ReadTaskHubSettings(*appConfig));
		indexing = std::make_unique<IndexService>(*database, *repositories, IndexingStores(), *profiles, settings.index);
		Log(LogLevel::Info, "Started with " + ToUtf8(database->File()));
	}

	void RSCore::Stop()
	{
		indexing.reset();   // first: stops its threads while the stores still exist
		appConfig.reset();
		flowRuns.reset();
		conversations.reset();
		profiles.reset();
		graph.reset();
		documents.reset();
		facts.reset();
		indexRuns.reset();
		symbols.reset();
		files.reset();
		workingSet.reset();
		repositories.reset();
		database.reset();
	}
}
