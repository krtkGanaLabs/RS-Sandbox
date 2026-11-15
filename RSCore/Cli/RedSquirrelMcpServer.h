#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>

#include "RedSquirrelAgentTools.h"
#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// RedSquirrel's commands as an MCP server over stdio (JSON-RPC, one message per line), for
	// Claude Code, Copilot and other MCP hosts. It offers only commands up to the host's tier, so
	// a host can read and propose but never approve. Nothing but replies goes to the output.
	// What one host session may do before a person steps in. A host that loops (or was told to by something it read)
	// stops here instead of changing the repository a hundred times.
	struct McpLimits
	{
		int changeCallsPerSession = 25;      // Change-tier calls (remember, create_branch, flow_save, ...)
		int callsPerMinute = 120;            // all calls
		std::size_t resultCharacters = 60000;   // a longer result is cut, with a note
		std::size_t messageBytes = 1 << 20;     // a longer message line is refused
	};

	class McpServer
	{
	public:
		// refresh brings the index up to date; it runs before a call when the last one is older than refreshEvery.
		McpServer(const CommandRegistry& commands, std::function<void()> refresh = nullptr,
			std::chrono::seconds refreshEvery = std::chrono::seconds(5), McpLimits limits = {});

		// Inside a job (Phase 3 step 3): the agent tools of that job's session are offered beside the commands, by class (read tools; change tools
		// for a Task job; approve tools only as a request that becomes a Confirm card in the app: this server never approves). A call goes through the
		// session, so it meets the same sandbox and is journaled like any other; it also counts against these McpLimits. Without a session, nothing changes.
		void SetAgentTools(std::shared_ptr<AgentToolSession> session, bool taskJob);

		// The reply to one message; nothing for a notification.
		std::optional<Json> Handle(const Json& message);
		// Reads messages until the input ends.
		void Serve(std::istream& input, std::ostream& output);

	private:
		Json Initialize(const Json& params);
		Json ListTools() const;
		Json CallTool(const Json& params);

		const CommandRegistry& commands;
		std::function<void()> refresh;
		std::chrono::seconds refreshEvery;
		std::chrono::steady_clock::time_point lastRefresh{};
		McpLimits limits;
		std::shared_ptr<AgentToolSession> agentTools;
		bool agentTask = false;
		int changeCalls = 0;
		std::deque<std::chrono::steady_clock::time_point> recentCalls;   // the last minute's calls
		CommandCaller caller{ "mcp", CommandTier::Change, {}, {} };
	};
}
