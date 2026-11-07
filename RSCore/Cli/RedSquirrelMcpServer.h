#pragma once

#include <chrono>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// RedSquirrel's commands as an MCP server over stdio (JSON-RPC, one message per line), for
	// Claude Code, Copilot and other MCP hosts. It offers only commands up to the host's tier, so
	// a host can read and propose but never approve. Nothing but replies goes to the output.
	class McpServer
	{
	public:
		// refresh brings the index up to date; it runs before a call when the last one is older than refreshEvery.
		McpServer(const CommandRegistry& commands, std::function<void()> refresh = nullptr,
			std::chrono::seconds refreshEvery = std::chrono::seconds(5));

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
		CommandCaller caller{ "mcp", CommandTier::Change, {}, {} };
	};
}
