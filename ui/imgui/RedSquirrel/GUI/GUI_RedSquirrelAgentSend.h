#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class JobHandle;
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

	// What the packet job made from a copy: the packet and the id of the clipboard text. Built off the UI thread, adopted on it.
	struct AgentSendPrepared
	{
		AgentSendCopy copy;
		AgentPacket packet;
		bool hasPacket = false;
		std::string copyId;
	};
	// The heavy part (split, redact, hash): pure and thread-safe, run it on a TaskHub lane, never in a frame.
	AgentSendPrepared AgentSendPrepare(const AgentSendCopy& copy);
	// Cheap: takes the result of AgentSendPrepare as the copy "Send to" works from. UI thread.
	void AgentSendAdopt(AgentSendPrepared&& prepared);
	void AgentSendNoteCopy(const AgentSendCopy& copy);   // Prepare and Adopt in one go (tests; not for a frame)
	bool AgentSendHasCopy();
	// The "Send to" chip and its panel (Packet v1, one row per executor, Send, the job's Findings and Journal).
	void AgentSendChip(const RedSquirrelTheme& theme);
	// A Task job started elsewhere (the agent branch) shows in the Send to job view: its steps, commits and journal come from the same events.
	void AgentSendShowJob(const JobHandle& job, const AgentPacket& packet);
	// do "agent.stub_executor": a scripted executor in the Local slot. Deterministic, no model, no files written.
	void AgentSendUseStubExecutor();
	// agent_copy_content_id, agent_packet_*, agent_exec_*, agent_job_*, agent_network, agent_pushed, agent_ado for ui_state.
	Json AgentSendStateJson();
}
