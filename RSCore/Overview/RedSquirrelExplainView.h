#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelChat.h"
#include "RedSquirrelGraphLayout.h"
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
		std::string how{};      // what kind of link a CALLS or USES edge is: virtual_override, hands_over, wakes, callback, reads, writes
	};

	// The words for a link that is not a plain call ("may run", "hands over"); empty for a plain call.
	const char* LinkLabel(std::string_view how);

	struct ExplainView
	{
		std::string kind;      // "module_map", "call_flow", "impact", "class_tree", "include_cycles", "file_impact"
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

	// A class with its base classes above and its derived classes below.
	ExplainView ClassTree(GraphQueries& graph, const std::string& repositoryId, const std::string& className, ExplainLimits limits = {});
	// Files that include each other in a circle, directly or through others.
	ExplainView IncludeCycles(Connection& connection, const std::string& repositoryId, int maxNodes = 60);
	// What depends on a file: the files that include it and the functions elsewhere that call into it.
	ExplainView FileDependents(GraphQueries& graph, const std::string& repositoryId, const std::string& relPath, int maxNodes = 40);

	// The picture a kind names, the same for the UI, the command and reports. Kinds: module_map,
	// call_flow, impact, class_tree, include_cycles, file_impact.
	ExplainView MakeExplainView(Database& database, GraphQueries& graph, const std::string& repositoryId, const std::string& kind,
		const std::string& target, ExplainLimits limits = {}, double minConfidence = 0.4);
	const std::vector<std::string>& ExplainKinds();

	// Positions for drawing: columns by distance from the focus where the view has one, else a force layout.
	GraphFigure FigureOf(const ExplainView& view);

	Json ExplainToJson(const ExplainView& view);
	ExplainView ExplainFromJson(const Json& json);
	// A static page: title, summary, the picture as inline SVG and a table of places. No script, no
	// network; every name from the repository is escaped.
	std::string ExplainToHtml(const ExplainView& view, const SvgColors& colors = {});
	// Mermaid flowchart text, for hosts that draw Mermaid (Claude, Copilot chat, Markdown viewers).
	// Weak edges are dashed; every label is escaped.
	std::string ExplainToMermaid(const ExplainView& view);
	// Compact text for a model: the summary, then one line per edge.
	std::string ExplainToText(const ExplainView& view);
}
