#include "RedSquirrelVerbTable.h"

#include <fstream>
#include <sstream>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelRemoteTools.h"

namespace redsquirrel
{
	namespace
	{
		std::vector<std::string> Words(std::string_view line)
		{
			std::vector<std::string> words;
			std::size_t at = 0;
			while (at < line.size())
			{
				while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
					++at;
				std::size_t end = at;
				while (end < line.size() && line[end] != ' ' && line[end] != '\t')
					++end;
				if (end > at)
					words.emplace_back(line.substr(at, end - at));
				at = end;
			}
			return words;
		}

		std::map<std::string, std::string> Classes(const Json& object)
		{
			std::map<std::string, std::string> classes;
			if (!object.is_object())
				return classes;
			for (const auto& [name, value] : object.items())
			{
				if (value.is_string())
					classes[name] = value.get<std::string>();
				else if (value.is_object() && value.value("class", Json()).is_string())
					classes[name] = value["class"].get<std::string>();   // RS Guard's export
			}
			return classes;
		}
	}

	std::string VerbTable::ClassOf(std::string_view line) const
	{
		const std::vector<std::string> words = Words(line);
		if (words.empty())
			return "refuse";
		const std::string& verb = words.front();
		if (verb == axisVerb)
		{
			// axes.cmd <axis> <command> [parameters]: the command decides, not the verb.
			const auto found = words.size() >= 3 ? axisCommands.find(words[2]) : axisCommands.end();
			return (found != axisCommands.end() ? found->second : std::string("refuse"));
		}
		if (words.size() > 1)
		{
			if (const auto rules = byArgument.find(verb); rules != byArgument.end())
			{
				if (const auto exact = rules->second.find(words[1]); exact != rules->second.end())
					return exact->second;
				if (const auto any = rules->second.find("*"); any != rules->second.end())
					return any->second;
			}
			if (const auto found = withArgument.find(verb); found != withArgument.end())
				return found->second;
		}
		if (const auto found = verbs.find(verb); found != verbs.end())
			return found->second;
		for (const auto& [pattern, verbClass] : verbs)
			if (pattern.find('*') != std::string::npos && MatchesPattern(pattern, verb))
				return verbClass;
		return "refuse";
	}

	bool VerbTable::IsReadOnly(std::string_view line) const
	{
		if (ClassOf(line) != "read")
			return false;
		const std::vector<std::string> words = Words(line);
		return (readOnly.empty() || (!words.empty() && readOnly.count(words.front()) != 0));
	}

	VerbTable ReadVerbTable(const std::filesystem::path& file, std::string& error)
	{
		VerbTable table;
		std::ifstream stream(file, std::ios::binary);
		if (!stream)
		{
			error = "No verb table at " + file.string();
			return table;
		}
		std::ostringstream text;
		text << stream.rdbuf();
		const Json json = Json::parse(text.str(), nullptr, false, true);
		if (!json.is_object() || !json.value("verbs", Json()).is_object())
		{
			error = "The verb table needs a \"verbs\" object";
			return table;
		}
		table.verbs = Classes(json["verbs"]);
		table.withArgument = Classes(json.value("withArgument", Json::object()));
		table.axisCommands = Classes(json.value("axisCommands", Json::object()));
		table.axisVerb = json.value("axisVerb", table.axisVerb);
		for (const auto& [name, value] : json["verbs"].items())
			if (value.is_object() && value.value("args", Json()).is_object())
				table.byArgument[name] = Classes(value["args"]);
		if (json.value("readOnly", Json()).is_array())
			for (const Json& verb : json["readOnly"])
				if (verb.is_string())
					table.readOnly.insert(verb.get<std::string>());
		return table;
	}
}
