#pragma once

#include <filesystem>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// Every flow is also a command, for rs, rs mcp and the agents: list_flows names them, run_flow runs one with a
	// question. Command steps run here, through this registry; a model step does not: its instructions come back with
	// what the steps before it gathered, so the agent that called (Claude Code, Copilot) does that step itself.
	// teamFolder and personalFolder are where the flows are kept, as in the flow editor.
	void AddFlowCommands(CommandRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder);
}
