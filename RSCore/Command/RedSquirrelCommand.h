#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	// How much a command may change. The policy decides per caller which tiers it may use.
	enum class CommandTier
	{
		Navigate,   // reads and shows; changes nothing
		Change,     // changes RedSquirrel state (settings, pins); logged and undoable
		Approve,    // decides on a plan, a change or the machine; a person only
	};
	const char* CommandTierName(CommandTier tier);

	enum class ParameterKind { Text, Integer, Number, Toggle, Choice, List };

	// One argument of a command. The registry checks arguments against this before the handler
	// runs, so no handler parses its own input.
	struct CommandParameter
	{
		std::string name;
		ParameterKind kind = ParameterKind::Text;
		std::string description;
		bool required = true;
		Json defaultValue;                  // filled in when an optional argument is left out
		std::vector<std::string> choices;   // for Choice
		std::optional<double> minimum;      // for Integer and Number
		std::optional<double> maximum;
	};

	// What a command gives back: text for people and models, data for scripts, an error when it failed.
	struct CommandResult
	{
		std::string text;
		Json data;
		std::string error;   // empty on success

		static CommandResult Failed(std::string reason)
		{
			CommandResult result;
			result.error = std::move(reason);
			return result;
		}
	};

	// One action of RedSquirrel, the same for a button, the chat, the command line and MCP. The
	// handler only calls existing services; the logic lives there.
	struct Command
	{
		std::string area;      // "code", "view", "settings", ... for grouping and help
		std::string name;      // unique over all areas, a valid tool name: "callers"
		std::string summary;   // one line, starts with a verb
		std::vector<CommandParameter> parameters;
		CommandTier tier = CommandTier::Navigate;
		std::function<CommandResult(const Json& arguments)> run;
	};

	// The JSON schema of a command's parameters, for models and MCP clients.
	Json ParameterSchema(const std::vector<CommandParameter>& parameters);

	// The arguments checked and completed with defaults; a reason when they do not fit.
	std::string CheckArguments(const Command& command, const Json& arguments, Json& checked);
}
