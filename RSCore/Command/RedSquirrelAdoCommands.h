#pragma once

#include <filesystem>
#include <string>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct AdoSources
	{
		Database& database;
		std::string repositoryId;
		std::filesystem::path root;
	};

	// Azure DevOps as the last sync left it (area "ado", all Navigate): no command reaches the network, so
	// agents, `rs` and MCP hosts read the same copy as the app, also offline. Only the app syncs.
	//   ado_status   when the copy was made, by whom, and why the last pass stopped
	//   ado_pr       a pull request (by id, else the one from a branch, else the checked-out one): checklist, stories, threads
	//   ado_item     one work item: description, acceptance criteria, its pull requests
	//   ado_board    the team's board, column by column; mine=true keeps the signed-in person's stories
	void AddAdoCommands(CommandRegistry& registry, const AdoSources& sources);
	const std::vector<std::string>& AdoCommandNames();
}
