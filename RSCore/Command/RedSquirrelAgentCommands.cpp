#include "RedSquirrelAgentCommands.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <memory>
#include <sstream>

#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelRules.h"

namespace redsquirrel
{
	namespace
	{
		std::string GitOut(const std::filesystem::path& root, std::vector<std::string> arguments)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const ProcessResult run = RunProcess("git", arguments, root);
			return (run.Succeeded() ? run.output : std::string());
		}

		std::string Trimmed(std::string text)
		{
			while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
				text.pop_back();
			std::size_t first = 0;
			while (first < text.size() && std::isspace(static_cast<unsigned char>(text[first])))
				++first;
			return text.substr(first);
		}

		// A path of the repository only: relative, inside the root, never a secrets file.
		bool ReadableRelPath(const std::filesystem::path& root, const std::string& relPath, std::filesystem::path& file)
		{
			if (relPath.empty() || relPath.find("..") != std::string::npos || LooksLikeSecretFile(relPath))
				return false;
			const std::filesystem::path relative = FromUtf8(relPath);
			if (relative.is_absolute() || relative.has_root_name())
				return false;
			file = root / relative;
			return true;
		}

		std::string ReadFile(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::string text(2 * 1024 * 1024, '\0');   // a file over 2 MB is cut: an agent cannot take more anyway
			stream.read(text.data(), static_cast<std::streamsize>(text.size()));
			text.resize(static_cast<std::size_t>(stream.gcount()));
			return text;
		}

		std::vector<ContextRef> Refs(const std::vector<GraphRow>& rows)
		{
			std::vector<ContextRef> refs;
			for (const GraphRow& row : rows)
				refs.push_back({ row.name, row.relPath, row.line, row.confidence });
			return refs;
		}

		std::vector<AgentConflict> ConflictsOf(const std::filesystem::path& root, const std::filesystem::path& userDataFolder, const std::string& path)
		{
			std::string problem;
			BranchReplay replay(root, ReadReplaySetup(root, userDataFolder, problem));
			std::vector<AgentConflict> files;
			if (!replay.PickInProgress())
				return files;
			const std::string commit = replay.ConflictCommit();
			const std::string mineMessage = commit.empty() ? std::string() : Trimmed(GitOut(root, { "log", "-1", "--format=%h %s", commit }));
			for (const ConflictFile& file : replay.Conflicts())
			{
				if (!path.empty() && file.path != path)
					continue;
				if (LooksLikeSecretFile(file.path))
				{
					AgentConflict hidden;   // named only: the builder lists it as left out
					hidden.path = file.path;
					files.push_back(std::move(hidden));
					continue;
				}
				AgentConflict entry;
				entry.path = file.path;
				for (const ConflictHunk& hunk : file.hunks)
					entry.hunks.push_back({ hunk.line, hunk.base, hunk.ours, hunk.theirs });
				entry.mineMessage = mineMessage;
				std::string master = Trimmed(GitOut(root, { "log", "-3", "--format=%h %s", "HEAD", "--", file.path }));
				std::replace(master.begin(), master.end(), '\n', ';');
				entry.masterMessage = master;
				entry.masterSide = CapText(GitOut(root, { "show", ":2:" + file.path }), 60000);
				entry.mineSide = CapText(GitOut(root, { "show", ":3:" + file.path }), 60000);
				if (!commit.empty())
					entry.masterChanges = CapText(GitOut(root, { "diff", commit + "^", "HEAD", "--", file.path }), 20000);
				files.push_back(std::move(entry));
			}
			return files;
		}
	}

	AgentSources MakeAgentSources(const PrContextSources& sources, const std::filesystem::path& userDataFolder, const CommandRegistry* registry)
	{
		AgentSources agent;
		const std::filesystem::path root = sources.root;
		const std::string repositoryId = sources.repositoryId;
		Database* database = &sources.database;
		const double minConfidence = sources.minConfidence;
		agent.origin.repository = ToUtf8(root.filename());
		agent.origin.branch = GitWorkspace(root).CurrentBranch();
		agent.origin.base = GitStatus(root).Read().base;
		agent.origin.commit = Trimmed(GitOut(root, { "rev-parse", "--short", "HEAD" }));

		auto graph = std::make_shared<GraphQueries>(*database, minConfidence);
		const auto qualified = [graph, repositoryId](const std::string& name)
		{
			const std::optional<GraphRow> found = graph->Locate(repositoryId, name);
			return (found ? found->name : name);
		};
		agent.index.readFile = [root](const std::string& relPath)
		{
			std::filesystem::path file;
			return (ReadableRelPath(root, relPath, file) ? ReadFile(file) : std::string());
		};
		agent.index.callers = [graph, repositoryId, qualified](const std::string& name) { return Refs(graph->CallersOf(repositoryId, qualified(name), 12)); };
		agent.index.callees = [graph, repositoryId, qualified](const std::string& name) { return Refs(graph->CalleesOf(repositoryId, qualified(name), 12)); };
		agent.index.locate = [graph, repositoryId](const std::string& name) -> std::optional<ContextSymbol>
		{
			const std::optional<GraphRow> found = graph->Locate(repositoryId, name);
			if (!found)
				return std::nullopt;
			return ContextSymbol{ found->name, found->relPath, found->line, found->detail };
		};
		agent.index.testsReaching = [database, repositoryId, minConfidence, qualified](const std::string& name)
		{
			std::vector<std::string> tests;
			for (const CallerPath& path : FindCallerPaths(*database, repositoryId, qualified(name), minConfidence, 6, 6).paths)
				if (path.test && !path.names.empty() && std::find(tests.begin(), tests.end(), path.names.front()) == tests.end())
					tests.push_back(path.names.front());
			return tests;
		};
		agent.index.recentCommits = [root](const std::string& relPath)
		{
			std::vector<std::string> commits;
			std::istringstream stream(GitOut(root, { "log", "-5", "--format=%h %s", "HEAD", "--", relPath }));
			for (std::string line; std::getline(stream, line);)
				if (!line.empty())
					commits.push_back(line);
			return commits;
		};

		const auto range = [database, repositoryId](const std::string& where, const std::string& value, int line) -> std::optional<ContextFunction>
		{
			Statement row = database->ForThisThread().Prepare(where == "name"
				? "SELECT s.qualified_name, f.rel_path, s.start_line, s.end_line FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND s.kind IN ('function', 'method') "
				  "AND (s.qualified_name = ?2 OR s.qualified_name LIKE '%::' || ?2 OR s.name = ?2) ORDER BY s.is_definition DESC, f.rel_path, s.start_line LIMIT 1"
				: "SELECT s.qualified_name, f.rel_path, s.start_line, s.end_line FROM symbols s JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 "
				  "AND s.kind IN ('function', 'method') AND s.is_definition = 1 AND s.start_line <= ?3 AND s.end_line >= ?3 ORDER BY s.end_line - s.start_line LIMIT 1");
			row.Bind(1, repositoryId).Bind(2, value);
			if (where != "name")
				row.Bind(3, static_cast<std::int64_t>(line));
			if (!row.Step())
				return std::nullopt;
			ContextFunction function;
			function.name = row.Text(0);
			function.relPath = row.Text(1);
			function.start = static_cast<int>(row.Int(2));
			function.end = static_cast<int>(row.Int(3));
			return function;
		};
		agent.findFunction = [range](const std::string& name) { return range("name", name, 0); };
		agent.enclosing = [range](const std::string& relPath, int line) { return range("line", relPath, line); };
		agent.card = [database, repositoryId, root, minConfidence](const std::string& key) { return BuildAnswerCard(*database, repositoryId, root, key, minConfidence); };
		agent.rule = [root](const std::string& checkId)
		{
			const RuleSet rules = CommandRules(root);
			AgentRule found;
			const Rule* rule = rules.Find(checkId);
			const StaticCheck* check = FindStaticCheck(checkId);
			found.name = rule != nullptr && !rule->title.empty() ? rule->title : (check != nullptr ? check->name : checkId);
			if (rule != nullptr)
				found.source = rule->citation.Label();
			for (const GuidelineCard& card : rules.guidelines)
				if (std::find(card.checks.begin(), card.checks.end(), checkId) != card.checks.end())
				{
					found.guideline = card.id + " " + card.title + ": " + CapText(card.text, 1200);
					if (found.source.empty())
						found.source = card.citation.Label();
					break;
				}
			return found;
		};
		agent.conflicts = [root, userDataFolder](const std::string& path) { return ConflictsOf(root, userDataFolder, path); };
		if (registry != nullptr)
			agent.prPacket = [registry](AgentDepth depth)
			{
				const Command* command = registry->Find("pr_context");
				if (command == nullptr)
					return std::string();
				Json checked;
				if (!CheckArguments(*command, { { "depth", depth == AgentDepth::Large ? "full" : "small" } }, checked).empty())
					return std::string();
				return command->run(checked).text;
			};
		return agent;
	}

	void AddAgentCommands(CommandRegistry& registry, const PrContextSources& sources, const std::filesystem::path& userDataFolder)
	{
		const CommandRegistry* registryPointer = &registry;
		registry.Add({ "view", "agent_context",
			"The context to paste into an external agent (Copilot, Claude) while RedSquirrel is offline, as Markdown: only what the thing needs. kind: symbol "
			"(key symbol:Name or file:path), selection (path, first_line, last_line), finding (check, path, line, message; report adds similar findings), "
			"tests_report (report, new_findings), conflict (path; the Update branch conflict) or pr (key: the branch). depth small or large. A table of "
			"contents comes first, then the list of what the budget left out; never a key or a token. No model.",
			{ { "kind", ParameterKind::Choice, "What to copy", true, Json(), { "symbol", "selection", "finding", "tests_report", "conflict", "pr" }, {}, {} },
				{ "depth", ParameterKind::Choice, "small: the essentials. large: adds callers' code, callee bodies, types, tests, commits, whole functions or files", false, "small", { "small", "large" }, {}, {} },
				{ "key", ParameterKind::Text, "symbol:Name or file:path (symbol); the branch (pr)", false, "", {}, {}, {} },
				{ "path", ParameterKind::Text, "A file of the repository (selection, finding, conflict)", false, "", {}, {}, {} },
				{ "first_line", ParameterKind::Integer, "First line of the selection", false, 0, {}, 0.0, {} },
				{ "last_line", ParameterKind::Integer, "Last line of the selection", false, 0, {}, 0.0, {} },
				{ "check", ParameterKind::Text, "The finding's check id", false, "", {}, {}, {} },
				{ "line", ParameterKind::Integer, "The finding's line", false, 0, {}, 0.0, {} },
				{ "message", ParameterKind::Text, "The finding's message", false, "", {}, {}, {} },
				{ "report", ParameterKind::Text, "A static report as JSON (finding: for the similar ones; tests_report: the report)", false, "", {}, {}, {} },
				{ "new_findings", ParameterKind::List, "tests_report: the findings new since the baseline, as check|path|line", false, Json::array(), {}, {}, {} },
				{ "baseline", ParameterKind::Toggle, "tests_report: new_findings comes from a baseline compare, even when it is empty; off: every finding counts as new", false, false, {}, {}, {} },
				{ "budget", ParameterKind::Integer, "Token budget; 0 is 6000 for small and 24000 for large", false, 0, {}, 0.0, {} } },
			CommandTier::Navigate, [registryPointer, sources, userDataFolder](const Json& arguments)
			{
				AgentKind kind = AgentKind::Symbol;
				AgentKindFromName(arguments["kind"].get<std::string>(), kind);
				const AgentDepth depth = arguments["depth"].get<std::string>() == "large" ? AgentDepth::Large : AgentDepth::Small;
				AgentTarget target;
				target.key = arguments["key"].get<std::string>();
				target.relPath = arguments["path"].get<std::string>();
				target.firstLine = arguments["first_line"].get<int>();
				target.lastLine = arguments["last_line"].get<int>();
				const std::string report = arguments["report"].get<std::string>();
				StaticRun run;
				if (report.size() > 8 * 1024 * 1024)
					return CommandResult::Failed("The report is too large to copy");
				const bool haveRun = !report.empty() && StaticRunFromJson(report, run);
				if (run.findings.size() > 2000)
					run.findings.resize(2000);   // more would not fit any budget
				if (kind == AgentKind::Finding)
				{
					StaticFinding main(arguments["check"].get<std::string>(), target.relPath, arguments["line"].get<int>(), 0, "", arguments["message"].get<std::string>());
					if (haveRun)
					{
						for (const StaticFinding& other : run.findings)
							if (other.check == main.check && other.path == main.path && other.line == main.line)
								main = other;
						target.findings.push_back(main);
						for (const StaticFinding& other : run.findings)
							if (other.check == main.check && !(other.path == main.path && other.line == main.line))
								target.findings.push_back(other);
					}
					else
						target.findings.push_back(main);
				}
				if (kind == AgentKind::TestsReport)
				{
					if (!haveRun)
						return CommandResult::Failed("tests_report needs a static report as JSON in report");
					target.run = run;
					target.hasBaseline = arguments["baseline"].get<bool>();
					for (const Json& key : arguments["new_findings"])
						if (key.is_string() && target.newFindings.size() < 5000)
							target.newFindings.insert(key.get<std::string>());
				}
				const AgentSources agent = MakeAgentSources(sources, userDataFolder, registryPointer);
				const AgentContext context = BuildAgentContext(agent, kind, target, depth, arguments["budget"].get<int>());
				if (!context.error.empty())
					return CommandResult::Failed(context.error);
				CommandResult result;
				result.text = context.markdown;
				result.data = { { "kind", AgentKindName(kind) }, { "depth", AgentDepthName(depth) }, { "title", context.title }, { "tokens", context.tokens },
					{ "budgetTokens", context.budgetTokens }, { "notIncluded", context.notIncluded },
					{ "origin", { { "repository", agent.origin.repository }, { "branch", agent.origin.branch }, { "commit", agent.origin.commit } } } };
				return result;
			} });
	}
}
