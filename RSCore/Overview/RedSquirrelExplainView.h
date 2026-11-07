#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelChat.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	// A picture of the code built from the index alone: the UI draws it, a report writes it as an
	// image, and a model reads it as short text. Every node points at a file and line.
	struct ExplainNode
	{
		std::string id;      // qualified name or module name, unique in the view
		std::string label;   // what the picture shows
		std::string group;   // module, for colour and grouping
		std::string relPath;
		int line = 0;
		int depth = 0;       // steps from the focus; 0 is the focus itself
		int weight = 0;      // symbols of a module, calls of a function
		bool focus = false;
	};

	struct ExplainEdge
	{
		std::string from;
		std::string to;
		std::string relation;   // CALLS, INCLUDES
		double confidence = 1.0;
		int count = 1;
	};

	struct ExplainView
	{
		std::string kind;      // "module_map", "call_flow", "impact"
		std::string title;
		std::string summary;   // one sentence, made from the data
		std::vector<ExplainNode> nodes;
		std::vector<ExplainEdge> edges;
		std::vector<std::string> notes;   // what was left out, so the picture is not mistaken for all of it
		std::string error;                // set when the view could not be made
	};

	struct ExplainLimits
	{
		int depth = 3;
		int maxNodes = 40;
		int perNode = 10;   // neighbours taken per node
	};

	// Modules and how much they include from each other.
	ExplainView ModuleMap(const Atlas& atlas, int maxModules = 24);
	// What a function calls, and what those call, down to the depth.
	ExplainView CallFlow(GraphQueries& graph, const std::string& repositoryId, const std::string& symbol, ExplainLimits limits = {});
	// Who calls a function, and who calls those: what may break when it changes.
	ExplainView Impact(GraphQueries& graph, const std::string& repositoryId, const std::string& symbol, ExplainLimits limits = {});

	Json ExplainToJson(const ExplainView& view);
	// Compact text for a model: the summary, then one line per edge.
	std::string ExplainToText(const ExplainView& view);
}
