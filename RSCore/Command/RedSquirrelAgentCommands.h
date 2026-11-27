#pragma once

#include <filesystem>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelPrContextCommands.h"

namespace redsquirrel
{
	// The data behind Copy to agent: the index, the files of the working tree, git, the rules and, for Update branch, the
	// conflicts. Used by the agent_context command; a test may build its own sources instead.
	AgentSources MakeAgentSources(const PrContextSources& sources, const std::filesystem::path& userDataFolder, const CommandRegistry* registry);

	// The most characters of the report argument that agent_context parses for this caller: the UI (and a call without a caller) 64 MB,
	// any other client 16 MB. The check runs before the parse, on the caller's thread.
	std::size_t AgentMostReportCharacters(const CommandCaller* caller);

	// agent_context (area "view", Navigate): the context to paste into an external agent, as Markdown. Arguments: kind
	// (symbol, selection, finding, tests_report, conflict, pr), depth (small, large), key (symbol:Name, file:path, or the
	// branch of a pr), path with first_line and last_line (selection), check, path, line and message (finding; report
	// adds the similar ones), report (a static report JSON) with new_findings (tests_report), path (conflict; empty: every
	// file), budget (tokens, 0 for the depth's own). The text is the Markdown; the data has tokens, budget, notIncluded
	// and the origin. The UI's agent.copy action and MCP use it.
	void AddAgentCommands(CommandRegistry& registry, const PrContextSources& sources, const std::filesystem::path& userDataFolder);
}
