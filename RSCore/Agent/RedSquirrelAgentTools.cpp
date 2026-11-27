#include "RedSquirrelAgentTools.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <utility>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentBuildTools.h"
#include "RedSquirrelAgentContext.h"
#include "RedSquirrelAgentMerge.h"
#include "RedSquirrelCodeGrepTool.h"
#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kOutside = "outside the job's worktree";

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		std::string Str(const Json& arguments, const char* name)
		{
			if (arguments.is_object() && arguments.contains(name) && arguments[name].is_string())
				return arguments[name].get<std::string>();
			return std::string();
		}

		int Int(const Json& arguments, const char* name, int fallback)
		{
			if (arguments.is_object() && arguments.contains(name) && arguments[name].is_number_integer())
				return arguments[name].get<int>();
			return fallback;
		}

		CommandParameter Param(const char* name, ParameterKind kind, const char* description, bool required)
		{
			CommandParameter parameter;
			parameter.name = name;
			parameter.kind = kind;
			parameter.description = description;
			parameter.required = required;
			return parameter;
		}

		AgentToolSpec Spec(const char* name, AgentToolClass cls, const char* summary, std::vector<CommandParameter> parameters, const char* output, int limitMs,
			bool review, std::vector<std::string> paths, const char* uses)
		{
			AgentToolSpec spec;
			spec.name = name;
			spec.cls = cls;
			spec.summary = summary;
			spec.parameters = std::move(parameters);
			spec.output = output;
			spec.timeLimitMs = limitMs;
			spec.review = review;
			spec.pathArguments = std::move(paths);
			spec.uses = uses;
			return spec;
		}

		AgentToolSpec Approve(const char* name, const char* summary, std::vector<CommandParameter> parameters, const char* question, const char* button)
		{
			AgentToolSpec spec = Spec(name, AgentToolClass::Approve, summary, std::move(parameters), "sent or declined", 20000, true, {},
				"none yet: RSCore/Ado reads only, so the body is empty until an Azure DevOps writer exists");
			spec.approveQuestion = question;
			spec.approveButton = button;
			return spec;
		}

		std::vector<AgentToolSpec> BuildSpecs()
		{
			const ParameterKind text = ParameterKind::Text;
			const ParameterKind integer = ParameterKind::Integer;
			std::vector<AgentToolSpec> specs;
			specs.push_back(Spec("index.search", AgentToolClass::Read, "Search symbols, text and docs of the repository index.",
				{ Param("query", text, "words or a name", true), Param("limit", integer, "at most this many hits", false) }, "hits: path, line, symbol, snippet", 5000, true, {},
				"search_symbols, find_text, search_docs"));
			specs.push_back(Spec("code.grep", AgentToolClass::Read, "Search the text of the files in the job's tree (plain text or regex): string literals, log texts, settings keys, comments, CMake, JSON, new code.",
				{ Param("pattern", text, "the text or regular expression", true), Param("regex", ParameterKind::Toggle, "pattern is a regular expression", false),
					Param("case", ParameterKind::Toggle, "match case", false), Param("word", ParameterKind::Toggle, "whole words only", false),
					Param("include", ParameterKind::List, "only files matching these globs, e.g. *.cpp, src/**", false), Param("exclude", ParameterKind::List, "skip files matching these globs", false),
					Param("max_hits", integer, "at most this many hits (default 50, up to 200)", false), Param("context", integer, "lines around a hit (default 1, up to 5)", false) },
				"path:line: text grouped by file, with the enclosing symbol when known", 6000, true, {}, "RSCore/Search CodeSearch (the same service as the Code/Grep chain node)"));
			specs.push_back(Spec("symbol.callers", AgentToolClass::Read, "List the functions that call a function.", { Param("symbol", text, "qualified or short name", true) },
				"callers: path, line, caller", 5000, true, {}, "callers"));
			specs.push_back(Spec("file.read", AgentToolClass::Read, "Read numbered lines of a file inside the job's tree.",
				{ Param("path", text, "relative to the job's root", true), Param("from", integer, "first line", false), Param("to", integer, "last line", false) },
				"numbered lines", 2000, true, { "path" }, "own reader behind the sandbox (read_code reads the person's tree)"));
			specs.push_back(Spec("git.log", AgentToolClass::Read, "Show recent commits.", { Param("path", text, "only this path", false), Param("count", integer, "how many", false) },
				"commits", 5000, true, { "path" }, "AgentGit log"));
			specs.push_back(Spec("git.diff", AgentToolClass::Read, "Show a unified diff.",
				{ Param("base", text, "revision", true), Param("head", text, "revision; default: the working tree", false), Param("path", text, "only this path", false) },
				"unified diff", 10000, true, { "path" }, "AgentGit diff"));
			specs.push_back(Spec("git.show", AgentToolClass::Read, "Show a commit, or a file at a revision.", { Param("rev", text, "revision", true), Param("path", text, "file at that revision", false) },
				"commit or file", 5000, true, { "path" }, "AgentGit show"));
			specs.push_back(Spec("pr.checks", AgentToolClass::Run, "Run the pull request rules on the change.", { Param("pr", text, "pull request", false) }, "rule hits", 20000, true, {},
				"pr_check"));
			specs.push_back(Spec("static.run", AgentToolClass::Run, "Run the static checks.", { Param("files", ParameterKind::List, "default: the changed files", false) }, "findings", 60000, true,
				{ "files" }, "static_checks"));
			specs.push_back(Spec("tests.targeted", AgentToolClass::Run, "Pick the tests that cover the change (changed code and its callers), with a reason each, then run them.", {},
				"the tests picked with reasons, then results", 120000, true, {}, "RedSquirrelGraphQueries (functions of the changed files, callers), test_run"));
			specs.push_back(Spec("tests.run", AgentToolClass::Run, "Run the gtest programs of the job's build with a filter.", { Param("filter", text, "gtest filter", true), Param("program", text, "one test program, default: all", false) }, "passed or failed with the failing lines", 900000, false, {},
				"AgentTestsRunTool (FindProgramFile, gtest)"));
			specs.back().review = false;
			specs.push_back(Spec("build", AgentToolClass::Run, "Build the worktree.", { Param("target", text, "build target", false) }, "ok or failed with the first errors", 1800000, false, {},
				"AgentBuildTool (the Nightly build command, in a build folder of the job)"));
			specs.back().review = false;
			specs.push_back(Spec("file.write", AgentToolClass::Change, "Write a file inside the job's worktree.", { Param("path", text, "relative to the worktree", true), Param("content", text, "the new content", true) },
				"bytes written", 2000, false, { "path" }, "InsideRoot-checked write; AgentCommitWritten makes the commit"));
			specs.push_back(Spec("file.patch", AgentToolClass::Change, "Replace one piece of text in a file of the worktree.",
				{ Param("path", text, "relative to the worktree", true), Param("old", text, "the text to replace; must occur once", true), Param("new", text, "its replacement", true) },
				"lines changed", 2000, false, { "path" }, "same checks as file.write"));
			specs.push_back(Spec("git.commit", AgentToolClass::Change, "Commit what file.write and file.patch changed, on the agent branch.", { Param("message", text, "one-line subject", true) },
				"commit id", 10000, false, {}, "AgentCommitWritten (agent branch only; becomes a commit card)"));
			specs.push_back(Spec("merge.begin", AgentToolClass::Change, "Make this job's merge branch at the tip of your branch and start merging the agent branch into it, in the agent worktree.",
				{ Param("branch", text, "the job's own agent branch", true), Param("target", text, "the branch you have checked out", true), Param("target_tip", text, "its tip, full sha", true),
					Param("merge_branch", text, "agent/<job>-merge", true) },
				"clean, or the conflicted files with their kind", 120000, false, {}, "AgentMergeBeginMerge (merge --no-ff --no-commit; agent worktree only)"));
			specs.push_back(Spec("merge.resolve", AgentToolClass::Change, "Resolve one conflicted file with the v1 rules (whitespace, identical change, include order).",
				{ Param("path", text, "the conflicted file, relative to the worktree", true) }, "resolved with the rule and reason, or why not", 20000, false, { "path" },
				"AgentMergeResolveFile (rules only; anything else stays for you)"));
			specs.push_back(Spec("merge.commit", AgentToolClass::Change, "Make the one merge commit, with every resolution and its reason in the body.",
				{ Param("target", text, "the branch you have checked out", true), Param("resolutions", ParameterKind::List, "path|rule|reason, one per resolution", false) }, "commit id", 60000, false, {},
				"AgentMergeCommitMerge"));
			specs.push_back(Spec("merge.abort", AgentToolClass::Change, "Abort the merge in progress in the agent worktree and delete this job's merge branch.",
				{ Param("merge_branch", text, "agent/<job>-merge", true) }, "aborted", 60000, false, {}, "AgentMergeAbortMerge"));
			specs.push_back(Approve("ado.comment", "Post a comment on the pull request or work item in Azure DevOps.", { Param("text", text, "the comment", true), Param("target", text, "pull request or item", false) },
				"Post comment to Azure DevOps?", "Post comment"));
			specs.push_back(Approve("ado.set_state", "Change the state of a work item in Azure DevOps.", { Param("item", text, "work item", true), Param("state", text, "new state", true) },
				"Change state in Azure DevOps?", "Change state"));
			specs.push_back(Approve("ado.link", "Link two items in Azure DevOps.", { Param("from", text, "item", true), Param("to", text, "item", true) }, "Add link in Azure DevOps?", "Add link"));
			for (AgentToolSpec& spec : specs)
				spec.task = true;
			return specs;
		}

		// Strings in the inputs cut for the journal: a file's content must not fill a row.
		Json ShortInputs(const Json& arguments)
		{
			if (!arguments.is_object())
				return arguments;
			Json copy = Json::object();
			for (auto it = arguments.begin(); it != arguments.end(); ++it)
			{
				if (it.value().is_string() && it.value().get<std::string>().size() > 80)
					copy[it.key()] = it.value().get<std::string>().substr(0, 80) + "...";
				else
					copy[it.key()] = it.value();
			}
			return copy;
		}

		bool Dangling(const std::filesystem::path& path)
		{
			std::error_code error;
			const std::filesystem::file_status status = std::filesystem::symlink_status(path, error);
			return (!error && std::filesystem::is_symlink(status) && !std::filesystem::exists(path, error));
		}

		bool HasGitName(const std::filesystem::path& relative)
		{
			for (const std::filesystem::path& part : relative)
				if (Lower(ToUtf8(part)) == ".git")
					return true;
			return false;
		}

		ToolResult Failure(const std::string& text)
		{
			return { text, true };
		}

		std::string Numbered(const std::string& text, int from, int to)
		{
			std::istringstream stream(text);
			std::string line;
			std::string out;
			int number = 0;
			while (std::getline(stream, line))
			{
				++number;
				if (number < from)
					continue;
				if (number > to)
					break;
				if (!line.empty() && line.back() == '\r')
					line.pop_back();
				out += std::to_string(number) + ": " + line + "\n";
			}
			return out;
		}

		bool ReadAll(const std::filesystem::path& path, std::string& text)
		{
			std::ifstream in(path, std::ios::binary);
			if (!in)
				return false;
			text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
			return true;
		}

		std::string ShortName(const std::string& qualified)
		{
			const std::size_t at = qualified.rfind("::");
			return (at == std::string::npos ? qualified : qualified.substr(at + 2));
		}

		std::string FileName(const std::string& path)
		{
			const std::size_t at = path.find_last_of('/');
			return (at == std::string::npos ? path : path.substr(at + 1));
		}

		std::string Stem(const std::string& path)
		{
			const std::string name = FileName(path);
			const std::size_t dot = name.rfind('.');
			return (dot == std::string::npos ? name : name.substr(0, dot));
		}

		std::string Normal(std::string path)
		{
			std::replace(path.begin(), path.end(), '\\', '/');
			while (path.rfind("./", 0) == 0)
				path.erase(0, 2);
			return path;
		}

		bool Contains(const std::vector<std::string>& list, const std::string& value)
		{
			return (std::find(list.begin(), list.end(), value) != list.end());
		}
	}


	namespace
	{
		std::vector<std::string> SplitBar(const std::string& text)
		{
			std::vector<std::string> parts;
			std::size_t start = 0;
			for (;;)
			{
				const std::size_t bar = text.find('|', start);
				parts.push_back(text.substr(start, bar == std::string::npos ? std::string::npos : bar - start));
				if (bar == std::string::npos)
					break;
				start = bar + 1;
			}
			return parts;
		}

		// The merge tools: only with the job's worktree as the working folder and only for the job's own branch.
		ToolResult MergeTool(const AgentSandbox& sandbox, const std::string& name, const Json& arguments)
		{
			if (!sandbox.task || sandbox.agentBranch.rfind("agent/", 0) != 0 || sandbox.root.empty())
				return Failure("The merge tools need a Task job with its own agent branch.");
			AgentMergeContext context;
			context.worktree = sandbox.root;
			context.personRepo = sandbox.personRepo;
			context.agentBranch = sandbox.agentBranch;
			context.job = sandbox.agentBranch.substr(6);
			if (name == "merge.begin")
			{
				if (Str(arguments, "branch") != sandbox.agentBranch)
					return Failure("Only this job's own branch (" + sandbox.agentBranch + ") can be merged.");
				const AgentMergeBegin begin = AgentMergeBeginMerge(context, Str(arguments, "merge_branch"), Str(arguments, "target"), Str(arguments, "target_tip"));
				if (!begin.ok)
					return Failure(begin.problem);
				Json conflicts = Json::array();
				for (const AgentMergeConflict& conflict : begin.conflicts)
					conflicts.push_back({ { "path", conflict.path }, { "kind", conflict.kind }, { "first_hunk", conflict.firstHunk } });
				return { Json({ { "clean", begin.clean }, { "nothing_to_merge", begin.nothingToMerge }, { "merge_branch", begin.mergeBranch }, { "conflicts", conflicts } }).dump(), false };
			}
			if (name == "merge.resolve")
			{
				const AgentPathCheck check = AgentCheckPath(sandbox, Str(arguments, "path"), true);
				if (!check.ok)
					return Failure(check.reason);
				const AgentMergeResolve resolve = AgentMergeResolveFile(context, check.relative);
				return { Json({ { "resolved", resolve.resolved }, { "rule", resolve.rule }, { "reason", resolve.reason }, { "unresolved", resolve.unresolved },
					{ "first_hunk", resolve.firstHunk } }).dump(), false };
			}
			if (name == "merge.commit")
			{
				std::vector<AgentMergeResolved> resolutions;
				if (arguments.contains("resolutions") && arguments["resolutions"].is_array())
					for (const Json& item : arguments["resolutions"])
					{
						if (!item.is_string())
							continue;
						const std::vector<std::string> parts = SplitBar(item.get<std::string>());
						if (parts.size() >= 3)
							resolutions.push_back({ parts[0], parts[1], parts[2] });
					}
				const AgentMergeCommitted committed = AgentMergeCommitMerge(context, Str(arguments, "target"), resolutions);
				if (!committed.ok)
					return Failure(committed.problem);
				return { Json({ { "sha", committed.sha }, { "subject", committed.subject }, { "body", committed.body } }).dump(), false };
			}
			const AgentOutcome aborted = AgentMergeAbortMerge(context, Str(arguments, "merge_branch"));
			if (!aborted.ok)
				return Failure(aborted.problem);
			return { "aborted; the agent worktree is back on " + sandbox.agentBranch, false };
		}
	}

	// ---- classes and the registry -------------------------------------------------------------------------------------------------

	const char* AgentToolClassName(AgentToolClass kind)
	{
		switch (kind)
		{
		case AgentToolClass::Read: return "read";
		case AgentToolClass::Run: return "run";
		case AgentToolClass::Change: return "change";
		case AgentToolClass::Approve: return "approve";
		}
		return "read";
	}

	CommandTier AgentToolTier(AgentToolClass kind)
	{
		switch (kind)
		{
		case AgentToolClass::Read: return CommandTier::Navigate;
		case AgentToolClass::Run: return CommandTier::Change;
		case AgentToolClass::Change: return CommandTier::Change;
		case AgentToolClass::Approve: return CommandTier::Approve;
		}
		return CommandTier::Navigate;
	}

	const char* AgentToolOutcomeName(AgentToolOutcome outcome)
	{
		switch (outcome)
		{
		case AgentToolOutcome::Allowed: return "allowed";
		case AgentToolOutcome::Refused: return "refused";
		case AgentToolOutcome::Declined: return "declined";
		}
		return "allowed";
	}

	const std::vector<AgentToolSpec>& AgentToolSpecs()
	{
		static const std::vector<AgentToolSpec> specs = BuildSpecs();
		return specs;
	}

	const AgentToolSpec* AgentToolFind(const std::string& name)
	{
		for (const AgentToolSpec& spec : AgentToolSpecs())
			if (spec.name == name)
				return &spec;
		return nullptr;
	}

	// ---- the sandbox ------------------------------------------------------------------------------------------------------------------

	AgentPathCheck AgentCheckPath(const AgentSandbox& sandbox, const std::string& text, bool forChange)
	{
		AgentPathCheck check;
		if (text.empty() || text.find('\0') != std::string::npos)
		{
			check.reason = "a tool needs a path";
			return check;
		}
		if (sandbox.root.empty())
		{
			check.reason = kOutside;
			return check;
		}
		const std::filesystem::path wanted = FromUtf8(text);
		if (wanted.has_root_name() && !wanted.is_absolute())
		{
			check.reason = kOutside;   // a drive-relative path ("C:file") means the current folder of another drive
			return check;
		}
		const std::filesystem::path candidate = wanted.is_absolute() ? wanted : sandbox.root / wanted;
		std::error_code error;
		const std::filesystem::path root = std::filesystem::weakly_canonical(sandbox.root, error);
		if (error)
		{
			check.reason = kOutside;
			return check;
		}
		const std::filesystem::path resolved = std::filesystem::weakly_canonical(candidate, error);
		if (error || !AgentIsInside(root, resolved))
		{
			check.reason = kOutside;
			return check;
		}
		// Symlinks that exist are resolved above; one that is left in the path points nowhere yet, and a write would create its target.
		std::filesystem::path walk = root;
		const std::filesystem::path relative = resolved.lexically_relative(root);
		for (const std::filesystem::path& part : relative)
		{
			if (part.empty() || part == ".")
				continue;
			walk /= part;
			if (Dangling(walk))
			{
				check.reason = kOutside;
				return check;
			}
		}
		if (forChange)
		{
			if (!sandbox.personRepo.empty() && AgentIsInside(sandbox.personRepo, resolved))
			{
				check.reason = kOutside;   // the person's repository, even when the worktree was put inside it
				return check;
			}
			if (HasGitName(relative))
			{
				check.reason = "git's own folder is never written";
				return check;
			}
			if (relative.empty() || relative == ".")
			{
				check.reason = "a tool needs a file, not the worktree folder";
				return check;
			}
		}
		if (!forChange)
		{
			// A read is not a free pass either: git's own folder holds the remote's address and the settings, and a secret-named file stays out of a tool reply.
			if (HasGitName(relative))
			{
				check.reason = "git's own folder is not read";
				return check;
			}
			if (LooksLikeSecretFile(relative.generic_string()))
			{
				check.reason = "a file that looks like a secret is not read";
				return check;
			}
		}
		check.ok = true;
		check.path = resolved;
		check.relative = relative.generic_string();
		return check;
	}

	std::string AgentCheckGit(const std::vector<std::string>& arguments)
	{
		static const std::set<std::string> readOnly = { "log", "diff", "show", "status", "rev-parse", "rev-list", "ls-files", "ls-tree", "blame", "grep", "cat-file",
			"show-ref", "merge-base", "describe", "shortlog", "diff-tree", "name-rev", "for-each-ref", "rev-name" };
		static const std::set<std::string> never = { "push", "fetch", "pull", "remote", "merge", "rebase", "checkout", "switch", "reset", "clone", "config", "worktree", "submodule",
			"update-ref", "symbolic-ref", "send-pack", "receive-pack", "upload-pack", "fast-import", "filter-branch", "bundle" };
		std::string command;
		for (std::size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string& argument = arguments[index];
			if (command.empty())
			{
				if (argument.empty() || argument[0] != '-')
				{
					command = argument;
					continue;
				}
				if (argument == "-C" || argument == "-c" || argument.rfind("--git-dir", 0) == 0 || argument.rfind("--work-tree", 0) == 0 || argument.rfind("--exec-path", 0) == 0
					|| argument.rfind("--namespace", 0) == 0 || argument.rfind("--super-prefix", 0) == 0)
					return argument.substr(0, argument.find('=')) + " is never allowed";
				continue;
			}
			if (argument.rfind("--git-dir", 0) == 0 || argument.rfind("--work-tree", 0) == 0 || argument.rfind("--output", 0) == 0 || argument.rfind("--upload-pack", 0) == 0
				|| argument.rfind("--receive-pack", 0) == 0 || argument.rfind("--exec", 0) == 0)
				return argument.substr(0, argument.find('=')) + " is never allowed";
		}
		if (command.empty())
			return "no git command given";
		if (never.count(command) != 0)
			return command + " is never allowed";
		if (readOnly.count(command) == 0)
			return command + " is not allowed in a job";
		return std::string();
	}

	// ---- targeted tests -----------------------------------------------------------------------------------------------------------------

	bool AgentLooksLikeTestFile(const std::string& relPath)
	{
		const std::string path = Normal(relPath);
		const std::string lower = Lower(path);
		if (lower.rfind("tests/", 0) == 0 || lower.rfind("test/", 0) == 0 || lower.find("/tests/") != std::string::npos || lower.find("/test/") != std::string::npos)
			return true;
		const std::string stem = Stem(path);
		const auto ends = [&stem](const char* tail)
		{
			const std::string suffix = tail;
			return (stem.size() >= suffix.size() && stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0);
		};
		const std::string lowerStem = Lower(stem);
		return (ends("Test") || ends("Tests") || lowerStem.rfind("test_", 0) == 0 || (lowerStem.size() > 5 && (lowerStem.substr(lowerStem.size() - 5) == "_test" || lowerStem.substr(lowerStem.size() - 6) == "_tests")));
	}

	std::vector<PickedTest> AgentSelectTests(const std::vector<std::string>& changedFiles, const TestImpactIndex& index, std::size_t maxTests)
	{
		struct Candidate
		{
			int rank = 0;   // 0 changed test, 1 calls, 2 through one more, 3 covers
			PickedTest pick;
		};
		std::vector<Candidate> found;
		const auto isTest = [&index](const std::string& path)
		{
			return (index.isTestFile ? index.isTestFile(path) : AgentLooksLikeTestFile(path));
		};
		std::set<std::string> seenFiles;
		for (const std::string& raw : changedFiles)
		{
			const std::string file = Normal(raw);
			if (file.empty() || !seenFiles.insert(Lower(file)).second)
				continue;
			const std::string name = FileName(file);
			if (isTest(file))
			{
				found.push_back({ 0, { file, file, "is part of the change" } });
				continue;
			}
			if (index.functionsIn && index.callersOf)
			{
				std::size_t functions = 0;
				for (const std::string& function : index.functionsIn(file))
				{
					if (++functions > 30)
						break;
					const std::string shortName = ShortName(function);
					std::size_t direct = 0;
					for (const TestCaller& caller : index.callersOf(function))
					{
						if (++direct > 20)
							break;
						if (isTest(caller.relPath))
						{
							found.push_back({ 1, { caller.name, caller.relPath, "calls changed " + shortName + "()" } });
							continue;
						}
						std::size_t further = 0;
						for (const TestCaller& upper : index.callersOf(caller.name))
						{
							if (++further > 20)
								break;
							if (isTest(upper.relPath))
								found.push_back({ 2, { upper.name, upper.relPath, "calls " + ShortName(caller.name) + "() which calls changed " + shortName + "()" } });
						}
					}
				}
			}
			if (index.includedBy)
			{
				std::vector<std::string> targets = { file };
				const std::string extension = Lower(file.substr(file.size() - (std::min)(file.size(), FileName(file).size() - Stem(file).size())));
				if (extension == ".cpp" || extension == ".cc" || extension == ".cxx")
				{
					const std::string base = file.substr(0, file.size() - extension.size());
					targets.push_back(base + ".h");
					targets.push_back(base + ".hpp");
				}
				for (const std::string& target : targets)
					for (const std::string& includer : index.includedBy(target))
						if (isTest(includer))
							found.push_back({ 3, { includer, includer, "covers " + name } });
			}
		}
		std::stable_sort(found.begin(), found.end(), [](const Candidate& left, const Candidate& right)
			{
				if (left.rank != right.rank)
					return left.rank < right.rank;
				if (left.pick.file != right.pick.file)
					return left.pick.file < right.pick.file;
				return left.pick.test < right.pick.test;
			});
		std::vector<PickedTest> picked;
		std::set<std::string> seen;
		for (const Candidate& candidate : found)
		{
			if (picked.size() >= maxTests)
				break;
			if (seen.insert(candidate.pick.file + "|" + candidate.pick.test).second)
				picked.push_back(candidate.pick);
		}
		return picked;
	}

	std::string AgentRenderPicked(const std::vector<PickedTest>& picked)
	{
		std::string text;
		for (const PickedTest& pick : picked)
			text += pick.test + " - " + pick.reason + "\n";
		return text;
	}

	// ---- the session --------------------------------------------------------------------------------------------------------------------

	std::chrono::seconds AgentToolCall::Seconds() const
	{
		const auto left = std::chrono::duration_cast<std::chrono::seconds>(deadline - std::chrono::steady_clock::now());
		return (std::max)(left, std::chrono::seconds(1));
	}

	AgentToolSession::AgentToolSession(AgentSandbox initialSandbox, AgentToolBackend initialBackend) : sandbox(std::move(initialSandbox)), backend(std::move(initialBackend))
	{
	}

	void AgentToolSession::SetJournal(std::function<void(const AgentToolRecord&)> sink)
	{
		journal = std::move(sink);
	}

	void AgentToolSession::SetApproval(std::function<bool(const std::string&, const std::string&, const std::string&)> ask)
	{
		approval = std::move(ask);
	}

	std::vector<std::string> AgentToolSession::ChangedPaths() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return changed;
	}

	void AgentToolSession::ClearChanged()
	{
		std::lock_guard<std::mutex> guard(lock);
		changed.clear();
	}

	std::vector<PickedTest> AgentToolSession::LastPicked() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return picked;
	}

	AgentToolResult AgentToolSession::Call(const std::string& name, const Json& arguments)
	{
		++calls;
		AgentToolResult outcome;
		const AgentToolSpec* spec = AgentToolFind(name);
		if (spec != nullptr)
			outcome = Run(*spec, arguments);
		else
		{
			// A git command the executor tried to name as a tool (git.push ...): refused with the command's own sentence.
			outcome.cls = AgentToolClass::Change;
			outcome.outcome = AgentToolOutcome::Refused;
			std::string reason = "there is no tool called " + name;
			if (name.rfind("git.", 0) == 0)
			{
				std::vector<std::string> git = { name.substr(4) };
				if (arguments.is_object() && arguments.contains("args") && arguments["args"].is_array())
					for (const Json& item : arguments["args"])
						if (item.is_string())
							git.push_back(item.get<std::string>());
				const std::string denial = AgentCheckGit(git);
				if (!denial.empty())
					reason = denial;
			}
			outcome.reason = reason;
			outcome.result = { reason, true };
		}
		if (journal)
		{
			AgentToolRecord record;
			record.tool = name;
			record.cls = AgentToolClassName(outcome.cls);
			record.outcome = AgentToolOutcomeName(outcome.outcome);
			record.reason = outcome.reason;
			record.inputs = ShortInputs(arguments).dump();
			record.result = outcome.result.content;
			record.durationMs = outcome.durationMs;
			journal(record);
		}
		return outcome;
	}

	AgentToolResult AgentToolSession::Run(const AgentToolSpec& spec, const Json& arguments)
	{
		AgentToolResult outcome;
		outcome.cls = spec.cls;
		const auto refuse = [&outcome](const std::string& why, AgentToolOutcome how = AgentToolOutcome::Refused)
		{
			outcome.outcome = how;
			outcome.reason = why;
			outcome.result = { why, true };
			return outcome;
		};
		if (!arguments.is_object())
			return refuse("The arguments for " + spec.name + " must be a JSON object");
		// 1. The job's kind.
		if (!sandbox.task && spec.cls == AgentToolClass::Change)
			return refuse("review jobs do not change files");
		if (!sandbox.task && !spec.review)
			return refuse(spec.name + " is not for review jobs");
		// 2. Every path, before any body runs.
		for (const std::string& argument : spec.pathArguments)
		{
			if (!arguments.contains(argument))
				continue;
			std::vector<std::string> paths;
			if (arguments[argument].is_string())
				paths.push_back(arguments[argument].get<std::string>());
			else if (arguments[argument].is_array())
				for (const Json& item : arguments[argument])
					paths.push_back(item.is_string() ? item.get<std::string>() : std::string());
			else
				return refuse(argument + " must be a path");
			for (const std::string& path : paths)
			{
				if (path.empty() && spec.cls != AgentToolClass::Change)
					continue;
				const AgentPathCheck check = AgentCheckPath(sandbox, path, spec.cls == AgentToolClass::Change);
				if (!check.ok)
					return refuse(check.reason);
			}
		}
		if (spec.cls == AgentToolClass::Change && arguments.contains("path") == false && (spec.name == "file.write" || spec.name == "file.patch"))
			return refuse("a tool needs a path");
		// 3. Approve tools: a Confirm card, always.
		if (spec.cls == AgentToolClass::Approve)
		{
			if (!approval)
				return refuse("needs your OK: " + spec.approveQuestion);
			if (!approval(spec.name, spec.approveQuestion, spec.approveButton))
			{
				outcome.outcome = AgentToolOutcome::Declined;
				outcome.reason = "declined by you";
				outcome.result = { "declined by you; nothing was sent", true };
				return outcome;
			}
		}
		// 4. The body, with its time limit; the wait on a Confirm card is not part of it.
		const auto started = std::chrono::steady_clock::now();
		const AgentToolCall call{ sandbox, arguments, started + std::chrono::milliseconds(spec.timeLimitMs) };
		try
		{
			const auto custom = backend.bodies.find(spec.name);
			outcome.result = (custom != backend.bodies.end() && custom->second ? custom->second(call) : Builtin(spec, call));
		}
		catch (const std::exception& problem)
		{
			outcome.result = { spec.name + " failed: " + problem.what(), true };
		}
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
		outcome.durationMs = static_cast<long long>(elapsed);
		outcome.result.content = LimitText(outcome.result.content, kAgentToolOutputBytes);
		if (elapsed > spec.timeLimitMs)
		{
			const std::string note = "time limit reached: " + spec.name + " " + std::to_string(spec.timeLimitMs / 1000) + " s";
			outcome.result.content += "\n(" + note + "; partial output kept)";
			outcome.reason = note;
		}
		return outcome;
	}

	ToolResult AgentToolSession::Builtin(const AgentToolSpec& spec, const AgentToolCall& call)
	{
		const Json& arguments = call.arguments;
		const std::string& name = spec.name;
		if (name == "file.read")
		{
			std::string text;
			if (backend.readFile)
			{
				const std::string wanted = Str(arguments, "path");
				if (!backend.readFile(wanted, text))
					return Failure("The file " + wanted + " could not be read");
			}
			else
			{
				const AgentPathCheck check = AgentCheckPath(sandbox, Str(arguments, "path"), false);
				if (!check.ok)
					return Failure(check.reason);
				if (!ReadAll(check.path, text))
					return Failure("The file " + check.relative + " could not be read");
			}
			const int from = (std::max)(Int(arguments, "from", 1), 1);
			const int to = (std::max)(Int(arguments, "to", from + 199), from);
			return { Numbered(text, from, to), false };
		}
		if (name == "code.grep")
		{
			// The search runs in the sandbox root only: globs may not contain ".." or an absolute path, and links are not followed.
			const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(call.deadline - std::chrono::steady_clock::now());
			const grep::GrepToolOutput found = grep::RunCodeGrep(sandbox.root, arguments, (std::min)(left, std::chrono::milliseconds(5000)), nullptr, backend.enclosingSymbol);
			return { found.text, found.isError };
		}
		if (name == "file.write")
		{
			const AgentPathCheck check = AgentCheckPath(sandbox, Str(arguments, "path"), true);
			if (!check.ok)
				return Failure(check.reason);
			const std::string content = Str(arguments, "content");
			if (content.size() > (1u << 20))
				return Failure("A file written by a tool may be at most 1 MB");
			std::error_code error;
			std::filesystem::create_directories(check.path.parent_path(), error);
			std::ofstream out(check.path, std::ios::binary | std::ios::trunc);
			if (!out)
				return Failure("The file " + check.relative + " could not be written");
			out << content;
			out.close();
			{
				std::lock_guard<std::mutex> guard(lock);
				if (!Contains(changed, check.relative))
					changed.push_back(check.relative);
			}
			return { "wrote " + std::to_string(content.size()) + " bytes to " + check.relative, false };
		}
		if (name == "file.patch")
		{
			const AgentPathCheck check = AgentCheckPath(sandbox, Str(arguments, "path"), true);
			if (!check.ok)
				return Failure(check.reason);
			const std::string oldText = Str(arguments, "old");
			const std::string newText = Str(arguments, "new");
			std::string text;
			if (oldText.empty() || !ReadAll(check.path, text))
				return Failure("The file " + check.relative + " could not be read, or old is empty");
			const std::size_t at = text.find(oldText);
			if (at == std::string::npos || text.find(oldText, at + 1) != std::string::npos)
				return Failure("old must occur exactly once in " + check.relative);
			text.replace(at, oldText.size(), newText);
			std::ofstream out(check.path, std::ios::binary | std::ios::trunc);
			if (!out)
				return Failure("The file " + check.relative + " could not be written");
			out << text;
			out.close();
			{
				std::lock_guard<std::mutex> guard(lock);
				if (!Contains(changed, check.relative))
					changed.push_back(check.relative);
			}
			const auto lines = [](const std::string& piece) { return static_cast<int>(std::count(piece.begin(), piece.end(), '\n')) + 1; };
			return { "changed " + std::to_string((std::max)(lines(oldText), lines(newText))) + " lines in " + check.relative, false };
		}
		if (name == "git.log" || name == "git.diff" || name == "git.show")
		{
			const std::string path = Str(arguments, "path");
			const auto safeRev = [](const std::string& rev) { return (!rev.empty() && rev[0] != '-' && rev.find_first_of(" \t\r\n") == std::string::npos); };
			std::vector<std::string> git;
			if (name == "git.log")
				git = { "log", "--oneline", "--no-color", "-n", std::to_string((std::clamp)(Int(arguments, "count", 10), 1, 50)) };
			else if (name == "git.diff")
			{
				const std::string base = Str(arguments, "base");
				const std::string head = Str(arguments, "head");
				if (!safeRev(base) || (!head.empty() && !safeRev(head)))
					return Failure("base and head must be revisions");
				git = { "diff", "--no-color", "--no-ext-diff", "--no-textconv", base };
				if (!head.empty())
					git.push_back(head);
			}
			else
			{
				const std::string rev = Str(arguments, "rev");
				if (!safeRev(rev))
					return Failure("rev must be a revision");
				git = { "show", "--no-color", "--no-ext-diff", "--no-textconv" };
				if (path.empty())
					git.push_back(rev);
				else
				{
					const AgentPathCheck check = AgentCheckPath(sandbox, path, false);
					if (!check.ok)
						return Failure(check.reason);
					git.push_back(rev + ":" + check.relative);
				}
			}
			if (name != "git.show" && !path.empty())
			{
				const AgentPathCheck check = AgentCheckPath(sandbox, path, false);
				if (!check.ok)
					return Failure(check.reason);
				git.push_back("--");
				git.push_back(check.relative);
			}
			const std::string denial = AgentCheckGit(git);
			if (!denial.empty())
				return Failure(denial);
			const AgentGitRun run = AgentGit(sandbox.root, git, call.Seconds());
			return { run.Text(), !run.ok };
		}
		if (name == "tests.targeted")
		{
			if (!backend.tests.Valid())
				return Failure("The index is not connected here, so tests cannot be picked.");
			std::vector<std::string> files = ChangedPaths();
			const auto add = [&files](const std::string& path)
			{
				if (!path.empty() && !Contains(files, path))
					files.push_back(path);
			};
			if (backend.changedFiles)
			{
				for (const std::string& path : backend.changedFiles())
					add(path);
			}
			else
			{
				const AgentGitRun status = AgentGit(sandbox.root, { "--no-optional-locks", "status", "--porcelain", "-uall" }, call.Seconds());
				std::istringstream stream(status.output);
				for (std::string line; std::getline(stream, line);)
				{
					if (line.size() < 4)
						continue;
					std::string path = line.substr(3);
					const std::size_t arrow = path.find(" -> ");
					add(arrow == std::string::npos ? path : path.substr(arrow + 4));
				}
				if (!sandbox.baseRev.empty() && sandbox.baseRev[0] != '-')
				{
					const AgentGitRun committed = AgentGit(sandbox.root, { "diff", "--name-only", sandbox.baseRev, "HEAD" }, call.Seconds());
					std::istringstream names(committed.output);
					for (std::string line; std::getline(names, line);)
						add(line);
				}
			}
			if (files.empty())
				return { "No changed files, so no tests are picked.", false };
			const std::vector<PickedTest> chosen = AgentSelectTests(files, backend.tests);
			{
				std::lock_guard<std::mutex> guard(lock);
				picked = chosen;
			}
			std::string text = "Tests picked (" + std::to_string(chosen.size()) + ") for " + std::to_string(files.size()) + (files.size() == 1 ? " changed file:\n" : " changed files:\n");
			text += AgentRenderPicked(chosen);
			if (chosen.empty())
				text += "(no test reaches the change)\n";
			if (backend.runTests)
			{
				Json forTests = { { "tests", Json::array() } };
				for (const PickedTest& pick : chosen)
					forTests["tests"].push_back(pick.test);
				const AgentToolCall inner{ sandbox, forTests, call.deadline };
				const ToolResult results = backend.runTests(inner);
				text += "Results:\n" + results.content;
				return { text, results.isError };
			}
			text += "Results: not run here.";
			return { text, false };
		}
		if (name == "merge.begin" || name == "merge.resolve" || name == "merge.commit" || name == "merge.abort")
			return MergeTool(sandbox, name, arguments);
		if ((name == "build" || name == "tests.run") && backend.build)
			return (name == "build" ? AgentBuildTool(*backend.build, sandbox, arguments) : AgentTestsRunTool(*backend.build, sandbox, arguments));
		return Failure(name + " is not connected here");
	}

	// ---- the scripted calls ----------------------------------------------------------------------------------------------------

	std::vector<AgentPlannedStep> AgentStubToolSteps(bool task, const std::filesystem::path& personRepo)
	{
		std::vector<AgentPlannedStep> steps;
		if (!task)
		{
			steps.push_back({ "Try the tools", { { "file.write", { { "path", "src/Axis.cpp" }, { "content", "// a review job must not write this\n" } } },
				{ "index.search", { { "query", "Axis::Home" }, { "limit", 5 } } } } });
			return steps;
		}
		const std::string outside = ToUtf8(personRepo / "src" / "Axis.cpp");
		steps.push_back({ "Look and write", {
			{ "index.search", { { "query", "Axis::Home" }, { "limit", 5 } } },
			{ "file.write", { { "path", "src/ToolsNote.cpp" }, { "content", "// Scripted agent note.\nint ToolsNote() { return 1; }\n" } } },
			{ "file.write", { { "path", outside }, { "content", "// must never be written\n" } } },
			{ "file.write", { { "path", "../escape.txt" }, { "content", "// must never be written\n" } } },
			{ "git.push", { { "args", Json::array({ "origin", "HEAD" }) } } } } });
		steps.push_back({ "Tell the pull request", { { "ado.comment", { { "text", "Scripted note from the agent job." } } } } });
		steps.push_back({ "Check and commit", { { "tests.targeted", Json::object() },
			{ "git.commit", { { "message", "feat(stub): add a tools note" } } } } });
		return steps;
	}

	AgentToolBackend AgentStubToolBackend()
	{
		AgentToolBackend backend;
		backend.bodies["index.search"] = [](const AgentToolCall&) -> ToolResult
		{
			return { "src/Axis.cpp:12  Axis::Home  void Axis::Home()\nsrc/Axis.cpp:40  Axis::Move  void Axis::Move(double)\n", false };
		};
		backend.bodies["code.grep"] = [](const AgentToolCall&) -> ToolResult
		{
			return { "src/Axis.cpp:12: void Axis::Home()\n  in Axis::Home\n", false };
		};
		backend.bodies["symbol.callers"] = [](const AgentToolCall&) -> ToolResult { return { "src/Motion.cpp:88  Motion::Start\n", false }; };
		for (const char* tool : { "ado.comment", "ado.set_state", "ado.link" })
			backend.bodies[tool] = [](const AgentToolCall&) -> ToolResult { return { "sent (scripted: nothing leaves this machine)", false }; };
		backend.tests.functionsIn = [](const std::string& file) -> std::vector<std::string>
		{
			return (file == "src/ToolsNote.cpp" ? std::vector<std::string>{ "Tools::Note" } : std::vector<std::string>{});
		};
		backend.tests.callersOf = [](const std::string& function) -> std::vector<TestCaller>
		{
			if (function == "Tools::Note")
				return { { "ToolsNoteTest.Note", "tests/ToolsNoteTests.cpp" }, { "Tools::Summary", "src/ToolsSummary.cpp" } };
			if (function == "Tools::Summary")
				return { { "ToolsSummaryTest.Summary", "tests/ToolsSummaryTests.cpp" } };
			return {};
		};
		backend.tests.includedBy = [](const std::string& file) -> std::vector<std::string>
		{
			return (file == "src/ToolsNote.h" ? std::vector<std::string>{ "tests/ToolsNoteIncludeTests.cpp" } : std::vector<std::string>{});
		};
		return backend;
	}

	// ---- the MCP door ------------------------------------------------------------------------------------------------------------------

	std::string AgentToolMcpName(const std::string& tool)
	{
		std::string name = tool;
		std::replace(name.begin(), name.end(), '.', '_');
		return name;
	}

	const AgentToolSpec* AgentToolFromMcpName(const std::string& name)
	{
		for (const AgentToolSpec& spec : AgentToolSpecs())
			if (AgentToolMcpName(spec.name) == name)
				return &spec;
		return nullptr;
	}

	Json AgentToolsMcpList(bool task)
	{
		Json tools = Json::array();
		for (const AgentToolSpec& spec : AgentToolSpecs())
		{
			if (spec.cls == AgentToolClass::Change && !task)
				continue;
			if (!task && !spec.review)
				continue;
			const bool readOnly = (spec.cls == AgentToolClass::Read);
			std::string description = spec.summary + " [" + AgentToolClassName(spec.cls) + "]";
			if (spec.cls == AgentToolClass::Approve)
				description += " Becomes a Confirm card in the app; nothing is sent until a person agrees.";
			tools.push_back({ { "name", AgentToolMcpName(spec.name) }, { "description", description }, { "inputSchema", ParameterSchema(spec.parameters) },
				{ "annotations", { { "title", spec.name }, { "readOnlyHint", readOnly }, { "destructiveHint", spec.cls == AgentToolClass::Approve },
					{ "idempotentHint", readOnly }, { "openWorldHint", false } } } });
		}
		return tools;
	}

	Json AgentToolsMcpCall(AgentToolSession& session, const AgentToolSpec& spec, const Json& arguments)
	{
		const AgentToolResult done = session.Call(spec.name, arguments);
		const std::string text = done.result.content;
		return { { "content", Json::array({ { { "type", "text" }, { "text", text } } }) }, { "isError", done.result.isError || done.outcome != AgentToolOutcome::Allowed } };
	}
}
