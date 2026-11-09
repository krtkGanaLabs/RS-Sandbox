#include "RedSquirrelGitCommands.h"

#include "RedSquirrelGitWorkspace.h"

#include <sstream>

#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelTools.h"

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
			const ProcessResult run = RunProcess("git", arguments, root);
			if (!run.Succeeded() && !(run.exitCode == 1 && run.errors.empty()))   // grep finds nothing: exit 1, no error
				return CommandResult::Failed(run.errors.empty() ? "git failed" : run.errors.substr(0, 400));
			CommandResult result;
			result.text = run.output.empty() ? nothing : LimitText(run.output, kMaxOutput);
			return result;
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
				std::vector<std::string> command = { "diff", "--no-color", "-M", arguments["stat"].get<bool>() ? "--stat=200" : "--unified=3",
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
				const ProcessResult shown = RunProcess("git", { "-c", "core.pager=", "show", ref + ":" + path }, root);   // whole file, cut below
				if (!shown.Succeeded())
				{
					// git's own words ("fatal: path ... exists on disk, but not in 'main'") said plainly.
					if (shown.errors.find("exists on disk, but not in") != std::string::npos || shown.errors.find("does not exist in") != std::string::npos)
						return CommandResult::Failed(path + " is not on " + ref + " (it may be new on another branch, or only on disk).");
					if (shown.errors.find("invalid object name") != std::string::npos || shown.errors.find("unknown revision") != std::string::npos)
						return CommandResult::Failed("No branch or commit called " + ref + ". Fetch first, or use origin/" + ref + ".");
					return CommandResult::Failed(shown.errors.empty() ? "git show failed" : shown.errors.substr(0, 400));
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
				result.text = text.empty() ? "No lines there" : LimitText(text, kMaxOutput);
				return result;
			} });

		registry.Add({ "git", "git_status", "Show the branch and the files with uncommitted changes.", {},
			CommandTier::Navigate, [root](const Json&)
			{
				const GitWorkspace workspace(root);
				if (!workspace.IsRepository())
					return CommandResult::Failed("The repository is not a git working tree");
				CommandResult result;
				const std::vector<std::string> uncommitted = workspace.Uncommitted();
				result.data = { { "branch", workspace.CurrentBranch() }, { "uncommitted", uncommitted } };
				result.text = "On " + workspace.CurrentBranch() + ", " + std::to_string(uncommitted.size()) + " uncommitted files";
				for (const std::string& file : uncommitted)
					result.text += "\n  " + file;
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
