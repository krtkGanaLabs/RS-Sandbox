#include "RedSquirrelViewCommands.h"

#include "RedSquirrelExplainView.h"
#include "RedSquirrelReview.h"

namespace redsquirrel
{
	void AddViewCommands(CommandRegistry& registry, const ViewSources& sources)
	{
		registry.Add({ "view", "explain_view",
			"Show the code as a picture from the index: module_map, call_flow (what a function calls), impact (who calls it), "
			"class_tree, include_cycles or file_impact (what depends on a file).",
			{ { "view", ParameterKind::Choice, "Which picture", true, {},
				  { "module_map", "call_flow", "impact", "class_tree", "include_cycles", "file_impact" }, {}, {} },
			  { "target", ParameterKind::Text, "Function, class or file the picture is about, e.g. 'Axis::Home'", false, "", {}, {}, {} },
			  { "depth", ParameterKind::Integer, "Steps from the target", false, 3, {}, 1.0, 5.0 },
			  { "format", ParameterKind::Choice, "text (short, for models), mermaid, json, svg or html (a page to save and open)", false, "text",
				  { "text", "mermaid", "json", "svg", "html" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				ExplainLimits limits;
				limits.depth = arguments["depth"].get<int>();
				const ExplainView view = MakeExplainView(sources.database, sources.graph, sources.repositoryId, arguments["view"].get<std::string>(),
					arguments["target"].get<std::string>(), limits, sources.minConfidence);
				if (!view.error.empty())
					return CommandResult::Failed(view.error);
				const std::string format = arguments["format"].get<std::string>();
				CommandResult result;
				result.data = ExplainToJson(view);
				result.text = format == "mermaid" ? ExplainToMermaid(view) : format == "json" ? result.data.dump(1)
					: format == "svg" ? ExportSvg(FigureOf(view)) : format == "html" ? ExplainToHtml(view) : ExplainToText(view);
				return result;
			} });

		registry.Add({ "view", "review_changes",
			"Prepare a review of the branch: changed files, touched functions, their callers to check, and the team's review rules.",
			{ { "base", ParameterKind::Text, "Branch or commit to compare with; empty is main, then master", false, "", {}, {}, {} },
			  { "head", ParameterKind::Text, "Branch to review, e.g. origin/feature/x after a fetch; need not be checked out", false, "HEAD", {}, {}, {} },
			  { "format", ParameterKind::Choice, "markdown is the .rsreview.md file", false, "markdown", { "markdown", "json" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const ReviewReport report = BuildReview(sources.graph, sources.repositoryId, sources.root, arguments["base"].get<std::string>(), 8,
					arguments["head"].get<std::string>());
				if (!report.error.empty())
					return CommandResult::Failed(report.error);
				CommandResult result;
				result.data = ReviewToJson(report);
				result.text = arguments["format"] == "json" ? result.data.dump(1) : ReviewToMarkdown(report);
				return result;
			} });
	}
}
