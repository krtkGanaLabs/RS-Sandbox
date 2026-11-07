#include "RedSquirrelViewCommands.h"

#include "RedSquirrelExplainView.h"

namespace redsquirrel
{
	void AddViewCommands(CommandRegistry& registry, const ViewSources& sources)
	{
		registry.Add({ "view", "explain_view",
			"Show the code as a picture from the index: module_map, call_flow, impact, class_tree, include_cycles or file_impact.",
			{ { "view", ParameterKind::Choice, "Which picture", true, {},
				{ "module_map", "call_flow", "impact", "class_tree", "include_cycles", "file_impact" }, {}, {} },
			  { "target", ParameterKind::Text, "Function, class or file the picture is about, e.g. 'Axis::Home'", false, "", {}, {}, {} },
			  { "depth", ParameterKind::Integer, "Steps from the target", false, 3, {}, 1.0, 5.0 },
			  { "format", ParameterKind::Choice, "text for models, mermaid for hosts that draw it", false, "text", { "text", "mermaid" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string kind = arguments["view"].get<std::string>();
				const std::string target = arguments["target"].get<std::string>();
				const bool needsTarget = kind != "module_map" && kind != "include_cycles";
				if (needsTarget && target.empty())
					return CommandResult::Failed("Name the target for " + kind);
				ExplainLimits limits;
				limits.depth = arguments["depth"].get<int>();
				ExplainView view;
				if (kind == "module_map")
					view = ModuleMap(BuildAtlas(sources.database.ForThisThread(), sources.repositoryId, sources.minConfidence));
				else if (kind == "include_cycles")
					view = IncludeCycles(sources.database.ForThisThread(), sources.repositoryId);
				else if (kind == "class_tree")
					view = ClassTree(sources.graph, sources.repositoryId, target, limits);
				else if (kind == "file_impact")
					view = FileDependents(sources.graph, sources.repositoryId, target);
				else
					view = kind == "impact" ? Impact(sources.graph, sources.repositoryId, target, limits)
											: CallFlow(sources.graph, sources.repositoryId, target, limits);
				if (!view.error.empty())
					return CommandResult::Failed(view.error);
				CommandResult result;
				result.text = arguments["format"] == "mermaid" ? ExplainToMermaid(view) : ExplainToText(view);
				result.data = ExplainToJson(view);
				return result;
			} });
	}
}
