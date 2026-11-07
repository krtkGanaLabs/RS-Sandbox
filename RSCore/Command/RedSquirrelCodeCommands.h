#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelFileStore.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelSearch.h"
#include "RedSquirrelSymbolStore.h"

namespace redsquirrel
{
	// What the code commands read. The stores must outlive the registry.
	struct CodeSources
	{
		CodeSearch& search;
		GraphQueries& graph;
		FileStore& files;
		SymbolStore& symbols;
		std::string repositoryId;
		std::filesystem::path root;
		int contextLines = 4;
		std::size_t maxResultCharacters = 6000;   // about 1500 tokens per result
	};

	// Read-only commands over the index (area "code"), so people, scripts and models check facts
	// instead of reading whole files: search_symbols, read_symbol, read_code, find_text,
	// search_docs, callers, callees, class_hierarchy, file_overview.
	void AddCodeCommands(CommandRegistry& registry, const CodeSources& sources);

	// Their names, the default tool list of an agent that reads code.
	const std::vector<std::string>& CodeCommandNames();
}
