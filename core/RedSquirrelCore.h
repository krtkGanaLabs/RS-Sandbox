#pragma once

#include <memory>

#include "RedSquirrelDatabase.h"
#include "RedSquirrelRepositoryStore.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelWorkingSetStore.h"

namespace redsquirrel
{
	// The one entry point for the standalone app and the APACE plugin. It owns the
	// database and every service; the services themselves are plain classes.
	// Start and Stop belong to the thread that owns the app; the accessors may be used
	// from any thread while it runs.
	class RedSquirrelCore
	{
	public:
		static RedSquirrelCore& Instance();

		void Start(const CoreSettings& settings);   // opens the database and brings its schema up to date
		void Stop();
		bool IsRunning() const { return database != nullptr; }

		const CoreSettings& Settings() const { return settings; }
		RepositoryStore& Repositories() { return *repositories; }
		WorkingSetStore& WorkingSet() { return *workingSet; }

		RedSquirrelCore(const RedSquirrelCore&) = delete;
		RedSquirrelCore& operator=(const RedSquirrelCore&) = delete;

	private:
		RedSquirrelCore() = default;
		~RedSquirrelCore() = default;

		CoreSettings settings;
		std::unique_ptr<Database> database;
		std::unique_ptr<RepositoryStore> repositories;
		std::unique_ptr<WorkingSetStore> workingSet;
	};
}
