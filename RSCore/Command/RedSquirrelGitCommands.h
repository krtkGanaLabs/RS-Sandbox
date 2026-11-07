#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// Commands over the repository's git (area "git"): git_status reads; apply_diff writes an
	// approved diff as one commit on a generated branch, so it is an Approve command that only a
	// person, or a flow after a person's approval, may run.
	// applyMode answers "commit" (one commit on a generated llmgen/ branch, the default) or
	// "working_tree" (left uncommitted on the current branch for the person's own diff tools).
	void AddGitCommands(CommandRegistry& registry, const std::filesystem::path& root, std::function<std::string()> applyMode = nullptr);
}
