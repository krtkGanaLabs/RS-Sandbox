#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelMcpClient.h"

namespace redsquirrel
{
	// How much each tool of another MCP server may do, from .redsquirrel/mcp-servers.json:
	//   "always":   Navigate, for everyone (Stop, Abort: stopping must never wait for a question)
	//   "navigate": Navigate (reads), "change": Change, "approve": Approve (a person only)
	// Patterns use '*' as a wildcard; a tool that matches nothing is Approve, so it is denied by
	// default to models and AI hosts. "always" wins, then the order above.
	struct RemoteToolPolicy
	{
		std::vector<std::string> always;
		std::vector<std::string> navigate;
		std::vector<std::string> change;
		std::vector<std::string> approve;

		CommandTier TierOf(const std::string& tool) const;
	};

	// A tool that passes any command line on ("rawCommand" in mcp-servers.json), such as the Netherlands
	// server's apace_do. Its tool name says nothing about what it does, so besides the tool itself (under
	// its policy tier, Approve unless listed) RedSquirrel adds <key>_<tool>_read at Navigate: the same tool,
	// refusing every command the verb table does not class as "read". That is the one agents can use.
	struct RawCommandTool
	{
		std::string tool;                   // empty: the server has none
		std::string argument;               // the parameter holding the command (a text or a list of texts)
		std::filesystem::path verbTable;    // rsguard-verbs.json, relative to the repository
	};

	struct RemoteServer
	{
		std::string key;   // the commands are named <key>_<tool>
		std::string command;
		std::vector<std::string> arguments;
		std::filesystem::path folder;
		RemoteToolPolicy policy;
		RawCommandTool raw;
	};

	// The servers in the repository's .redsquirrel/mcp-servers.json; a reason when the file is wrong.
	std::vector<RemoteServer> ReadRemoteServers(const std::filesystem::path& root, std::string& error);

	// A reason when arguments may not be passed on: a line break or NUL in any text, so no value can
	// smuggle in a second command.
	std::string RemoteArgumentProblem(const Json& arguments);

	// Starts each server and adds its tools as commands, area "remote", with the policy's tiers and
	// argument checks. Returns the running clients (keep them while the commands are used) and
	// fills problems with what could not be started or added.
	std::vector<std::shared_ptr<McpClient>> AddRemoteServerCommands(CommandRegistry& registry, const std::vector<RemoteServer>& servers,
		std::vector<std::string>& problems);

	bool MatchesPattern(const std::string& pattern, const std::string& text);
}
