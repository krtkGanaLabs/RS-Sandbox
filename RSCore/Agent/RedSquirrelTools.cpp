#include "RedSquirrelTools.h"

#include <exception>

namespace redsquirrel
{
	void ToolRegistry::Add(ToolDefinition tool)
	{
		const std::string name = tool.schema.name;
		tools[name] = std::move(tool);
	}

	const ToolDefinition* ToolRegistry::Find(const std::string& name) const
	{
		const auto found = tools.find(name);
		return found != tools.end() ? &found->second : nullptr;
	}

	std::vector<std::string> ToolRegistry::Names() const
	{
		std::vector<std::string> names;
		for (const auto& [name, tool] : tools)
			names.push_back(name);
		return names;
	}

	std::vector<ToolSchema> ToolRegistry::Schemas(const std::vector<std::string>& names) const
	{
		std::vector<ToolSchema> schemas;
		for (const std::string& name : names)
			if (const ToolDefinition* tool = Find(name))
				schemas.push_back(tool->schema);
		return schemas;
	}

	ToolResult ToolRegistry::Run(const std::string& name, const Json& arguments) const
	{
		const ToolDefinition* tool = Find(name);
		if (tool == nullptr || !tool->run)
			return { "There is no tool called " + name, true };
		if (!arguments.is_object())
			return { "The arguments for " + name + " must be a JSON object", true };
		try
		{
			return tool->run(arguments);
		}
		catch (const std::exception& problem)
		{
			return { name + " failed: " + problem.what(), true };
		}
	}

	std::string LimitText(std::string text, std::size_t maxCharacters)
	{
		if (text.size() <= maxCharacters)
			return text;
		const std::size_t cut = text.rfind('\n', maxCharacters);
		const std::size_t keep = cut == std::string::npos || cut < maxCharacters / 2 ? maxCharacters : cut;
		const std::size_t leftOut = text.size() - keep;
		text.resize(keep);
		return (text + "\n... (" + std::to_string(leftOut) + " more characters left out; ask for less)");
	}
}
