#include "RedSquirrelExplainView.h"

#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace redsquirrel
{
	namespace
	{
		// Breadth first from the focus over callees or callers, bounded by depth and node count.
		ExplainView Walk(GraphQueries& graph, const std::string& repositoryId, const std::string& symbol, ExplainLimits limits, bool callers)
		{
			ExplainView view;
			view.kind = callers ? "impact" : "call_flow";
			const std::optional<GraphRow> focus = graph.Locate(repositoryId, symbol);
			if (!focus)
			{
				view.error = "No symbol called " + symbol + "; try search_symbols";
				return view;
			}
			view.title = (callers ? "Who depends on " : "What ") + focus->name + (callers ? "" : " calls");
			view.nodes.push_back({ focus->name, focus->name, AtlasModuleOf(focus->relPath), focus->relPath, focus->line, 0, 0, true });

			std::map<std::string, std::size_t> indexOf = { { focus->name, 0 } };
			std::set<std::pair<std::string, std::string>> linked;
			std::deque<std::string> queue = { focus->name };
			bool cut = false;
			int weakest = 100;
			while (!queue.empty())
			{
				const std::string current = queue.front();
				queue.pop_front();
				const int depth = view.nodes[indexOf[current]].depth;
				if (depth >= limits.depth)
					continue;
				const std::vector<GraphRow> rows = callers ? graph.CallersOf(repositoryId, current, limits.perNode + 1)
														   : graph.CalleesOf(repositoryId, current, limits.perNode + 1);
				if (static_cast<int>(rows.size()) > limits.perNode)
					cut = true;
				for (std::size_t index = 0; index < rows.size() && static_cast<int>(index) < limits.perNode; ++index)
				{
					const GraphRow& row = rows[index];
					if (row.name == current)
						continue;   // recursion
					auto known = indexOf.find(row.name);
					if (known == indexOf.end())
					{
						if (static_cast<int>(view.nodes.size()) >= limits.maxNodes)
						{
							cut = true;
							continue;
						}
						known = indexOf.emplace(row.name, view.nodes.size()).first;
						view.nodes.push_back({ row.name, row.name, AtlasModuleOf(row.relPath), row.relPath, row.line, depth + 1, 0, false });
						queue.push_back(row.name);
					}
					const std::string from = callers ? row.name : current;
					const std::string to = callers ? current : row.name;
					if (!linked.insert({ from, to }).second)
						continue;
					view.edges.push_back({ from, to, "CALLS", row.confidence, 1 });
					++view.nodes[known->second].weight;
					weakest = std::min(weakest, static_cast<int>(row.confidence * 100 + 0.5));
				}
			}

			std::set<std::string> modules;
			int deepest = 0;
			for (const ExplainNode& node : view.nodes)
			{
				modules.insert(node.group);
				deepest = std::max(deepest, node.depth);
			}
			const int others = static_cast<int>(view.nodes.size()) - 1;
			if (others == 0)
				view.summary = focus->name + (callers ? " has no known callers." : " calls nothing the index knows.");
			else
				view.summary = focus->name + (callers ? " is reached from " : " reaches ") + std::to_string(others) + (others == 1 ? " function in " : " functions in ") +
					std::to_string(modules.size()) + (modules.size() == 1 ? " module" : " modules") + ", up to " + std::to_string(deepest) +
					(deepest == 1 ? " step" : " steps") + (callers ? " away." : " deep.");
			if (cut)
				view.notes.push_back("Cut at " + std::to_string(limits.maxNodes) + " functions and " + std::to_string(limits.perNode) + " per function");
			if (weakest < 100 && !view.edges.empty())
				view.notes.push_back("Some calls are inferred (confidence down to 0." + std::to_string(weakest / 10) + std::to_string(weakest % 10) + ")");
			return view;
		}
	}

	ExplainView ModuleMap(const Atlas& atlas, int maxModules)
	{
		ExplainView view;
		view.kind = "module_map";
		view.title = "Modules";
		std::vector<const AtlasModule*> modules;
		for (const AtlasModule& module : atlas.modules)
			modules.push_back(&module);
		std::sort(modules.begin(), modules.end(), [](const AtlasModule* left, const AtlasModule* right) {
			return left->symbols != right->symbols ? left->symbols > right->symbols : left->name < right->name;
		});
		if (static_cast<int>(modules.size()) > maxModules)
		{
			view.notes.push_back("The " + std::to_string(maxModules) + " largest of " + std::to_string(modules.size()) + " modules");
			modules.resize(static_cast<std::size_t>(maxModules));
		}
		std::set<std::string> shown;
		for (const AtlasModule* module : modules)
		{
			view.nodes.push_back({ module->name, module->name, module->name, module->name, 0, 0, module->symbols, false });
			shown.insert(module->name);
		}
		std::map<std::string, int> includedBy;   // module -> modules that include it
		for (const AtlasModule* module : modules)
			for (const auto& [target, count] : module->includes)
				if (target != module->name && shown.count(target))
				{
					view.edges.push_back({ module->name, target, "INCLUDES", 1.0, count });
					++includedBy[target];
				}
		if (view.nodes.empty())
		{
			view.summary = "Nothing is indexed yet.";
			return view;
		}
		std::string mostUsed;
		int users = 0;
		for (const auto& [name, count] : includedBy)
			if (count > users)
			{
				mostUsed = name;
				users = count;
			}
		view.summary = std::to_string(view.nodes.size()) + " modules; the largest is " + view.nodes.front().label + " (" +
			std::to_string(view.nodes.front().weight) + " symbols)" +
			(mostUsed.empty() ? "." : ", and " + mostUsed + " is included by " + std::to_string(users) + " others.");
		return view;
	}

	ExplainView CallFlow(GraphQueries& graph, const std::string& repositoryId, const std::string& symbol, ExplainLimits limits)
	{
		return Walk(graph, repositoryId, symbol, limits, false);
	}

	ExplainView Impact(GraphQueries& graph, const std::string& repositoryId, const std::string& symbol, ExplainLimits limits)
	{
		return Walk(graph, repositoryId, symbol, limits, true);
	}

	Json ExplainToJson(const ExplainView& view)
	{
		Json nodes = Json::array();
		for (const ExplainNode& node : view.nodes)
			nodes.push_back({ { "id", node.id }, { "label", node.label }, { "group", node.group }, { "path", node.relPath },
				{ "line", node.line }, { "depth", node.depth }, { "weight", node.weight }, { "focus", node.focus } });
		Json edges = Json::array();
		for (const ExplainEdge& edge : view.edges)
			edges.push_back({ { "from", edge.from }, { "to", edge.to }, { "relation", edge.relation }, { "confidence", edge.confidence },
				{ "count", edge.count } });
		return { { "kind", view.kind }, { "title", view.title }, { "summary", view.summary }, { "nodes", nodes }, { "edges", edges },
			{ "notes", view.notes } };
	}

	std::string ExplainToText(const ExplainView& view)
	{
		if (!view.error.empty())
			return view.error;
		std::map<std::string, const ExplainNode*> byId;
		for (const ExplainNode& node : view.nodes)
			byId[node.id] = &node;
		std::set<std::string> placed;   // a location is written once, the first time its node appears
		const auto where = [&](const std::string& id) {
			const auto found = byId.find(id);
			if (found == byId.end() || found->second->line == 0 || !placed.insert(id).second)
				return id;
			return (id + " (" + found->second->relPath + ":" + std::to_string(found->second->line) + ")");
		};
		std::string text = view.title + "\n" + view.summary + "\n";
		for (const ExplainEdge& edge : view.edges)
			text += where(edge.from) + " " + edge.relation + " " + where(edge.to) +
				(edge.count > 1 ? " x" + std::to_string(edge.count) : std::string()) + "\n";
		for (const std::string& note : view.notes)
			text += "Note: " + note + "\n";
		return text;
	}
}
