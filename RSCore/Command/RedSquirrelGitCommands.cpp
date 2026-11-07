#include "RedSquirrelGitCommands.h"

#include "RedSquirrelGitWorkspace.h"

namespace redsquirrel
{
	void AddGitCommands(CommandRegistry& registry, const std::filesystem::path& root)
	{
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
			CommandTier::Approve, [root](const Json& arguments)
			{
				GitWorkspace workspace(root);
				const AppliedChange change = workspace.Apply(arguments["diff"].get<std::string>());
				if (!change.error.empty())
					return CommandResult::Failed(change.error);
				CommandResult result;
				result.data = { { "commit", change.commit }, { "branch", change.branch }, { "message", change.message }, { "files", change.files } };
				result.text = "Committed " + change.commit + " on " + change.branch + ": " + change.message;
				return result;
			} });
	}
}
