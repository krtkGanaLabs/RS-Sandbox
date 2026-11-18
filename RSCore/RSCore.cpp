#include "RSCore.h"

#include "RedSquirrelAppSettings.h"
#include "RedSquirrelDatabaseFiles.h"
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
		const DatabaseFiles databaseFiles = DeriveDatabaseFiles(settings.storage.databaseFile);
		const auto cannotBeUsed = [this](const std::string& why)
		{
			// A damaged file or a database that cannot be written: say which file and what to do, and start nothing half-way.
			return DatabaseError("The database " + ToUtf8(settings.storage.databaseFile) + " cannot be used (" + why +
				"). If it is damaged, move or delete it and RedSquirrel starts a fresh one; the settings kept in UserData and the index are rebuilt.");
		};
		// The raw connections below open before any Database object exists: make the folders first (a new install).
		{
			std::error_code folderError;
			std::filesystem::create_directories(databaseFiles.index.parent_path(), folderError);
			std::filesystem::create_directories(databaseFiles.app.parent_path(), folderError);
		}
		// A single file from an older build becomes index.db and app.db; a failure leaves that file as it was.
		const SplitOutcome split = SplitLegacyDatabase(databaseFiles);
		if (!split.ok)
			throw cannotBeUsed(split.error);
		std::unique_ptr<Database> openedApp;
		std::unique_ptr<Database> openedIndex;
		try
		{
			{
				// On their own connections, which close at once: the attach of app.db to index.db comes after.
				Connection appConnection(databaseFiles.app);
				ApplyMigrations(appConnection, DatabaseKind::App);
				Connection indexConnection(databaseFiles.index);
				ApplyMigrations(indexConnection, DatabaseKind::Index);
				CheckIndexSchema(indexConnection);   // a new install picks up this index; only a real schema change rebuilds
			}
			openedApp = std::make_unique<Database>(databaseFiles.app);
			openedIndex = std::make_unique<Database>(databaseFiles.index);
			openedIndex->LinkApp(*openedApp);
			openedApp->ForThisThread();
			openedIndex->ForThisThread();   // opens, and attaches app.db: a damaged file fails here, before anything starts
		}
		catch (const DatabaseError& problem)
		{
			throw cannotBeUsed(problem.what());
		}
		appDatabase = std::move(openedApp);
		database = std::move(openedIndex);
		repositories = std::make_unique<RepositoryStore>(*database);
		repositories->EnsureMirrored();   // index.db refers to a row for every repository
		workingSet = std::make_unique<WorkingSetStore>(*database);
		files = std::make_unique<FileStore>(*database);
		symbols = std::make_unique<SymbolStore>(*database);
		indexRuns = std::make_unique<IndexRunStore>(*database);
		facts = std::make_unique<FactStore>(*database);
		documents = std::make_unique<DocumentStore>(*database);
		graph = std::make_unique<GraphStore>(*database);
		profiles = std::make_unique<ProfileStore>(*database);
		conversations = std::make_unique<ConversationStore>(*database);
		flowRuns = std::make_unique<FlowRunStore>(*appDatabase);
		appConfig = std::make_unique<AppConfigStore>(*database);
		appConfig->PreloadAll();   // one query now; later reads of a setting never touch the database
		ApplyPerformanceSettings(*appConfig, settings.index);
		TaskHub::Instance().Configure(ReadTaskHubSettings(*appConfig));
		indexing = std::make_unique<IndexService>(*database, *repositories, IndexingStores(), *profiles, settings.index);
		{
			std::lock_guard<std::mutex> lock(useMutex);
			stopping = false;
			accepting = true;
		}
		started.store(true, std::memory_order_release);
		Log(LogLevel::Info, "Started with " + ToUtf8(database->File()) + " and " + ToUtf8(appDatabase->File()));
	}

	void RSCore::Stop()
	{
		started.store(false, std::memory_order_release);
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
		database.reset();      // the index file first: its writer ends before the app file's
		appDatabase.reset();
	}
}
