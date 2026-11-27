#include "RedSquirrelPrContextCommands.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelChangeSet.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitRunCache.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelGuidelines.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"
#include "RedSquirrelStoryCheck.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		std::string GitText(const std::filesystem::path& root, std::vector<std::string> arguments, GitRunCache* cache = nullptr)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			const auto run = [&]
			{
				const ProcessResult result = RunProcess("git", arguments, root);
				return GitAnswer{ result.Succeeded(), result.Succeeded() ? result.output : std::string() };
			};
			// With a run cache the question is a read-only one: an identical one that another run has going is joined, not started twice.
			const GitAnswer answer = (cache != nullptr ? cache->Answer(arguments, [&] { return JoinRunning(root.generic_string(), arguments, run); }) : run());
			return (answer.ok ? answer.text : std::string());
		}

		std::string Now()
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
#ifdef _WIN32
			localtime_s(&local, &now);
#else
			localtime_r(&now, &local);
#endif
			char text[32];
			std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local);
			return text;
		}

		std::vector<ContextRef> Refs(const std::vector<GraphRow>& rows)
		{
			std::vector<ContextRef> refs;
			for (const GraphRow& row : rows)
				refs.push_back({ row.name, row.relPath, row.line, row.confidence });
			return refs;
		}

		std::vector<PrFlow> FlowsOf(const std::filesystem::path& root)
		{
			return LoadPrFlows(root);
		}

		// Seconds between two moments, two decimals: one value of the pr_context phases line.
		std::string PhaseSeconds(std::chrono::steady_clock::time_point from, std::chrono::steady_clock::time_point to)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.2fs", std::chrono::duration<double>(to - from).count());
			return text;
		}
	}

	std::function<std::string()> GuidelinesReader(AppConfigStore& config, const std::filesystem::path& root)
	{
		return [&config, root]
		{
			const std::string folder = ReadSetting(config, "wiki_folder");
			const std::string page = ReadSetting(config, "wiki_guidelines");
			if (folder.empty() || page.empty() || page.find("..") != std::string::npos)
				return std::string();
			std::filesystem::path base = FromUtf8(folder);
			if (base.is_relative())
				base = root / base;
			return ReadText(base / FromUtf8(page));
		};
	}

	RuleSet CommandRules(const std::filesystem::path& root)
	{
		UserDataStore& store = UserDataStore::Instance();
		return LoadRules(root, store.IsOpen() ? store.Folder() : std::filesystem::path());
	}

	std::string ChecksMarkdown(const std::filesystem::path& root, const std::string& branch, int level,
		const std::vector<std::pair<std::string, std::string>>& filesWithPatch, const RuleSet* rules, const std::string& base, GitRunCache* gitCache)
	{
		const std::vector<std::string> checks = rules != nullptr ? rules->ChecksUpTo(level) : StaticChecksUpTo(level);
		std::string text;
		int number = 0;
		for (const auto& [path, patch] : filesWithPatch)
		{
			const std::string source = ReadText(root / path);
			if (source.empty())
				continue;
			const std::vector<std::pair<int, int>> changed = ChangedLines(patch, path);
			const std::vector<StaticFinding> found = CheckSource(path, source, checks, rules);
			const bool anyFunctionFinding = std::any_of(found.begin(), found.end(), [](const StaticFinding& finding) { return IsFunctionFinding(finding.check); });
			const std::set<std::string> atBase = anyFunctionFinding ? FunctionFindingsAtBase(root, base, path, checks, rules, gitCache) : std::set<std::string>();
			for (const StaticFinding& finding : found)
			{
				if (IsFunctionFinding(finding.check) && atBase.count(FunctionFindingKey(finding)) != 0)
					continue;   // the function was over the limit before the branch: not the branch's finding
				const int last = (std::max)(finding.line, finding.endLine);
				bool onChangedLine = false;
				for (const auto& [from, to] : changed)
					onChangedLine = onChangedLine || (from <= last && to >= finding.line);
				if (!onChangedLine)
					continue;
				const StaticCheck* check = FindStaticCheck(finding.check);
				const std::string cited = finding.citation.Label();
				text += std::to_string(++number) + ". `" + finding.path + ":" + std::to_string(finding.line) + "` **" + (check ? check->name : finding.check) + "** ("
					+ FindingSeverity(finding) + "): " + finding.message + (finding.symbol.empty() ? "" : " In `" + finding.symbol + "`.")
					+ (cited.empty() ? "" : " Source: " + cited + ".") + "\n";
			}
		}
		if (text.empty())
			return {};
		return ("Findings on the lines `" + branch + "` changed, level L" + std::to_string(level) + ", " + std::to_string(number) + " to fix:\n\n" + text);
	}

	void AddPrContextCommands(CommandRegistry& registry, const PrContextSources& sources)
	{
		registry.Add({ "review", "pr_check",
			"The team's pull request rules on a range of commits: commit subjects, a linked work item, the description, tests next to source "
			"changes, the branch name and what the diff must not add (keys, user paths, listed names). From git and the Azure DevOps copy; "
			"no network. Each finding names its rule, severity and the team document the rule comes from.",
			{ { "range", ParameterKind::Text, "base..head; empty is the default branch (origin/HEAD, main, master)..HEAD", false, "", {}, {}, {} },
				{ "pr", ParameterKind::Integer, "A pull request number of the Azure DevOps copy; 0 is the active one of the head branch", false, 0, {}, 0.0, {} },
				{ "level", ParameterKind::Integer, "Run the rules of this level and below, 0 Essentials to 3 All", false, 3, {}, 0.0, 3.0 },
				{ "format", ParameterKind::Choice, "The report's format", false, "md", { "md", "html", "sarif", "junit", "csv", "json" }, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const PrGitRange range = ReadGitRange(sources.root, arguments["range"].get<std::string>());
				if (!range.error.empty())
					return CommandResult::Failed(range.error);
				PrData prData;
				const int pullRequestId = arguments["pr"].get<int>();
				if (const std::optional<ado::AdoSnapshot> snapshot = ado::AdoStore(sources.database).Load(sources.repositoryId))
				{
					const ado::MergeView* view = pullRequestId > 0 ? snapshot->FindPullRequest(pullRequestId)
						: (range.branch.empty() ? nullptr : snapshot->ForBranch(range.branch));
					if (view != nullptr)
						prData = PrDataFromMergeView(*view);
				}
				if (pullRequestId > 0 && !prData.known)
					return CommandResult::Failed("Pull request " + std::to_string(pullRequestId) + " is not in the Azure DevOps copy");
				const RuleSet rules = CommandRules(sources.root);
				const int level = arguments["level"].get<int>();
				std::vector<std::string> notes = rules.notes;
				notes.insert(notes.end(), range.notes.begin(), range.notes.end());
				const std::vector<StaticFinding> findings = CheckPullRequest(prData, range.commits, range.diff, rules, range.branch, level, &notes, &range.paths);
				StaticRun run = PrCheckRun("Pull request checks " + range.base + ".." + range.head, findings, rules, level);
				run.root = ToUtf8(sources.root);
				run.started = Now();
				if (run.checks.empty())
					notes.push_back("No pull request rules: add rules of kind \"pr\" to .redsquirrel/rules.json (docs/rules/Guidelines.md).");
				const std::string format = arguments["format"].get<std::string>();
				CommandResult result;
				result.text = format == "html" ? StaticReportHtml(run) : format == "sarif" ? StaticReportSarif(run) : format == "junit" ? StaticReportJUnit(run)
					: format == "csv" ? StaticReportCsv(run) : format == "json" ? StaticReportJson(run) : StaticReportMarkdown(run);
				if (format == "md")
					for (const std::string& line : notes)
						result.text += "\n> " + line + "\n";
				result.data = Json::parse(StaticReportJson(run));
				int errors = 0;
				for (const StaticFinding& finding : findings)
					errors += FindingSeverity(finding) == "error" ? 1 : 0;
				result.data["errors"] = errors;
				result.data["notes"] = notes;
				result.data["commits"] = range.commits.size();
				result.data["pr"] = prData.id;
				return result;
			} });

		registry.Add({ "review", "pr_context",
			"The packet of a pull request or branch in one answer, so you do not search for it: the story, the pull request, the diff, a Gather Context "
			"(changed functions before and after, callers and callees with a confidence label, types, and in depth full the call sites, callee bodies, tests, "
			"class family, last commits and small files), the checks on the changed lines and the team guidelines, wrapped in the prompts of a playbook. "
			"A table of contents with path:line comes first and a list names what the token budget cut. No model.",
			{ { "branch", ParameterKind::Text, "The branch; empty is the checked-out one (or the pull request's source)", false, "", {}, {}, {} },
				{ "pr", ParameterKind::Integer, "A pull request number of the Azure DevOps copy; 0 uses the branch", false, 0, {}, 0.0, {} },
				{ "flow", ParameterKind::Text, "Review, Self-review, Describe, Test plan, Risk check, or a playbook saved under .redsquirrel/flows/pr", false, "Review", {}, {}, {} },
				{ "depth", ParameterKind::Choice, "small: changed code, signatures, types. full: adds call sites, callee bodies, tests, class family, commits, small files", false, "small", { "small", "full" }, {}, {} },
				{ "budget", ParameterKind::Integer, "Token budget of the Gather Context; 0 is 6000 for small and 24000 for full", false, 0, {}, 0.0, {} },
				{ "checks_level", ParameterKind::Integer, "Level of the checks card, 0 Essentials to 3 All", false, 1, {}, 0.0, 3.0 },
				{ "with_cards", ParameterKind::Toggle, "Add every card's text to the data (the app's preview switches them)", false, false, {}, {}, {} },
				{ "guideline_tags", ParameterKind::List, "The tags whose guideline cards (rules.json) the Guidelines card takes; empty: the playbook's, else every card", false,
					Json::array(), {}, {}, {} } },
			CommandTier::Navigate, [sources](const Json& arguments)
			{
				const std::chrono::steady_clock::time_point runStarted = std::chrono::steady_clock::now();
				const std::size_t processesAtStart = ProcessStartCount();
				std::string branch = arguments["branch"].get<std::string>();
				const int pullRequestId = arguments["pr"].get<int>();
				const std::optional<ado::AdoSnapshot> snapshot = ado::AdoStore(sources.database).Load(sources.repositoryId);
				const ado::MergeView* pullRequest = nullptr;
				if (snapshot)
					pullRequest = pullRequestId > 0 ? snapshot->FindPullRequest(pullRequestId) : nullptr;
				if (pullRequestId > 0 && pullRequest == nullptr)
					return CommandResult::Failed("Pull request " + std::to_string(pullRequestId) + " is not in the Azure DevOps copy");
				if (branch.empty() && pullRequest != nullptr)
					branch = pullRequest->pullRequest.sourceBranch;
				if (branch.empty())
					branch = GitWorkspace(sources.root).CurrentBranch();
				if (branch.empty() || !IsSafeRef(branch))
					return CommandResult::Failed("No branch or not a branch name: give branch or pr");
				if (pullRequest == nullptr && snapshot)
					pullRequest = snapshot->ForBranch(branch);
				std::string base = pullRequest != nullptr ? pullRequest->pullRequest.targetBranch : GitStatus(sources.root).Read().base;
				if (base.empty() || !IsSafeRef(base))
					base = "";
				const std::vector<PrFlow> flows = FlowsOf(sources.root);
				const std::string flowName = arguments["flow"].get<std::string>();
				const auto flowFound = std::find_if(flows.begin(), flows.end(), [&](const PrFlow& flow) { return flow.name == flowName; });
				if (flowFound == flows.end())
				{
					std::string names;
					for (const PrFlow& flow : flows)
						names += (names.empty() ? "" : ", ") + flow.name;
					return CommandResult::Failed("No playbook " + flowName + "; playbooks: " + names);
				}
				const ContextDepth depth = arguments["depth"].get<std::string>() == "full" ? ContextDepth::Full : ContextDepth::Small;

				const std::chrono::steady_clock::time_point reviewStarted = std::chrono::steady_clock::now();
				GitRunCache gitCache;   // this run's git answers: the review, the change set, the file reads and the checks ask the same things
				GraphQueries graph(sources.database, sources.minConfidence);
				ReviewReport report = BuildReview(graph, sources.repositoryId, sources.root, base, 8, branch, &gitCache, false);
				if (!report.error.empty())
					return CommandResult::Failed(report.error);
				const std::chrono::steady_clock::time_point reviewDone = std::chrono::steady_clock::now();
				ChangeSetOptions changeOptions;
				changeOptions.minConfidence = sources.minConfidence;
				changeOptions.gitCache = &gitCache;
				const ChangeSet changeSet = BuildChangeSet(sources.database, sources.repositoryId, sources.root, report.base, branch, changeOptions);
				const std::chrono::steady_clock::time_point changeSetDone = std::chrono::steady_clock::now();

				std::vector<ContextChangedFile> files;
				std::vector<std::pair<std::string, std::string>> forChecks;
				for (const ReviewFile& file : report.files)
				{
					ContextChangedFile entry{ file.relPath, file.patch, file.added, file.removed, {} };
					for (const ReviewFunction& function : file.functions)
						entry.functions.push_back({ function.name, file.relPath, function.startLine, function.endLine, function.signatureChanged, function.isNew });
					forChecks.emplace_back(file.relPath, file.patch);
					files.push_back(std::move(entry));
				}

				// Files come from the working tree when the branch is the checked-out one, else from the branch's own tree.
				const bool checkedOut = branch == GitWorkspace(sources.root).CurrentBranch();
				ContextIndex index;
				std::map<std::string, std::string> branchFiles;   // read together by prefetch; a missing file is an empty text
				index.readFile = [&](const std::string& relPath)
				{
					if (checkedOut)
						return ReadText(sources.root / relPath);
					const auto known = branchFiles.find(relPath);
					return (known != branchFiles.end() ? known->second : GitText(sources.root, { "show", branch + ":" + relPath }, &gitCache));
				};
				index.prefetch = [&](const std::vector<std::string>& relPaths)
				{
					if (checkedOut)
						return;
					// The service's one `git cat-file --batch` answers them all: no process per file.
					std::vector<std::string> specs;
					for (const std::string& relPath : relPaths)
						specs.push_back(branch + ":" + relPath);
					const std::vector<GitObject> objects = GitServiceFor(sources.root)->ReadObjects(specs);
					for (std::size_t position = 0; position < objects.size(); ++position)
						if (!objects[position].failed)   // a failed read stays unknown and is read on its own later
							branchFiles.emplace(relPaths[position], (objects[position].found && objects[position].type == "blob" ? objects[position].content : std::string()));
				};
				const auto qualified = [&](const std::string& name)
				{
					const std::optional<GraphRow> found = graph.Locate(sources.repositoryId, name);
					return (found ? found->name : name);
				};
				index.callers = [&](const std::string& name) { return Refs(graph.CallersOf(sources.repositoryId, qualified(name), 12)); };
				index.callees = [&](const std::string& name) { return Refs(graph.CalleesOf(sources.repositoryId, qualified(name), 12)); };
				index.locate = [&](const std::string& name) -> std::optional<ContextSymbol>
				{
					const std::optional<GraphRow> found = graph.Locate(sources.repositoryId, name);
					if (!found)
						return std::nullopt;
					return ContextSymbol{ found->name, found->relPath, found->line, found->detail };
				};
				index.testsReaching = [&](const std::string& name)
				{
					for (const ChangedSymbol& symbol : changeSet.symbols)
						if (symbol.qualifiedName == name || symbol.name == name)
							return symbol.testsReaching;
					return std::vector<std::string>();
				};
				index.family = [&](const std::string& name)
				{
					std::vector<std::string> lines;
					const std::size_t scope = name.rfind("::");
					if (scope != std::string::npos)
					{
						std::string bases;
						for (const GraphRow& row : graph.ClassAncestors(sources.repositoryId, name.substr(0, scope), 6))
							bases += (bases.empty() ? "" : ", ") + row.name + " " + row.relPath + ":" + std::to_string(row.line);
						if (!bases.empty())
							lines.push_back("bases of " + name.substr(0, scope) + ": " + bases);
					}
					for (const ChangedSymbol& symbol : changeSet.symbols)
						if (symbol.qualifiedName == name || symbol.name == name)
						{
							std::string derived;
							for (const std::string& other : symbol.derived)
								derived += (derived.empty() ? "" : ", ") + other;
							if (!derived.empty())
								lines.push_back("derived: " + derived);
							std::string overrides;
							for (const std::string& other : symbol.overrides)
								overrides += (overrides.empty() ? "" : ", ") + other;
							if (!overrides.empty())
								lines.push_back("overrides: " + overrides);
						}
					return lines;
				};
				index.recentCommits = [&](const std::string& relPath)
				{
					std::vector<std::string> commits;
					std::istringstream stream(GitText(sources.root, { "log", "-5", "--format=%h %s", branch, "--", relPath }));
					for (std::string line; std::getline(stream, line);)
						if (!line.empty())
							commits.push_back(line);
					return commits;
				};
				index.listFiles = [&]
				{
					std::vector<std::string> paths;
					Statement rows = sources.database.ForThisThread().Prepare("SELECT rel_path FROM files WHERE repo_id = ? LIMIT 5000");
					rows.Bind(1, sources.repositoryId);
					while (rows.Step())
						paths.push_back(rows.Text(0));
					return paths;
				};
				index.filesWithStem = [&](const std::string& stem) { return graph.FilesWithStem(sources.repositoryId, stem); };
				index.testFiles = [&] { return graph.TestFiles(sources.repositoryId); };

				const PrContext context = GatherContext(files, index, depth, arguments["budget"].get<int>());
				const std::chrono::steady_clock::time_point contextDone = std::chrono::steady_clock::now();

				std::string story;
				if (snapshot)
				{
					const ado::WorkItem* workItem = nullptr;
					if (pullRequest != nullptr && !pullRequest->workItems.empty())
						workItem = snapshot->FindWorkItem(pullRequest->workItems.front().id);
					if (workItem == nullptr)
						workItem = snapshot->FindWorkItem(StoryFromBranch(branch));
					if (workItem != nullptr)
						story = ado::WorkItemToMarkdown(*workItem);
				}
				const std::string pullRequestText = pullRequest != nullptr ? ado::MergeViewToMarkdown(*pullRequest).substr(0, 12000) : std::string();
				const RuleSet rules = CommandRules(sources.root);
				const PrFlow& flow = *flowFound;
				std::vector<std::string> guidelineTags;
				for (const Json& tag : arguments["guideline_tags"])
					if (tag.is_string())
						guidelineTags.push_back(tag.get<std::string>());
				guidelineTags = guidelineTags.empty() ? flow.guidelineTags : ParseTagList(JoinTagList(guidelineTags));
				const std::vector<GuidelineCard> guidelineCards = SelectGuidelines(rules, guidelineTags);
				const std::string guidelines = GuidelinesMarkdown(guidelineCards, sources.guidelines ? sources.guidelines() : std::string(), guidelineTags);
				const std::chrono::steady_clock::time_point checksStarted = std::chrono::steady_clock::now();
				const std::string checks = ChecksMarkdown(sources.root, branch, arguments["checks_level"].get<int>(), forChecks, &rules, base, &gitCache);
				const std::chrono::steady_clock::time_point checksDone = std::chrono::steady_clock::now();

				const std::vector<PacketCard> cards = OrderCards(flow, story, pullRequestText, ChangesMarkdown(files), PrContextMarkdown(context), checks, guidelines);
				CommandResult result;
				result.text = PacketText(flow, cards);
				result.data = PacketJson(flow, cards, branch, report.base, Now(), depth, context);
				result.data["pr"] = pullRequest != nullptr ? pullRequest->pullRequest.id : 0;
				result.data["id"] = PacketId(result.data["pr"].get<int>(), branch);
				result.data["gatherTokens"] = context.tokens;
				if (!guidelineTags.empty())
					result.data["guidelineTags"] = guidelineTags;
				else
					result.data.erase("guidelineTags");
				if (!guidelineCards.empty())
				{
					Json ids = Json::array();
					for (const GuidelineCard& card : guidelineCards)
						ids.push_back(card.id);
					result.data["guidelines"] = ids;
				}
				if (arguments["with_cards"].get<bool>())
				{
					Json all = Json::array();
					for (const PacketCard& card : cards)
						all.push_back({ { "id", card.id }, { "title", card.title }, { "on", card.on }, { "tokens", card.tokens }, { "text", card.text } });
					result.data["cards"] = all;
					result.data["footer"] = flow.footer;
					result.data["extra"] = flow.extra;
				}
				const std::chrono::steady_clock::time_point runDone = std::chrono::steady_clock::now();
				Log(LogLevel::Info, "pr_context phases: load=" + PhaseSeconds(runStarted, reviewStarted) + " review=" + PhaseSeconds(reviewStarted, reviewDone)
					+ " changeset=" + PhaseSeconds(reviewDone, changeSetDone) + " context=" + PhaseSeconds(changeSetDone, contextDone)
					+ " checks=" + PhaseSeconds(checksStarted, checksDone) + " assemble=" + PhaseSeconds(checksDone, runDone)
					+ " total=" + PhaseSeconds(runStarted, runDone) + " git=" + std::to_string(ProcessStartCount() - processesAtStart));
				return result;
			} });
	}
}
