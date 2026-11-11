#include "RedSquirrelStaticCommands.h"

#include <algorithm>
#include <cctype>

#include "RedSquirrelBaseline.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		// "Size and complexity" -> "size": the first word of the category, in lower case.
		std::string GroupOf(const std::string& category)
		{
			std::string group;
			for (const char letter : category)
			{
				if (letter == ' ')
					break;
				group.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(letter))));
			}
			return group;
		}

		Json FindingJson(const StaticFinding& finding)
		{
			return { { "check", finding.check }, { "path", finding.path }, { "line", finding.line }, { "end", finding.endLine },
				{ "symbol", finding.symbol }, { "message", finding.message }, { "severity", FindingSeverity(finding) } };
		}
	}

	std::vector<std::string> StaticChecksFor(const std::vector<std::string>& names, int level, std::vector<std::string>& unknown)
	{
		if (names.empty())
			return StaticChecksUpTo(level);
		std::vector<std::string> ids;
		const auto add = [&ids](const std::string& id)
		{
			if (std::find(ids.begin(), ids.end(), id) == ids.end())
				ids.push_back(id);
		};
		for (const std::string& asked : names)
		{
			// Names other tools use for the same groups.
			const std::string name = asked == "perf_rules" ? "perf" : asked == "naming" ? "rules" : asked;
			std::vector<std::string> groups = { name };
			if (name == "perf")
				groups = { "size", "concurrency" };
			bool found = false;
			for (const std::string& group : groups)
				for (const StaticCheck& check : StaticCatalogue())
					if (check.id == group || GroupOf(check.category) == group)
					{
						add(check.id);
						found = true;
					}
			if (name == "rules")
				found = true;   // the team's own rules are added by the caller, who has them
			if (!found)
				unknown.push_back(name);
		}
		return ids;
	}

	void AddStaticCommands(CommandRegistry& registry, std::filesystem::path root, std::filesystem::path reportsFolder)
	{
		registry.Add({ "review", "static_checks",
			"Run the static checks (no model, no build) on the repository, folders or files: by level, or by check ids and groups "
			"(risky, concurrency, size, headers, hygiene, perf, rules). baseline=<branch> also compares with that branch's baseline.",
			{ { "paths", ParameterKind::List, "Files or folders under the repository; empty is all of it", false, Json::array(), {}, {}, {} },
			  { "level", ParameterKind::Integer, "0 Essentials, 1 Team, 2 Style, 3 Everything (when no checks are named)", false, 1, {}, 0.0, 3.0 },
			  { "checks", ParameterKind::List, "Check ids or groups; empty runs the level's checks", false, Json::array(), {}, {}, {} },
			  { "baseline", ParameterKind::Text, "A branch whose saved baseline the run is compared with; empty: no comparison", false, "", {}, {}, {} } },
			CommandTier::Navigate, [root, reportsFolder](const Json& arguments)
			{
				std::vector<std::string> paths;
				for (const Json& path : arguments["paths"])
					if (path.is_string() && !path.get<std::string>().empty())
						paths.push_back(path.get<std::string>());
				std::vector<std::string> names;
				for (const Json& name : arguments["checks"])
					if (name.is_string() && !name.get<std::string>().empty())
						names.push_back(name.get<std::string>());
				std::vector<std::string> unknown;
				const int level = arguments["level"].get<int>();
				const RuleSet rules = LoadRules(root, UserDataFolder());
				StaticOptions options;
				options.rules = &rules;
				options.checks = StaticChecksFor(names, level, unknown);
				if (std::find(names.begin(), names.end(), "rules") != names.end() || std::find(names.begin(), names.end(), "naming") != names.end())
					for (const Rule& rule : rules.rules)
						if (rule.kind != RuleKind::Static && rule.enabled)
							options.checks.push_back(rule.id);
				if (!unknown.empty())
				{
					std::string list;
					for (const std::string& name : unknown)
						list += (list.empty() ? "" : ", ") + name;
					return CommandResult::Failed("Unknown checks or groups: " + list);
				}
				const std::string rootText = ToUtf8(root);
				const std::vector<std::string> files = StaticFilesUnder(rootText, paths);
				StaticRun run = RunStaticChecks(rootText, files, options);
				run.scope = paths.empty() ? "Repository" : (paths.size() == 1 ? "Path " + paths.front() : std::to_string(paths.size()) + " paths");
				CommandResult result;
				result.data = { { "scope", run.scope }, { "files", run.files }, { "lines", run.lines }, { "checks", run.checks }, { "findings", Json::array() } };
				for (const StaticFinding& finding : run.findings)
					result.data["findings"].push_back(FindingJson(finding));
				result.text = StaticReportMarkdown(run);
				if (const std::string branch = arguments["baseline"].get<std::string>(); !branch.empty())
				{
					const std::optional<Baseline> baseline = LoadBaseline(BaselineFile(reportsFolder, branch));
					if (!baseline)
						return CommandResult::Failed("No baseline saved for " + branch + " (Tests, Static, Keep as baseline)");
					const BaselineComparison comparison = CompareToBaseline(*baseline, run, &files);
					Json added = Json::array();
					for (const KeyedFinding& keyed : comparison.added)
						added.push_back(FindingJson(keyed.finding));
					result.data["baseline"] = { { "branch", branch }, { "summary", comparison.Summary() }, { "new", added },
						{ "fixed", comparison.fixed.size() }, { "unchanged", comparison.unchanged.size() } };
					std::string lines = "## Against the baseline of " + branch + "\n\n" + comparison.Summary() + "\n\n";
					for (const KeyedFinding& keyed : comparison.added)
						lines += "- new: " + keyed.finding.path + ":" + std::to_string(keyed.finding.line) + " " + keyed.finding.check + ": " + keyed.finding.message + "\n";
					result.text = lines + "\n" + result.text;
				}
				return result;
			} });
	}
}
