#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// Commands over the repository's git (area "git"): git_status reads; apply_diff writes an
	// approved diff as one commit on a generated branch, so it is an Approve command that only a
	// person, or a flow after a person's approval, may run.
	void AddGitCommands(CommandRegistry& registry, const std::filesystem::path& root);
}
