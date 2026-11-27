#include "RedSquirrelAgentCommands.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <sstream>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelFileMap.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReportFiles.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSolution.h"
#include "RedSquirrelStoryCheck.h"

namespace redsquirrel
{
	std::size_t AgentMostReportCharacters(const CommandCaller* caller)
	{
		constexpr std::size_t fromUi = 64 * 1024 * 1024;       // a whole-repository report (some 15 MB of JSON) from the UI
		constexpr std::size_t fromOutside = 16 * 1024 * 1024;   // rs, MCP, agent tools and flows: the parse runs on their thread
		return ((caller == nullptr || caller->client == "ui") ? fromUi : fromOutside);
	}

	namespace
	{
		constexpr int kMostCallersRead = 500;   // callers of one function the packet reads from the index (it was 12: a packet that shows 4 of 10 is believed)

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

		// True when a part of the path is ".." or the version control folder (any case): neither is ever read for a packet.
		bool HasForbiddenPart(const std::filesystem::path& relative)
		{
			for (const std::filesystem::path& part : relative)
			{
				std::string name = ToUtf8(part);
				std::transform(name.begin(), name.end(), name.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
				if (name == ".." || name == ".git")
					return true;
			}
			return false;
		}

		// A path of the repository only: relative, no ".." part (a name such as a..b.h is fine), nothing of .git, never a secrets file, and once
		// symbolic links and junctions are followed it is still inside the root (and still not .git or a secrets file). `indexed`, when given,
		// says whether the index took the file: a file it never took (ignored, generated, too big) is not read either. `file` gets the resolved path.
		bool ReadableRelPath(const std::filesystem::path& root, const std::string& relPath, std::filesystem::path& file,
			const std::function<bool(const std::string&)>& indexed = nullptr)
		{
			if (relPath.empty() || relPath.size() > 1024 || relPath.find('\0') != std::string::npos || LooksLikeSecretFile(relPath))
				return false;
			const std::filesystem::path relative = FromUtf8(relPath);
			if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory() || HasForbiddenPart(relative))
				return false;
			const std::optional<std::filesystem::path> inside = InsideRoot(root, relPath);   // weakly_canonical: links are followed, the end must be inside the root
			std::error_code error;
			const std::filesystem::path base = std::filesystem::weakly_canonical(root, error);
			if (!inside || error)
				return false;
			const std::filesystem::path resolved = inside->lexically_relative(base);
			if (resolved.empty() || HasForbiddenPart(resolved) || LooksLikeSecretFile(ToUtf8(resolved)))
				return false;
			if (indexed && !indexed(ToUtf8(resolved)))
				return false;
			file = *inside;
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
		agent.rootPath = ToUtf8(root);
		// The project and build target of a file come from the Visual Studio solution index; read once, when a packet first asks.
		agent.placeOf = [root, projects = std::shared_ptr<std::vector<std::pair<std::string, AgentPlace>>>()](const std::string& relPath) mutable -> AgentPlace
		{
			if (!projects)
			{
				projects = std::make_shared<std::vector<std::pair<std::string, AgentPlace>>>();
				for (const Solution& solution : ReadSolutions(root))
					for (const SolutionProject& project : solution.projects)
						for (const SolutionFile& file : project.files)
							projects->push_back({ file.relPath, AgentPlace{ std::string(), project.relPath.empty() ? project.name : project.relPath, project.name } });
			}
			for (const auto& entry : *projects)
				if (entry.first == relPath)
					return entry.second;
			return AgentPlace();
		};
		agent.origin.branch = GitWorkspace(root).CurrentBranch();
		agent.origin.base = GitStatus(root).Read().base;
		agent.origin.commit = Trimmed(GitOut(root, { "rev-parse", "--short", "HEAD" }));

		auto graph = std::make_shared<GraphQueries>(*database, minConfidence);
		const auto qualified = [graph, repositoryId](const std::string& name)
		{
			const std::optional<GraphRow> found = graph->Locate(repositoryId, name);
			return (found ? found->name : name);
		};
		agent.index.readFile = [root, database, repositoryId](const std::string& relPath)
		{
			std::filesystem::path file;
			// Only files the index took (the lower-case path has its own index in the files table).
			const auto indexed = [database, repositoryId](const std::string& indexedPath)
			{
				Statement row = database->ForThisThread().Prepare("SELECT 1 FROM files WHERE repo_id = ?1 AND lower(rel_path) = lower(?2) LIMIT 1");
				row.Bind(1, repositoryId).Bind(2, indexedPath);
				return row.Step();
			};
			return (ReadableRelPath(root, relPath, file, indexed) ? ReadFile(file) : std::string());
		};
		agent.index.callers = [graph, repositoryId, qualified](const std::string& name) { return Refs(graph->CallersOf(repositoryId, qualified(name), kMostCallersRead)); };   // all of them: the packet lists what the budget allows and counts the rest
		agent.index.callees = [graph, repositoryId, qualified](const std::string& name) { return Refs(graph->CalleesOf(repositoryId, qualified(name), 12)); };
		agent.index.locate = [graph, repositoryId](const std::string& name) -> std::optional<ContextSymbol>
		{
			const std::optional<GraphRow> found = graph->Locate(repositoryId, name);
			if (!found)
				return std::nullopt;
			return ContextSymbol{ found->name, found->relPath, found->line, found->detail };
		};
		agent.index.includesOf = [graph, repositoryId](const std::string& relPath)
		{
			std::vector<std::string> names;
			for (const GraphRow& row : graph->IncludesOf(repositoryId, relPath, 40))
				names.push_back(row.relPath.empty() ? row.name : row.relPath);
			return names;
		};
		agent.index.includedBy = [graph, repositoryId](const std::string& relPath)
		{
			std::vector<std::string> names;
			for (const GraphRow& row : graph->IncludedBy(repositoryId, relPath, 40))
				names.push_back(row.relPath.empty() ? row.name : row.relPath);
			return names;
		};
		agent.index.outline = [database, repositoryId](const std::string& relPath)
		{
			std::vector<ContextOutlineEntry> entries;
			Statement rows = database->ForThisThread().Prepare(
				"SELECT s.kind, s.qualified_name, s.signature, s.start_line, (s.parent_symbol_id IS NOT NULL AND s.parent_symbol_id <> '') FROM symbols s "
				"JOIN files f ON f.id = s.file_id WHERE s.repo_id = ?1 AND f.rel_path = ?2 AND s.is_definition = 1 AND s.kind IN ('class', 'struct', 'function', 'method', 'template', 'concept') "
				"ORDER BY s.start_line, s.id");
			rows.Bind(1, repositoryId).Bind(2, relPath);
			while (rows.Step())
				entries.push_back({ rows.Text(0), rows.Text(1), rows.Text(2), static_cast<int>(rows.Int(3)), (rows.Int(4) != 0 ? 1 : 0) });
			return entries;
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
		// The pair and test lookups ask the index by name: they see every file of a big repository, not the first 5000 by path.
		agent.index.filesWithStem = [graph, repositoryId](const std::string& stem) { return graph->FilesWithStem(repositoryId, stem); };
		agent.index.testFiles = [graph, repositoryId] { return graph->TestFiles(repositoryId); };
		agent.index.referenceFiles = [database, repositoryId]
		{
			std::vector<std::string> paths;
			Statement rows = database->ForThisThread().Prepare("SELECT rel_path FROM files WHERE repo_id = ? ORDER BY rel_path");   // all of them: the caller says how many it searched
			rows.Bind(1, repositoryId);
			while (rows.Step())
				paths.push_back(rows.Text(0));
			return paths;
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
		agent.commit = [root](const std::string& hash) -> std::optional<AgentCommit>
		{
			if (hash.size() < 4 || hash.size() > 64 || !std::all_of(hash.begin(), hash.end(), [](char letter) { return std::isxdigit(static_cast<unsigned char>(letter)) != 0; }))
				return std::nullopt;   // a commit is asked for by its hash only: never an option or a ref name
			const AgentCommit commit = ParseGitShow(GitOut(root, { "show", "--no-color", "--no-ext-diff", "--no-textconv", "-M", "--format=%H%x1f%an%x1f%aI%x1f%s%x1f%b%x1e", "--patch", hash }));
			if (commit.hash.empty())
				return std::nullopt;
			return commit;
		};
		agent.conflicts = [root, userDataFolder](const std::string& path) { return ConflictsOf(root, userDataFolder, path); };
		agent.prInput = [sources, root, userDataFolder](const std::string& branchArgument, const std::string& notes) -> std::optional<AgentPrInput>
		{
			std::string branch = branchArgument.empty() ? GitWorkspace(root).CurrentBranch() : branchArgument;
			if (branch.empty() || !IsSafeRef(branch))
				return std::nullopt;
			const std::optional<ado::AdoSnapshot> snapshot = ado::AdoStore(sources.database).Load(sources.repositoryId);
			const ado::MergeView* pullRequest = snapshot ? snapshot->ForBranch(branch) : nullptr;
			std::string base = pullRequest != nullptr ? pullRequest->pullRequest.targetBranch : GitStatus(root).Read().base;
			if (base.empty() || !IsSafeRef(base))
				base.clear();
			GraphQueries graph(sources.database, sources.minConfidence);
			ReviewReport report = BuildReview(graph, sources.repositoryId, root, base, 8, branch);
			if (!report.error.empty())
				return std::nullopt;

			AgentPrInput input;
			input.branch = branch;
			input.base = report.base;
			input.baseSha = report.baseSha;
			input.commits = report.commits;
			input.notes = notes;
			std::vector<std::pair<std::string, std::string>> forChecks;
			for (const ReviewFile& file : report.files)
			{
				ContextChangedFile entry{ file.relPath, file.patch, file.added, file.removed, {} };
				for (const ReviewFunction& function : file.functions)
					entry.functions.push_back({ function.name, file.relPath, function.startLine, function.endLine, function.signatureChanged, function.isNew });
				forChecks.emplace_back(file.relPath, file.patch);
				input.files.push_back(std::move(entry));
			}
			const bool checkedOut = (branch == GitWorkspace(root).CurrentBranch());
			input.readFile = [root, branch, checkedOut](const std::string& relPath)
			{
				std::filesystem::path file;
				if (!ReadableRelPath(root, relPath, file))
					return std::string();
				return (checkedOut ? ReadFile(file) : GitOut(root, { "show", branch + ":" + relPath }));
			};

			// The story: the pull request's linked work item, else the number in the branch name; its text from the synced copy.
			int storyId = 0;
			const ado::WorkItem* workItem = nullptr;
			if (pullRequest != nullptr && !pullRequest->workItems.empty())
			{
				storyId = pullRequest->workItems.front().id;
				workItem = snapshot->FindWorkItem(storyId);
				if (workItem == nullptr && !pullRequest->workItems.front().title.empty())
					workItem = &pullRequest->workItems.front();
			}
			bool storyFromBranchName = false;
			if (storyId == 0)
			{
				storyId = StoryFromBranch(branch);
				storyFromBranchName = (storyId != 0);
			}
			if (workItem == nullptr && storyId != 0 && snapshot)
				workItem = snapshot->FindWorkItem(storyId);
			input.story.id = storyId;
			input.story.fromBranchName = storyFromBranchName;
			if (workItem != nullptr)
			{
				input.story.synced = true;
				input.story.title = workItem->title;
				input.story.state = workItem->state;
				input.story.description = workItem->descriptionMarkdown;
				input.story.acceptance = workItem->acceptanceMarkdown;
			}
			if (pullRequest != nullptr)
			{
				input.hasPullRequest = true;
				input.title = pullRequest->pullRequest.title;
				input.source = pullRequest->pullRequest.sourceBranch;
				input.target = pullRequest->pullRequest.targetBranch;
				input.description = pullRequest->pullRequest.description;
			}

			// The team's rules and what the checks found without a model.
			const RuleSet rules = CommandRules(root);
			std::ifstream reviewRules(root / ".redsquirrel" / "review.md", std::ios::binary);
			std::ostringstream reviewText;
			reviewText << reviewRules.rdbuf();
			input.rules = reviewText.str();
			const std::string guidelines = GuidelinesMarkdown(SelectGuidelines(rules, {}), sources.guidelines ? sources.guidelines() : std::string(), {});
			if (!guidelines.empty())
				input.rules += (input.rules.empty() ? "" : "\n\n") + guidelines;
			for (const ReviewCheck& check : report.checks)
				input.checks += "- " + check.text + (check.relPath.empty() ? std::string() : " (" + check.relPath + (check.line > 0 ? ":" + std::to_string(check.line) : std::string()) + ")") + "\n";
			const std::string findings = ChecksMarkdown(root, branch, 1, forChecks, &rules, report.base);
			if (!findings.empty())
				input.checks += (input.checks.empty() ? "" : "\n") + findings;
			// The analysers' findings from the last Tests › Static run of this branch: read, never run again.
			StaticRun lastRun;
			if (!sources.reportsFolder.empty() && LoadLastStaticRun(sources.reportsFolder, branch, lastRun))
			{
				std::set<std::string> changedPaths;
				for (const ContextChangedFile& file : input.files)
					changedPaths.insert(file.relPath);
				if (!changedPaths.empty())
					input.analysers = AnalyserFindingsMarkdown(AnalyserFindings(lastRun, changedPaths));
			}
			return input;
		};
		if (registry != nullptr)
			agent.prPacket = [registry](AgentDepth depth)
			{
				const Command* command = registry->Find("pr_context");
				if (command == nullptr)
					return std::string();
				// Through Run, so the tier check applies and the inner run is logged, as the caller's own (a Navigate caller when none is running).
				const CommandCaller* running = CurrentCaller();
				const CommandCaller inner = (running != nullptr ? *running : CommandCaller{ "agent_context", CommandTier::Navigate, {}, {} });
				const CommandResult packet = registry->Run("pr_context", { { "depth", depth == AgentDepth::Large ? "full" : "small" } }, inner);
				return (packet.error.empty() ? packet.text : std::string());
			};
		return agent;
	}

	void AddAgentCommands(CommandRegistry& registry, const PrContextSources& sources, const std::filesystem::path& userDataFolder)
	{
		const CommandRegistry* registryPointer = &registry;
		registry.Add({ "view", "agent_context",
			"The context to paste into an external agent (Copilot, Claude) while RedSquirrel is offline, as Markdown: only what the thing needs. kind: symbol "
			"(key symbol:Name or file:path), selection (path, first_line, last_line), finding (check, path, line, message; report adds similar findings), "
			"tests_report (report, new_findings), conflict (path; the Update branch conflict), pr (key: the branch) or commit (key: the hash). depth small or large. A table of "
			"contents comes first, then the list of what the budget left out; never a key or a token. No model.",
			{ { "kind", ParameterKind::Choice, "What to copy", true, Json(), { "symbol", "selection", "finding", "tests_report", "conflict", "pr", "commit" }, {}, {} },
				{ "depth", ParameterKind::Choice, "small: the essentials. large: adds callers' code, callee bodies, types, tests, commits, whole functions or files", false, "small", { "small", "large" }, {}, {} },
				{ "key", ParameterKind::Text, "symbol:Name or file:path (symbol); the branch (pr); the hash (commit)", false, "", {}, {}, {} },
				{ "path", ParameterKind::Text, "A file of the repository (selection, finding, conflict)", false, "", {}, {}, {} },
				{ "first_line", ParameterKind::Integer, "First line of the selection", false, 0, {}, 0.0, {} },
				{ "last_line", ParameterKind::Integer, "Last line of the selection", false, 0, {}, 0.0, {} },
				{ "check", ParameterKind::Text, "The finding's check id", false, "", {}, {}, {} },
				{ "line", ParameterKind::Integer, "The finding's line", false, 0, {}, 0.0, {} },
				{ "message", ParameterKind::Text, "The finding's message", false, "", {}, {}, {} },
				{ "report", ParameterKind::Text, "A static report as JSON (finding: for the similar ones; tests_report: the report)", false, "", {}, {}, {} },
				{ "new_findings", ParameterKind::List, "tests_report: the findings new since the baseline, as check|path|line", false, Json::array(), {}, {}, {} },
				{ "baseline", ParameterKind::Toggle, "tests_report: new_findings comes from a baseline compare, even when it is empty; off: every finding counts as new", false, false, {}, {}, {} },
				{ "notes", ParameterKind::Text, "pr: your own notes on the branch, put under Your notes", false, "", {}, {}, {} },
				{ "goal", ParameterKind::Choice, "pr: review the change, or test: the tests it is missing", false, "review", { "review", "test" }, {}, {} },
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
				target.notes = arguments["notes"].get<std::string>();
				target.goal = (arguments["goal"].get<std::string>() == "test" ? AgentGoal::Test : AgentGoal::Review);
				const std::string report = arguments["report"].get<std::string>();
				StaticRun run;
				// A whole-repository report can hold tens of thousands of findings (some 15 MB of JSON): the summary counts them all,
				// the budget decides what is listed. Only a finding's "similar ones" are cut here, as more would not fit any budget.
				// The UI's own lane may hand over the biggest whole-repository report; any other caller (rs, MCP, an agent tool, a flow) parses on its own
				// thread and gets a smaller limit.
				const std::size_t mostReportCharacters = AgentMostReportCharacters(CurrentCaller());
				if (report.size() > mostReportCharacters)
					return CommandResult::Failed("The report is too large to copy (at most " + std::to_string(mostReportCharacters / (1024 * 1024)) + " MB)");
				const bool haveRun = !report.empty() && StaticRunFromJson(report, run);
				if (kind != AgentKind::TestsReport && run.findings.size() > 2000)
					run.findings.resize(2000);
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
				// The same packet the executors get: its Markdown is the context plus a "Content id:" line, so the clipboard text and the
				// sent packet name the same content.
				const AgentPacket packet = BuildAgentPacket(context, kind, depth, agent.origin, target.notes);
				CommandResult result;
				result.text = RenderAgentPacketMarkdown(packet);
				result.data = { { "kind", AgentKindName(kind) }, { "depth", AgentDepthName(depth) }, { "title", context.title }, { "tokens", context.tokens },
					{ "budgetTokens", context.budgetTokens }, { "notIncluded", context.notIncluded }, { "contentId", packet.contentId }, { "notes", target.notes },
					{ "origin", { { "repository", agent.origin.repository }, { "branch", agent.origin.branch }, { "commit", agent.origin.commit },
						{ "base", agent.origin.base }, { "baseSha", agent.origin.baseSha } } } };
				return result;
			} });
	}
}
