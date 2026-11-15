#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// "Send to" beside Copy to agent: the packet that Copy to agent built, sent to an executor (Local, API that is off and says
	// why, MCP that waits for a client on loopback) and the job's findings and journal. Nothing leaves the PC: no network, no
	// push, nothing written to Azure DevOps. Plan: docs/plans/agentpacket.md.

	// What the last Copy to agent put on the clipboard, as the context command answered it.
	struct AgentSendCopy
	{
		std::string markdown;      // the clipboard text, with its "Content id:" line
		std::string title;
		std::string kind;          // pr, symbol, ...
		std::string depth;         // small, large
		int tokens = 0;
		std::vector<std::string> notIncluded;
		AgentOrigin origin;
		std::string notes;
	};

	void AgentSendNoteCopy(const AgentSendCopy& copy);
	bool AgentSendHasCopy();
	// The "Send to" chip and its panel (Packet v1, one row per executor, Send, the job's Findings and Journal).
	void AgentSendChip(const RedSquirrelTheme& theme);
	// do "agent.stub_executor": a scripted executor in the Local slot. Deterministic, no model, no files written.
	void AgentSendUseStubExecutor();
	// agent_copy_content_id, agent_packet_*, agent_exec_*, agent_job_*, agent_network, agent_pushed, agent_ado for ui_state.
	Json AgentSendStateJson();
}
