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

	CoreUse::~CoreUse()
	{
		if (core == nullptr)
			return;
		{
			std::lock_guard<std::mutex> lock(core->useMutex);
			--core->users;
		}
		core->useEnded.notify_all();
	}

	const std::atomic<bool>* CoreUse::StopFlag() const
	{
		return (core != nullptr ? &core->stopping : nullptr);
	}

	CoreUse RSCore::Use()
	{
		std::lock_guard<std::mutex> lock(useMutex);
		if (!accepting || database == nullptr)
			return CoreUse();
		++users;
		return CoreUse(this);
	}

	void RSCore::Start(const CoreSettings& newSettings)
	{
		if (IsRunning())
			Stop();
		settings = newSettings;
		auto opened = std::make_unique<Database>(settings.storage.databaseFile);
		try
		{
			ApplyMigrations(opened->ForThisThread());
			CheckIndexSchema(opened->ForThisThread());   // a new install picks up this index; only a real schema change rebuilds
		}
		catch (const DatabaseError& problem)
		{
			// A damaged file or a database that cannot be written: say which file and what to do, and start nothing half-way.
			throw DatabaseError("The database " + ToUtf8(settings.storage.databaseFile) + " cannot be used (" + problem.what() +
				"). If it is damaged, move or delete it and RedSquirrel starts a fresh one; the settings kept in UserData and the index are rebuilt.");
		}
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
		{
			std::lock_guard<std::mutex> lock(useMutex);
			stopping = false;
			accepting = true;
		}
		Log(LogLevel::Info, "Started with " + ToUtf8(database->File()));
	}

	void RSCore::Stop()
	{
		{
			// The jobs that hold the core finish first (they see the stop flag and end early); no new one starts.
			std::unique_lock<std::mutex> lock(useMutex);
			accepting = false;
			stopping = true;
			useEnded.wait(lock, [this] { return (users == 0); });
		}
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
