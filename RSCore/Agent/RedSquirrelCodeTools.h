#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelFileStore.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelSearch.h"
#include "RedSquirrelSymbolStore.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	// What the code tools read. The stores must outlive the registry the tools are added to.
	struct CodeToolSources
	{
		CodeSearch& search;
		GraphQueries& graph;
		FileStore& files;
		SymbolStore& symbols;
		std::string repositoryId;
		std::filesystem::path root;
		int contextLines = 4;
		std::size_t maxResultCharacters = 6000;   // about 1500 tokens per tool result
	};

	// Read-only tools over the index, so the model checks facts instead of reading whole files:
	// search_symbols, read_symbol, read_code, find_text, search_docs, callers, callees,
	// class_hierarchy, file_overview.
	void AddCodeTools(ToolRegistry& registry, const CodeToolSources& sources);
}
