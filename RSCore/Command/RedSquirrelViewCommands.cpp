#include "RedSquirrelViewCommands.h"

#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelReport.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelReviewBrief.h"
#include "RedSquirrelChangeSet.h"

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
			  { "format", ParameterKind::Choice, "markdown is the .rsreview.md file; brief and brief_full are what Copy for agent gives "
				"(the task, the checks, the call picture, and the page to send back; full adds the diff); page is the review as an Atlas page",
				false, "markdown", { "markdown", "json", "brief", "brief_full", "page" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				ReviewReport report = BuildReview(sources.graph, sources.repositoryId, sources.root, arguments["base"].get<std::string>(), 8,
					arguments["head"].get<std::string>());
				report.about = RepositoryAbout(sources.database, sources.repositoryId, sources.root);
				if (!report.error.empty())
					return CommandResult::Failed(report.error);
				ChangeSetOptions options;
				options.minConfidence = sources.minConfidence;
				const ChangeSet changeSet = BuildChangeSet(sources.database, sources.repositoryId, sources.root, report.base,
					arguments["head"].get<std::string>(), options);
				report.changeSet = ChangeSetSection(changeSet, 24000);
				CommandResult result;
				result.data = ReviewToJson(report);
				result.data["changeSet"] = ChangeSetToJson(changeSet);
				const std::string format = arguments["format"].get<std::string>();
				result.text = format == "json" ? result.data.dump(1) : format == "brief" ? ReviewBrief(report, { false, true })
					: format == "brief_full" ? ReviewBrief(report, { true, true }) : format == "page" ? ReviewPage(report) : ReviewToMarkdown(report);
				return result;
			} });
	
		registry.Add({ "view", "change_set",
			"Compare a branch with its base symbol by symbol: what was added, removed, or changed in body, signature or bases, "
			"with each one's callers, caller paths, the tests that reach it, its class family, overrides and thread hand-overs, "
			"plus checks found without a model. Moving or re-indenting code is not a change.",
			{ { "base", ParameterKind::Text, "Branch or commit to compare with, e.g. master or origin/main", true, {}, {}, {}, {} },
			  { "head", ParameterKind::Text, "Branch to look at; need not be checked out", false, "HEAD", {}, {}, {} },
			  { "format", ParameterKind::Choice, "json is rs-changeset/1; markdown is the same for a reader", false, "json", { "json", "markdown" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::string base = arguments["base"].get<std::string>();
				const std::string head = arguments["head"].get<std::string>();
				if (!IsSafeRef(base) || !IsSafeRef(head))
					return CommandResult::Failed("Not a branch or commit name: " + (IsSafeRef(base) ? head : base));
				ChangeSetOptions options;
				options.minConfidence = sources.minConfidence;
				const ChangeSet changeSet = BuildChangeSet(sources.database, sources.repositoryId, sources.root, base, head, options);
				if (!changeSet.error.empty())
					return CommandResult::Failed(changeSet.error);
				CommandResult result;
				result.data = ChangeSetToJson(changeSet);
				result.text = arguments["format"].get<std::string>() == "markdown" ? ChangeSetToMarkdown(changeSet) : result.data.dump(1);
				return result;
			} });

		registry.Add({ "view", "export_report",
			"Make a report file (.rsreport.md) to share: your text plus pictures of the code drawn from the index and embedded in the file. "
			"Write the findings in text; list the pictures as 'kind' or 'kind:target', e.g. 'module_map', 'call_flow:Axis::Home', 'file_impact:motion/Axis.h'.",
			{ { "title", ParameterKind::Text, "The report's title", true, {}, {}, {}, {} },
			  { "text", ParameterKind::Text, "Findings in Markdown, shown before the pictures", false, "", {}, {}, {} },
			  { "views", ParameterKind::List, "Pictures to include, 'kind' or 'kind:target'", false, Json::array(), {}, {}, {} },
			  { "author", ParameterKind::Text, "Who made it", false, "", {}, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				Report report{ arguments["title"].get<std::string>(), ToUtf8(sources.root.filename()), arguments["author"].get<std::string>(), {}, {} };
				if (const std::string text = arguments["text"].get<std::string>(); !text.empty())
					report.sections.push_back({ "Findings", text, false, {} });
				for (const Json& item : arguments["views"])
				{
					const std::string wanted = item.get<std::string>();
					const size_t colon = wanted.find(':');
					const std::string target = colon == std::string::npos ? std::string() : wanted.substr(colon + 1);
					ExplainView view = MakeExplainView(sources.database, sources.graph, sources.repositoryId, wanted.substr(0, colon), target, {}, sources.minConfidence);
					if (!view.error.empty())
						return CommandResult::Failed(wanted + ": " + view.error);
					report.sections.push_back({ view.title, {}, true, std::move(view) });
				}
				if (report.sections.empty())
					return CommandResult::Failed("Give text or at least one view");
				CommandResult result;
				result.text = ReportToMarkdown(report);
				result.data = ReportDataFromMarkdown(result.text);
				return result;
			} });
	}
}
