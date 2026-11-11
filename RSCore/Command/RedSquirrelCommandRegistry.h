#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelActivityLog.h"
#include "RedSquirrelCommand.h"
#include "RedSquirrelTools.h"

namespace redsquirrel
{
	// Who runs a command, for the policy and the activity log.
	struct CommandCaller
	{
		std::string client = "ui";       // "ui", "cli", "mcp:<name>", "agent:<node>"
		CommandTier maxTier = CommandTier::Navigate;
		std::string conversationId;
		std::string runId;
	};

	// The repository the commands work on, for the log.
	struct CommandScope
	{
		std::string repositoryId;
		std::filesystem::path root;
	};

	// Every command by name, behind one policy: arguments are checked against the command's
	// parameters, a caller may only use tiers up to its own, and every run is written to the
	// activity log. Filled once at start, then only read, so all callers may share it.
	class CommandRegistry
	{
	public:
		CommandRegistry(CommandScope scope, std::shared_ptr<ActivityLog> log);

		void Add(Command command);   // a name that is taken already replaces the old command
		const Command* Find(const std::string& name) const;
		std::vector<const Command*> List(const std::string& area = {}) const;   // by area, then name

		CommandResult Run(const std::string& name, const Json& arguments, const CommandCaller& caller) const;

	private:
		CommandScope scope;
		std::shared_ptr<ActivityLog> log;
		std::map<std::string, Command> commands;
	};

	// Who is running the command that is running on this thread (a handler has no caller argument); null outside a run.
	const CommandCaller* CurrentCaller();

	// The default ceiling per client: a person in the UI may approve; a script or an AI may at most
	// change RedSquirrel state, and never approves its own work.
	CommandTier DefaultMaxTier(const std::string& client);

	// The named commands as tools for an agent node, each run through the registry as that caller.
	void AddCommandTools(ToolRegistry& tools, const CommandRegistry& commands, const std::vector<std::string>& names, CommandCaller caller);
}
