#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	struct ToolResult
	{
		std::string content;   // what the model reads; short, plain text
		bool isError = false;
	};

	// One thing a model may do: its description for the model and the C++ that does it. Runs on
	// the agent's thread, so it only reads (the index, files) or works on its own data.
	struct ToolDefinition
	{
		ToolSchema schema;
		std::function<ToolResult(const Json& arguments)> run;
		bool changesFiles = false;   // shown in the flow editor; such tools sit behind an approval
	};

	// Tools by name. Filled once at start, then only read, so several runs can share it.
	class ToolRegistry
	{
	public:
		void Add(ToolDefinition tool);
		const ToolDefinition* Find(const std::string& name) const;
		std::vector<std::string> Names() const;
		// The schemas of the named tools, in that order; unknown names are left out.
		std::vector<ToolSchema> Schemas(const std::vector<std::string>& names) const;
		// Runs a tool; an unknown tool, bad arguments or an exception come back as an error result.
		ToolResult Run(const std::string& name, const Json& arguments) const;

	private:
		std::map<std::string, ToolDefinition> tools;
	};

	// Cuts a tool result to a size the model can afford, saying how much was left out.
	std::string LimitText(std::string text, std::size_t maxCharacters);
}
