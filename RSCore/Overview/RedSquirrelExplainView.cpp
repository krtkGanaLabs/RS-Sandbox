#include "RedSquirrelExplainView.h"

#include <algorithm>
#include <cctype>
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
				std::vector<GraphRow> rows = callers ? graph.CallersOf(repositoryId, current, limits.perNode + 1)
													 : graph.CalleesOf(repositoryId, current, limits.perNode + 1);
				if (callers)   // a data member is reached through the functions that read or write it
				{
					const std::vector<GraphRow> users = graph.UsersOf(repositoryId, current, limits.perNode + 1);
					rows.insert(rows.begin(), users.begin(), users.end());
				}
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
					view.edges.push_back({ from, to, row.relation.empty() ? "CALLS" : row.relation, row.confidence, 1, LinkLabel(row.detail)[0] ? row.detail : "" });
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

	const char* LinkLabel(std::string_view how)
	{
		if (how == "virtual_override")
			return "may run";
		if (how == "hands_over")
			return "hands over";
		if (how == "wakes")
			return "wakes";
		if (how == "callback")
			return "calls back";
		if (how == "reads")
			return "reads";
		if (how == "writes")
			return "writes";
		return "";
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

	ExplainView ClassTree(GraphQueries& graph, const std::string& repositoryId, const std::string& className, ExplainLimits limits)
	{
		ExplainView view;
		view.kind = "class_tree";
		const std::optional<GraphRow> focus = graph.Locate(repositoryId, className);
		if (!focus || (focus->detail != "class" && focus->detail != "struct"))
		{
			view.error = "No class called " + className + "; try search_symbols";
			return view;
		}
		view.title = "Class tree of " + focus->name;
		view.nodes.push_back({ focus->name, focus->name, AtlasModuleOf(focus->relPath), focus->relPath, focus->line, 0, 0, true });
		std::map<std::string, std::size_t> indexOf = { { focus->name, 0 } };
		bool cut = false;
		int bases = 0;
		int derived = 0;
		for (const bool upwards : { true, false })
		{
			std::deque<std::pair<std::string, int>> queue = { { focus->name, 0 } };
			while (!queue.empty())
			{
				const auto [current, depth] = queue.front();
				queue.pop_front();
				if (depth >= limits.depth)
					continue;
				const std::vector<GraphRow> rows = upwards ? graph.ClassAncestors(repositoryId, current, limits.perNode * 4)
														   : graph.ClassDescendants(repositoryId, current, limits.perNode * 4);
				for (const GraphRow& row : rows)
				{
					if (row.distance != 1)
						continue;   // only the direct ones; the walk takes the next step
					if (!indexOf.count(row.name))
					{
						if (static_cast<int>(view.nodes.size()) >= limits.maxNodes)
						{
							cut = true;
							continue;
						}
						indexOf[row.name] = view.nodes.size();
						view.nodes.push_back({ row.name, row.name, AtlasModuleOf(row.relPath), row.relPath, row.line, upwards ? -(depth + 1) : depth + 1, 0, false });
						queue.push_back({ row.name, depth + 1 });
						++(upwards ? bases : derived);
					}
					view.edges.push_back({ upwards ? current : row.name, upwards ? row.name : current, "INHERITS", 1.0, 1 });
				}
			}
		}
		view.summary = focus->name + " has " + std::to_string(bases) + (bases == 1 ? " base class" : " base classes") + " and " +
			std::to_string(derived) + (derived == 1 ? " derived class." : " derived classes.");
		if (cut)
			view.notes.push_back("Cut at " + std::to_string(limits.maxNodes) + " classes");
		return view;
	}

	ExplainView IncludeCycles(Connection& connection, const std::string& repositoryId, int maxNodes)
	{
		ExplainView view;
		view.kind = "include_cycles";
		view.title = "Include cycles";
		std::map<std::string, std::vector<std::string>> includes;
		Statement row = connection.Prepare("SELECT source.rel_path, target.rel_path FROM graph_edges e JOIN files source ON source.id = e.src_id "
			"JOIN files target ON target.id = e.dst_id WHERE e.type = 'INCLUDES' AND e.repo_id = ? AND source.id <> target.id");
		row.Bind(1, repositoryId);
		while (row.Step())
		{
			includes[row.Text(0)].push_back(row.Text(1));
			includes[row.Text(1)];
		}

		// Tarjan's strongly connected components, without recursion so deep include chains cannot overflow the stack.
		std::map<std::string, int> order;
		std::map<std::string, int> lowest;
		std::set<std::string> onStack;
		std::vector<std::string> stack;
		std::vector<std::vector<std::string>> cycles;
		int counter = 0;
		for (const auto& [start, unused] : includes)
		{
			if (order.count(start))
				continue;
			std::vector<std::pair<std::string, std::size_t>> work = { { start, 0 } };
			order[start] = lowest[start] = counter++;
			stack.push_back(start);
			onStack.insert(start);
			while (!work.empty())
			{
				auto& [file, next] = work.back();
				const std::vector<std::string>& targets = includes[file];
				if (next < targets.size())
				{
					const std::string target = targets[next++];
					if (!order.count(target))
					{
						order[target] = lowest[target] = counter++;
						stack.push_back(target);
						onStack.insert(target);
						work.push_back({ target, 0 });
					}
					else if (onStack.count(target))
						lowest[file] = std::min(lowest[file], order[target]);
					continue;
				}
				const std::string finished = file;
				work.pop_back();
				if (!work.empty())
					lowest[work.back().first] = std::min(lowest[work.back().first], lowest[finished]);
				if (lowest[finished] != order[finished])
					continue;
				std::vector<std::string> component;
				std::string member;
				do
				{
					member = stack.back();
					stack.pop_back();
					onStack.erase(member);
					component.push_back(member);
				} while (member != finished);
				if (component.size() > 1)
					cycles.push_back(std::move(component));
			}
		}

		std::set<std::string> shown;
		for (std::size_t index = 0; index < cycles.size(); ++index)
			for (const std::string& file : cycles[index])
			{
				if (static_cast<int>(view.nodes.size()) >= maxNodes)
					break;
				view.nodes.push_back({ file, file, "cycle " + std::to_string(index + 1), file, 0, 0, 0, false });
				shown.insert(file);
			}
		for (const std::string& file : shown)
			for (const std::string& target : includes[file])
				if (shown.count(target))
					view.edges.push_back({ file, target, "INCLUDES", 1.0, 1 });
		std::size_t inCycles = 0;
		for (const std::vector<std::string>& cycle : cycles)
			inCycles += cycle.size();
		view.summary = cycles.empty() ? "No include cycles."
			: std::to_string(cycles.size()) + (cycles.size() == 1 ? " include cycle" : " include cycles") + " with " +
				std::to_string(inCycles) + " files.";
		if (static_cast<int>(inCycles) > maxNodes)
			view.notes.push_back("Showing " + std::to_string(maxNodes) + " of " + std::to_string(inCycles) + " files");
		return view;
	}

	ExplainView FileDependents(GraphQueries& graph, const std::string& repositoryId, const std::string& relPath, int maxNodes)
	{
		ExplainView view;
		view.kind = "file_impact";
		view.title = "What depends on " + relPath;
		const FileImpact impact = graph.ImpactOfFile(repositoryId, relPath, maxNodes);
		view.nodes.push_back({ relPath, relPath, AtlasModuleOf(relPath), relPath, 0, 0, 0, true });
		for (const std::string& file : impact.dependentFiles)
		{
			if (static_cast<int>(view.nodes.size()) >= maxNodes)
				break;
			view.nodes.push_back({ file, file, AtlasModuleOf(file), file, 0, 1, 0, false });
			view.edges.push_back({ file, relPath, "INCLUDES", 1.0, 1 });
		}
		for (const std::string& caller : impact.externalCallers)
		{
			if (static_cast<int>(view.nodes.size()) >= maxNodes)
				break;
			view.nodes.push_back({ caller, caller, "callers", "", 0, 1, 0, false });
			view.edges.push_back({ caller, relPath, "CALLS", 1.0, 1 });
		}
		const std::size_t files = impact.dependentFiles.size();
		const std::size_t callers = impact.externalCallers.size();
		view.summary = std::to_string(files) + (files == 1 ? " file includes " : " files include ") + relPath +
			" directly or through others, and " + std::to_string(callers) + (callers == 1 ? " function" : " functions") + " elsewhere call into it.";
		if (static_cast<int>(impact.dependentFiles.size() + impact.externalCallers.size()) + 1 > maxNodes)
			view.notes.push_back("Cut at " + std::to_string(maxNodes) + " entries");
		return view;
	}

	std::string ExplainToMermaid(const ExplainView& view)
	{
		const auto escape = [](const std::string& text) {
			std::string escaped;
			for (const char character : text)
			{
				switch (character)
				{
				case '"': escaped += "#quot;"; break;
				case '<': escaped += "#lt;"; break;
				case '>': escaped += "#gt;"; break;
				case '&': escaped += "#amp;"; break;
				case '\n': case '\r': escaped += ' '; break;
				default: escaped += character;
				}
			}
			return escaped;
		};
		std::map<std::string, std::string> idOf;
		std::string text = "flowchart " + std::string(view.kind == "class_tree" ? "TB" : "LR") + "\n";
		for (const ExplainNode& node : view.nodes)
		{
			const std::string id = "n" + std::to_string(idOf.size());
			idOf[node.id] = id;
			text += "  " + id + "[\"" + escape(node.label) + "\"]" + (node.focus ? ":::focus" : "") + "\n";
		}
		for (const ExplainEdge& edge : view.edges)
		{
			const auto from = idOf.find(edge.from);
			const auto to = idOf.find(edge.to);
			if (from == idOf.end() || to == idOf.end())
				continue;
			const std::string arrow = edge.confidence < 0.8 || !edge.how.empty() ? "-.->" : "-->";   // dashed: inferred, or not a plain call
			std::string label = LinkLabel(edge.how);
			if (edge.count > 1)
				label += (label.empty() ? "x" : " x") + std::to_string(edge.count);
			text += "  " + from->second + " " + arrow + (label.empty() ? " " : "|" + label + "| ") + to->second + "\n";
		}
		text += "  classDef focus stroke-width:3px\n";
		return text;
	}

	const std::vector<std::string>& ExplainKinds()
	{
		static const std::vector<std::string> kinds = { "module_map", "call_flow", "impact", "class_tree", "include_cycles", "file_impact" };
		return kinds;
	}

	ExplainView MakeExplainView(Database& database, GraphQueries& graph, const std::string& repositoryId, const std::string& kind,
		const std::string& target, ExplainLimits limits, double minConfidence)
	{
		ExplainView view;
		if (kind != "module_map" && kind != "include_cycles" && target.empty())
			view.error = "Name the target for " + kind;
		else if (kind == "module_map")
			view = ModuleMap(BuildAtlas(database.ForThisThread(), repositoryId, minConfidence));
		else if (kind == "include_cycles")
			view = IncludeCycles(database.ForThisThread(), repositoryId);
		else if (kind == "class_tree")
			view = ClassTree(graph, repositoryId, target, limits);
		else if (kind == "file_impact")
			view = FileDependents(graph, repositoryId, target);
		else if (kind == "impact")
			view = Impact(graph, repositoryId, target, limits);
		else if (kind == "call_flow")
			view = CallFlow(graph, repositoryId, target, limits);
		else
		{
			std::string kinds;
			for (const std::string& known : ExplainKinds())
				kinds += (kinds.empty() ? "" : ", ") + known;
			view.error = "Unknown view " + kind + "; the views are " + kinds;
		}
		return view;
	}

	GraphFigure FigureOf(const ExplainView& view)
	{
		GraphFigure figure;
		bool layered = false;
		for (const ExplainNode& node : view.nodes)
		{
			std::string detail = node.relPath.empty() ? node.group : node.relPath + (node.line > 0 ? ":" + std::to_string(node.line) : "");
			if (node.weight > 0)
				detail += "  (" + std::to_string(node.weight) + ")";
			figure.nodes.push_back({ node.id, node.label, node.focus ? "focus" : node.group, detail,
				static_cast<float>(std::max(node.weight, 1)), 0.0f, 0.0f, false });
			layered = layered || node.depth != 0;
		}
		for (const ExplainEdge& edge : view.edges)
		{
			const std::optional<std::size_t> from = figure.IndexOf(edge.from);
			const std::optional<std::size_t> to = figure.IndexOf(edge.to);
			if (from && to)
			{
				const std::string_view how = edge.how;
				const bool handOver = how == "hands_over" || how == "wakes" || how == "callback";
				figure.edges.push_back({ *from, *to, static_cast<float>(edge.count), edge.confidence < 0.8 || handOver, LinkLabel(how) });
			}
		}
		if (!layered)
		{
			LayoutGraph(figure);
			return figure;
		}
		// One column per step from the focus (callers to the left, callees and bases to the right), rows spread evenly.
		const bool leftward = view.kind == "impact" || view.kind == "file_impact";
		std::map<int, int> rows;
		std::map<int, int> placed;
		for (const ExplainNode& node : view.nodes)
			++rows[node.depth];
		for (std::size_t index = 0; index < view.nodes.size(); ++index)
		{
			const int depth = view.nodes[index].depth;
			const int row = placed[depth]++;
			const float column = static_cast<float>(leftward ? -depth : depth);
			GraphNode& node = figure.nodes[index];
			if (view.kind == "class_tree")
			{
				node.x = (row - (rows[depth] - 1) * 0.5f) * 240.0f;
				node.y = -column * 110.0f;   // bases above, derived classes below
			}
			else
			{
				node.x = column * 300.0f;
				node.y = (row - (rows[depth] - 1) * 0.5f) * 56.0f;
			}
			node.pinned = true;
		}
		return figure;
	}

	ExplainView ExplainFromJson(const Json& json)
	{
		ExplainView view;
		view.kind = json.value("kind", "");
		view.title = json.value("title", "");
		view.summary = json.value("summary", "");
		for (const Json& node : json.value("nodes", Json::array()))
			view.nodes.push_back({ node.value("id", ""), node.value("label", ""), node.value("group", ""), node.value("path", ""),
				node.value("line", 0), node.value("depth", 0), node.value("weight", 0), node.value("focus", false) });
		for (const Json& edge : json.value("edges", Json::array()))
			view.edges.push_back({ edge.value("from", ""), edge.value("to", ""), edge.value("relation", ""), edge.value("confidence", 1.0),
				edge.value("count", 1), edge.value("how", "") });
		for (const Json& note : json.value("notes", Json::array()))
			if (note.is_string())
				view.notes.push_back(note.get<std::string>());
		return view;
	}

	std::string ExplainToHtml(const ExplainView& view, const SvgColors& colors)
	{
		const auto escape = [](const std::string& text) {
			std::string escaped;
			for (const char character : text)
			{
				switch (character)
				{
				case '<': escaped += "&lt;"; break;
				case '>': escaped += "&gt;"; break;
				case '&': escaped += "&amp;"; break;
				case '"': escaped += "&quot;"; break;
				case '\'': escaped += "&#39;"; break;
				default: escaped += character;
				}
			}
			return escaped;
		};
		std::string html = "<!doctype html>\n<html><head><meta charset=\"utf-8\"><title>" + escape(view.title) + "</title>\n"
			"<meta http-equiv=\"Content-Security-Policy\" content=\"default-src 'none'; style-src 'unsafe-inline'; img-src data:\">\n"
			"<style>body{font-family:Segoe UI,Roboto,Arial,sans-serif;margin:24px;background:" + colors.background + ";color:" + colors.text +
			"}svg{width:100%;height:auto;max-height:70vh;border:1px solid " + colors.border + ";border-radius:8px}"
			"table{border-collapse:collapse;margin-top:16px}td,th{padding:4px 12px;text-align:left;border-bottom:1px solid " + colors.edge +
			"}.note{opacity:.7}</style></head><body>\n<h1>" + escape(view.title) + "</h1>\n<p>" + escape(view.summary) + "</p>\n";
		for (const std::string& note : view.notes)
			html += "<p class=\"note\">" + escape(note) + "</p>\n";
		html += ExportSvg(FigureOf(view), colors);
		html += "<table><tr><th>Name</th><th>Where</th><th>Steps</th></tr>\n";
		for (const ExplainNode& node : view.nodes)
			html += "<tr><td>" + escape(node.label) + "</td><td>" + escape(node.relPath + (node.line > 0 ? ":" + std::to_string(node.line) : "")) +
				"</td><td>" + std::to_string(node.depth < 0 ? -node.depth : node.depth) + "</td></tr>\n";
		return html + "</table>\n<p class=\"note\">Made by RedSquirrel from the code index. Dashed arrows are inferred calls.</p>\n</body></html>\n";
	}

	Json ExplainToJson(const ExplainView& view)
	{
		Json nodes = Json::array();
		for (const ExplainNode& node : view.nodes)
			nodes.push_back({ { "id", node.id }, { "label", node.label }, { "group", node.group }, { "path", node.relPath },
				{ "line", node.line }, { "depth", node.depth }, { "weight", node.weight }, { "focus", node.focus } });
		Json edges = Json::array();
		for (const ExplainEdge& edge : view.edges)
		{
			Json entry = { { "from", edge.from }, { "to", edge.to }, { "relation", edge.relation }, { "confidence", edge.confidence },
				{ "count", edge.count } };
			if (!edge.how.empty())
				entry["how"] = edge.how;
			edges.push_back(std::move(entry));
		}
		return { { "kind", view.kind }, { "title", view.title }, { "summary", view.summary }, { "nodes", nodes }, { "edges", edges },
			{ "notes", view.notes } };
	}

	namespace
	{
		std::string RelationWords(const ExplainEdge& edge)
		{
			std::string words = LinkLabel(edge.how);
			if (words.empty())
				return edge.relation;
			for (char& character : words)
				character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
			return words;
		}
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
			text += where(edge.from) + " " + RelationWords(edge) + " " + where(edge.to) +
				(edge.count > 1 ? " x" + std::to_string(edge.count) : std::string()) + "\n";
		for (const std::string& note : view.notes)
			text += "Note: " + note + "\n";
		return text;
	}
}
