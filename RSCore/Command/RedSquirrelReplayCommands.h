#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// The branch replay as commands (area "git"), one per step, so the Replay branch flows and the command line run the same
	// steps as the Update branch page. They share the replay's state through the repository's git folder.
	// Reading steps are Navigate; the fetch is Change; every step that writes a branch or a file is Approve (a person, or a
	// flow after a person's approval). Nothing pushes: replay_push_command only shows the command.
	// userDataFolder holds UserData/replay.json (the person's setup); the team's is <root>/.redsquirrel/replay.json.
	void AddReplayCommands(CommandRegistry& registry, const std::filesystem::path& root, const std::filesystem::path& userDataFolder);
	// The commands that write, for the Tool steps a flow may run after an approval.
	const std::vector<std::string>& ReplayWriteCommandNames();
}
