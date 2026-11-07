#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	struct ViewSources
	{
		Database& database;
		GraphQueries& graph;
		std::string repositoryId;
		double minConfidence = 0.4;
		std::filesystem::path root;   // for review_changes, which reads git
	};

	// Pictures of the code from the index (area "view"): explain_view gives a module map, a call
	// flow or an impact view as short text for models and as nodes and edges for the UI and reports;
	// review_changes turns the branch's change into one review file (.rsreview.md).
	void AddViewCommands(CommandRegistry& registry, const ViewSources& sources);
}
