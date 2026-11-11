#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// static_checks (area "review"): the Tests place's static checks as a command, so a flow, rs and an agent can run them
	// on a scope (the repository, folders, files) and compare with a branch's baseline. No model, no build.
	// `reportsFolder` holds the baselines (<reports>/baseline/<branch>.json), as the Tests place keeps them.
	void AddStaticCommands(CommandRegistry& registry, std::filesystem::path root, std::filesystem::path reportsFolder);

	// The check ids for a list of check ids and group names: risky, concurrency, size, headers, hygiene (the catalogue's
	// categories) and rules (the team's own pattern and naming rules); "perf" (or perf_rules) is size and concurrency, "naming" the rules. Unknown names go to
	// `unknown`. Empty names: the checks up to `level`.
	std::vector<std::string> StaticChecksFor(const std::vector<std::string>& names, int level, std::vector<std::string>& unknown);
}
