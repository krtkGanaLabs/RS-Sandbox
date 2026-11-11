#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelCommand.h"

namespace redsquirrel
{
	// rs [--repo <folder> | -C <folder>] [--data <folder>] [--json] [--no-index] <command> [value ...] [name=value ...]
	struct CliOptions
	{
		std::filesystem::path repository;   // default: the current folder
		std::filesystem::path dataFolder;   // default: the per-user data folder
		bool json = false;                  // print the whole result as JSON, for scripts
		bool refreshIndex = true;           // update the index before the command (quick when nothing changed)
		std::string command;                // "help", "index", "mcp" or a command name
		std::vector<std::string> values;    // what follows the command
		std::string error;                  // empty when the line could be read
	};

	CliOptions ParseCommandLine(const std::vector<std::string>& arguments);

	// The values of the command line as the command's arguments: plain values fill the required
	// parameters in order, name=value sets any parameter, and each is converted to its kind.
	std::string CliArguments(const Command& command, const std::vector<std::string>& values, Json& arguments);

	// "callers <symbol>" and one line per parameter.
	std::string CommandUsage(const Command& command);
}
