#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelFileStore.h"

namespace redsquirrel
{
	struct MemorySources
	{
		Database& database;
		FileStore& files;
		std::string repositoryId;
		std::filesystem::path root;
		std::filesystem::path dataFolder;   // where personal Atlas notes live (Notes/<repository>); empty: team pages only
	};

	// Memory and handoffs (area "memory"), shared by the app, Claude and Copilot through the same
	// commands, so what one learns the next can use without reading the code again:
	//   remember, recall, forget           personal, in RedSquirrel's database
	//   share_memory                       a person moves an entry to the team file (.redsquirrel/team-memory.jsonl)
	//   handoff_save, handoff_load, handoffs   leave work for the next session; changed files are named
	//   import_page                        a Markdown page (an agent's answer, a design doc) into the Atlas, personal or team
	// Entries about a file say "stale" once the file changed since they were written.
	void AddMemoryCommands(CommandRegistry& registry, const MemorySources& sources);
}
