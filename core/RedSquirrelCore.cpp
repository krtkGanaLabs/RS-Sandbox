#include "RedSquirrelCore.h"

#include "RedSquirrelLog.h"
#include "RedSquirrelMigrations.h"

namespace redsquirrel
{
	RedSquirrelCore& RedSquirrelCore::Instance()
	{
		static RedSquirrelCore core;
		return core;
	}

	void RedSquirrelCore::Start(const CoreSettings& newSettings)
	{
		if (IsRunning())
			Stop();
		settings = newSettings;
		auto opened = std::make_unique<Database>(settings.storage.databaseFile);
		ApplyMigrations(opened->ForThisThread());
		database = std::move(opened);
		repositories = std::make_unique<RepositoryStore>(*database);
		workingSet = std::make_unique<WorkingSetStore>(*database);
		Log(LogLevel::Info, "Started with " + database->File().string());
	}

	void RedSquirrelCore::Stop()
	{
		workingSet.reset();
		repositories.reset();
		database.reset();
	}
}
