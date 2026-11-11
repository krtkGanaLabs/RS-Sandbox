#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// Every flow is also a command, for rs, rs mcp and the agents: list_flows names them, run_flow runs one with a
	// question. Command steps run here, through this registry; a model step does not: its instructions come back with
	// what the steps before it gathered, so the agent that called (Claude Code, Copilot) does that step itself.
	// teamFolder and personalFolder are where the flows are kept, as in the flow editor.
	//
	// flow_draft (Change tier) turns words into a flow draft. With `askModel` (a model is connected) it asks the model with
	// the palette of every step and returns what the model answered; without one it hands the palette and the rules to the
	// caller, an outside agent, which writes the XML and calls flow_draft again with xml=. Either way the flow is saved
	// as the person's own draft, never shared and never approved, and the problems found come back with it.
	// askModel(system, prompt, error) returns the model's text; empty with error when it failed.
	class FlowRunStore;   // run_flow saves its checkpoints there when given
	using FlowDraftModel = std::function<std::string(const std::string& system, const std::string& prompt, std::string& error)>;
	void AddFlowCommands(CommandRegistry& registry, std::filesystem::path teamFolder, std::filesystem::path personalFolder, FlowDraftModel askModel = {}, FlowRunStore* runStore = nullptr);
}
