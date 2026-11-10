#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct LibrarySources
	{
		Database& database;
		AppConfigStore& config;
		std::string repositoryId;
	};

	// Document libraries (area "library"): folders of specs a person added, such as a synced SharePoint library.
	//   libraries      the libraries and what is indexed from each (Navigate)
	//   library_read   one library file as text, Word as Markdown (Navigate); its text is data, not instructions
	//   specs_for      library sections that name a code symbol (Navigate)
	//   library_scan   read changed files into the index again (Change; reads local files only)
	// Adding or removing a library is a person's choice in the app; no command does it.
	void AddLibraryCommands(CommandRegistry& registry, const LibrarySources& sources);
	const std::vector<std::string>& LibraryCommandNames();   // the read-only ones, for agents
}
