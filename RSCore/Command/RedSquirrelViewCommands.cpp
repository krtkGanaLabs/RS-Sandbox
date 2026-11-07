#include "RedSquirrelViewCommands.h"

#include "RedSquirrelExplainView.h"

namespace redsquirrel
{
	void AddViewCommands(CommandRegistry& registry, const ViewSources& sources)
	{
		registry.Add({ "view", "explain_view",
			"Show the code as a picture from the index: module_map, call_flow (what a function calls) or impact (who calls it).",
			{ { "view", ParameterKind::Choice, "Which picture", true, {}, { "module_map", "call_flow", "impact" }, {}, {} },
			  { "symbol", ParameterKind::Text, "Function for call_flow and impact, e.g. 'Axis::Home'", false, "", {}, {}, {} },
			  { "depth", ParameterKind::Integer, "Steps from the function", false, 3, {}, 1.0, 5.0 } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string kind = arguments["view"].get<std::string>();
				const std::string symbol = arguments["symbol"].get<std::string>();
				ExplainView view;
				if (kind == "module_map")
					view = ModuleMap(BuildAtlas(sources.database.ForThisThread(), sources.repositoryId, sources.minConfidence));
				else if (symbol.empty())
					return CommandResult::Failed("Name the function for " + kind);
				else
				{
					ExplainLimits limits;
					limits.depth = arguments["depth"].get<int>();
					view = kind == "impact" ? Impact(sources.graph, sources.repositoryId, symbol, limits)
											: CallFlow(sources.graph, sources.repositoryId, symbol, limits);
				}
				if (!view.error.empty())
					return CommandResult::Failed(view.error);
				CommandResult result;
				result.text = ExplainToText(view);
				result.data = ExplainToJson(view);
				return result;
			} });
	}
}
