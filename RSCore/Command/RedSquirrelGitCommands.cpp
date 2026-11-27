#include "RedSquirrelGitCommands.h"

#include "RedSquirrelGitWorkspace.h"

#include <sstream>

#include "RedSquirrelGitService.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelTools.h"
#include "RedSquirrelUtf8.h"

namespace redsquirrel
{
	namespace
	{
		constexpr std::size_t kMaxOutput = 8000;   // about 2000 tokens per answer

		CommandParameter TextParameter(const char* name, const char* description, bool required, const char* value = "")
		{
			return { name, ParameterKind::Text, description, required, required ? Json() : Json(value), {}, {}, {} };
		}

		// git, read-only, in the repository; the error text when it fails.
		CommandResult ReadGit(const std::filesystem::path& root, std::vector<std::string> arguments, const char* nothing)
		{
			arguments.insert(arguments.begin(), { "-c", "core.pager=", "-c", "core.quotePath=false" });
			// These answer a person's or the agent's request now: first in the repository's queue; reads that only depend on
			// refs are kept until .git changes.
			GitRequest request;
			request.args = std::move(arguments);
			const ProcessResult run = GitServiceFor(root)->ExecuteCached(std::move(request), GitPriority::Interactive);
			if (!run.Succeeded() && !(run.exitCode == 1 && run.errors.empty()))   // grep finds nothing: exit 1, no error
				return CommandResult::Failed(run.errors.empty() ? "git failed" : ValidUtf8(run.errors.substr(0, 400)));
			CommandResult result;
			// A file in another encoding (or git's own garbage) must not break the JSON the answer travels in.
			result.text = run.output.empty() ? nothing : ValidUtf8(LimitText(run.output, kMaxOutput));
			return result;
		}

		// A git command that may change things, now, in the repository's queue (clears what the service kept).
		ProcessResult RunGitNow(const std::filesystem::path& root, std::vector<std::string> arguments)
		{
			return GitServiceFor(root)->Execute(std::move(arguments), GitPriority::Interactive);
		}

		std::string RefProblem(const std::string& ref)
		{
			return IsSafeRef(ref) ? std::string() : "Not a branch or commit name: " + ref;
		}

		std::string PathProblem(const std::filesystem::path& root, const std::string& relPath)
		{
			if (relPath.empty())
				return {};
			return (relPath.front() == '-' || !InsideRoot(root, relPath)) ? "That path is outside the repository: " + relPath : std::string();
		}
	}

	void AddGitCommands(CommandRegistry& registry, const std::filesystem::path& root, std::function<std::string()> applyMode,
		std::function<std::string(const std::string&, const std::vector<std::string>&)> wording)
	{
		registry.Add({ "git", "branch_grep", "Search the text of any branch without switching to it (git grep); gives file:line: text.",
			{ TextParameter("pattern", "Regular expression, e.g. 'MoveAbsolute|Home\\('", true),
			  TextParameter("ref", "Branch or commit, e.g. origin/feature/x", false, "HEAD"),
			  TextParameter("path", "Only under this folder or file", false) },
			CommandTier::Navigate, [root](const Json& arguments)
			{
				const std::string ref = arguments["ref"].get<std::string>();
				const std::string path = arguments["path"].get<std::string>();
				if (const std::string problem = RefProblem(ref) + PathProblem(root, path); !problem.empty())
					return CommandResult::Failed(problem);
				std::vector<std::string> command = { "grep", "-n", "-I", "-E", "-e", arguments["pattern"].get<std::string>(), ref, "--" };
				if (!path.empty())
					command.push_back(path);
				CommandResult result = ReadGit(root, command, "No matches");
				if (result.error.empty() && result.text != "No matches")
				{
					// "origin/x:motion/Axis.cpp:12:..." reads better without the ref on every line.
					std::istringstream lines(result.text);
					std::string shortened;
					for (std::string line; std::getline(lines, line);)
						shortened += (line.rfind(ref + ":", 0) == 0 ? line.substr(ref.size() + 1) : line) + "\n";
					result.text = shortened;
				}
				return result;
			} });

		registry.Add({ "git", "branch_diff", "Show what changed between two branches, for one file or all; stat=true gives only the counts.",
			{ TextParameter("base", "Branch or commit to compare with, e.g. origin/main", true),
			  TextParameter("head", "Branch or commit with the change", false, "HEAD"),
			  TextParameter("path", "Only this file or folder", false),
			  { "stat", ParameterKind::Toggle, "Only files and line counts", false, false, {}, {}, {} } },
			CommandTier::Navigate, [root](const Json& arguments)
			{
				const std::string base = arguments["base"].get<std::string>();
				const std::string head = arguments["head"].get<std::string>();
				const std::string path = arguments["path"].get<std::string>();
				if (const std::string problem = RefProblem(base) + RefProblem(head) + PathProblem(root, path); !problem.empty())
					return CommandResult::Failed(problem);
				// Three dots: what head added since it left base, as a pull request shows it.
				std::vector<std::string> command = { "diff", "--no-color", "--no-ext-diff", "--no-textconv", "-M", arguments["stat"].get<bool>() ? "--stat=200" : "--unified=3",
					base + "..." + head, "--" };
				if (!path.empty())
					command.push_back(path);
				return ReadGit(root, command, "No differences");
			} });

		registry.Add({ "git", "branch_file", "Read a file as it is on any branch, with line numbers, without switching to it.",
			{ TextParameter("path", "Repository-relative path", true),
			  TextParameter("ref", "Branch or commit", false, "HEAD"),
			  { "start_line", ParameterKind::Integer, "First line", false, 1, {}, 1.0, {} },
			  { "end_line", ParameterKind::Integer, "Last line; 0 is 200 lines on", false, 0, {}, 0.0, {} } },
			CommandTier::Navigate, [root](const Json& arguments)
			{
				const std::string ref = arguments["ref"].get<std::string>();
				const std::string path = arguments["path"].get<std::string>();
				if (const std::string problem = RefProblem(ref) + PathProblem(root, path); !problem.empty())
					return CommandResult::Failed(problem);
				// The persistent `git cat-file --batch` reads the blob (no process per file); anything else (a folder, a missing
				// path, git trouble) goes through `git show` so its words explain what is wrong.
				const std::shared_ptr<GitService> service = GitServiceFor(root);
				ProcessResult shown;
				const GitObject object = service->ReadObject(ref + ":" + path);
				if (object.found && object.type == "blob")
				{
					shown.exitCode = 0;
					shown.output = object.content;
				}
				else
				{
					GitRequest request;
					request.args = { "-c", "core.pager=", "show", ref + ":" + path };   // whole file, cut below
					shown = service->Execute(std::move(request), GitPriority::Interactive);
				}
				if (!shown.Succeeded())
				{
					// git's own words ("fatal: path ... exists on disk, but not in 'main'") said plainly.
					if (shown.errors.find("exists on disk, but not in") != std::string::npos || shown.errors.find("does not exist in") != std::string::npos)
						return CommandResult::Failed(path + " is not on " + ref + " (it may be new on another branch, or only on disk).");
					if (shown.errors.find("invalid object name") != std::string::npos || shown.errors.find("unknown revision") != std::string::npos)
						return CommandResult::Failed("No branch or commit called " + ref + ". Fetch first, or use origin/" + ref + ".");
					return CommandResult::Failed(shown.errors.empty() ? "git show failed" : ValidUtf8(shown.errors.substr(0, 400)));
				}
				const int start = arguments["start_line"].get<int>();
				const int end = arguments["end_line"].get<int>() > 0 ? arguments["end_line"].get<int>() : start + 199;
				std::istringstream lines(shown.output);
				std::string text;
				int number = 0;
				for (std::string line; std::getline(lines, line);)
					if (++number >= start && number <= end)
						text += std::to_string(number) + ": " + line + "\n";
				CommandResult result;
				result.text = text.empty() ? "No lines there" : ValidUtf8(LimitText(text, kMaxOutput));
				return result;
			} });

		registry.Add({ "git", "git_status", "Show the branch and the files with uncommitted changes.", {},
			CommandTier::Navigate, [root](const Json&)
			{
				const GitWorkspace workspace(root);
				if (!workspace.IsRepository())
				{
					const std::string problem = workspace.Problem();   // git itself missing reads differently from "not a repository"
					return CommandResult::Failed(problem.empty() ? "The repository is not a git working tree" : problem);
				}
				CommandResult result;
				std::vector<std::string> uncommitted = workspace.Uncommitted();
				for (std::string& file : uncommitted)
					file = ValidUtf8(file);
				const std::string branch = ValidUtf8(workspace.CurrentBranch());
				result.data = { { "branch", branch }, { "uncommitted", uncommitted } };
				result.text = "On " + branch + ", " + std::to_string(uncommitted.size()) + " uncommitted files";
				for (const std::string& file : uncommitted)
					result.text += "\n  " + file;
				return result;
			} });

		registry.Add({ "git", "list_branches", "List the branches, local and from the server, newest first, with when each last changed.",
			{ TextParameter("match", "Only branches whose name holds this text", false) },
			CommandTier::Navigate, [root](const Json& arguments)
			{
				CommandResult result = ReadGit(root, { "for-each-ref", "--sort=-committerdate", "--format=%(refname:short)\t%(committerdate:relative)",
					"refs/heads", "refs/remotes" }, "No branches");
				if (!result.error.empty())
					return result;
				const std::string match = arguments["match"].get<std::string>();
				std::string text;
				Json names = Json::array();
				std::size_t start = 0;
				while (start < result.text.size())
				{
					std::size_t end = result.text.find('\n', start);
					if (end == std::string::npos)
						end = result.text.size();
					const std::string line = result.text.substr(start, end - start);
					start = end + 1;
					const std::string name = line.substr(0, line.find('\t'));
					const bool symbolic = name.size() >= 5 && name.compare(name.size() - 5, 5, "/HEAD") == 0;   // origin/HEAD points at another
					if (name.empty() || symbolic || (!match.empty() && name.find(match) == std::string::npos))
						continue;
					names.push_back(name);
					text += name + (line.find('\t') != std::string::npos ? "  (" + line.substr(line.find('\t') + 1) + ")" : "") + "\n";
				}
				result.text = text.empty() ? "No branches" + (match.empty() ? std::string() : " with " + match) : text;
				result.data = { { "branches", names } };
				return result;
			} });

		// Not Navigate: it reaches the network and --prune deletes remote-tracking branches. A host must not offer it as read-only, and an
		// agent that may only read does not get it; the working copy is still not touched.
		registry.Add({ "git", "fetch", "Bring the server's branches up to date (git fetch --prune: it uses the network and removes remote-tracking branches the server no longer has); the working copy is not touched.", {},
			CommandTier::Change, [root](const Json&)
			{
				const ProcessResult run = RunGitNow(root, { "fetch", "--all", "--prune", "--quiet" });
				if (!run.Succeeded())
					return CommandResult::Failed(run.errors.empty() ? "git fetch failed" : run.errors.substr(0, 400));
				CommandResult result;
				result.text = "Fetched: the server's branches are up to date.";
				return result;
			} });

		registry.Add({ "git", "create_branch", "Make a local branch at a branch or commit, without switching to it (to review a pull request on its own branch).",
			{ TextParameter("name", "The new branch, e.g. review/feature-timing", true), TextParameter("from", "The branch or commit it starts at", true) },
			CommandTier::Change, [root](const Json& arguments)
			{
				const std::string name = arguments["name"].get<std::string>();
				const std::string from = arguments["from"].get<std::string>();
				if (const std::string problem = RefProblem(from); !problem.empty())
					return CommandResult::Failed(problem);
				const ProcessResult valid = RunGitNow(root, { "check-ref-format", "--branch", name });
				if (!IsSafeRef(name) || !valid.Succeeded())
					return CommandResult::Failed("Not a valid branch name: " + name);
				const ProcessResult exists = RunGitNow(root, { "rev-parse", "--verify", "--quiet", "refs/heads/" + name });
				if (exists.Succeeded())
					return CommandResult::Failed("A branch called " + name + " is there already");
				const ProcessResult run = RunGitNow(root, { "branch", "--no-track", name, from });
				if (!run.Succeeded())
					return CommandResult::Failed(run.errors.empty() ? "git branch failed" : run.errors.substr(0, 400));
				CommandResult result;
				result.text = "Made the branch " + name + " at " + from + "; nothing was switched.";
				result.data = { { "branch", name }, { "from", from } };
				return result;
			} });

		registry.Add({ "git", "apply_diff", "Apply an approved unified diff as one commit on a generated llmgen/ branch.",
			{ { "diff", ParameterKind::Text, "A summary line, then the unified diff (--- a/path, +++ b/path, @@ hunks)", true, {}, {}, {}, {} } },
			CommandTier::Approve, [root, applyMode, wording](const Json& arguments)
			{
				GitWorkspace workspace(root);
				const bool inWorkingTree = applyMode && applyMode() == "working_tree";
				const AppliedChange change = inWorkingTree ? workspace.ApplyToWorkingTree(arguments["diff"].get<std::string>(), wording)
														   : workspace.Apply(arguments["diff"].get<std::string>(), wording);
				if (!change.error.empty())
					return CommandResult::Failed(change.error);
				CommandResult result;
				result.data = { { "commit", change.commit }, { "branch", change.branch }, { "message", change.message }, { "files", change.files },
					{ "mode", inWorkingTree ? "working_tree" : "commit" } };
				result.text = inWorkingTree
					? "Applied to " + std::to_string(change.files.size()) + (change.files.size() == 1 ? " file" : " files") + " on " + change.branch +
						", not committed: review it in Visual Studio's Git Changes and commit or undo it there. Suggested message: " + change.message
					: "Committed " + change.commit + " on " + change.branch + ": " + change.message;
				return result;
			} });
	}
}
