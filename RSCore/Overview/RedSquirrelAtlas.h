#pragma once

#include <map>
#include <string>
#include <vector>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// An overview of a code base from the index alone, no model: what is in here and where the
	// important parts are. The UI draws it and the starting context of a question quotes it.
	struct AtlasModule
	{
		std::string name;                     // the first two folder levels, "." for the root
		int files = 0;
		int symbols = 0;
		int classes = 0;
		std::map<std::string, int> includes;  // other module -> number of includes into it
	};

	struct AtlasSymbol
	{
		std::string name;
		std::string relPath;
		int line = 0;
		int count = 0;   // callers, callees or derived classes, by list
	};

	struct Atlas
	{
		std::vector<AtlasModule> modules;
		std::vector<AtlasSymbol> mostCalled;
		std::vector<AtlasSymbol> mostCalling;
		std::vector<AtlasSymbol> hierarchies;   // base classes with the most derived classes
		std::vector<AtlasSymbol> entryPoints;   // main, WinMain, DllMain, ...
	};

	// The module a file belongs to: its first two folder levels, "." at the root.
	std::string AtlasModuleOf(const std::string& relPath);

	Atlas BuildAtlas(Connection& connection, const std::string& repositoryId, double minConfidence = 0.4);
}
