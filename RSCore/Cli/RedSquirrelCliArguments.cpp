#include "RedSquirrelCliArguments.h"

#include <iterator>
#include <cctype>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <charconv>
#include <cstdlib>

#include "RedSquirrelPaths.h"

namespace redsquirrel
{
	namespace
	{
		// Text into the parameter's kind; numbers must be whole numbers, nothing after them.
		std::string Convert(const CommandParameter& parameter, const std::string& text, Json& value)
		{
			const std::string name = "'" + parameter.name + "'";
			switch (parameter.kind)
			{
			case ParameterKind::Integer:
			{
				int number = 0;
				const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
				if (error != std::errc() || end != text.data() + text.size())
					return (name + " must be a whole number, not '" + text + "'");
				value = number;
				return "";
			}
			case ParameterKind::Number:
			{
				// from_chars for doubles is not in every standard library yet; strtod with a full-match check.
				char* end = nullptr;
				const double number = std::strtod(text.c_str(), &end);
				if (text.empty() || end != text.c_str() + text.size())
					return (name + " must be a number, not '" + text + "'");
				value = number;
				return "";
			}
			case ParameterKind::Toggle:
				if (text != "true" && text != "false")
					return (name + " must be true or false");
				value = text == "true";
				return "";
			case ParameterKind::List:
			{
				value = Json::array();
				std::size_t start = 0;
				while (start <= text.size())
				{
					const std::size_t comma = text.find(',', start);
					const std::string item = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
					if (!item.empty())
						value.push_back(item);
					if (comma == std::string::npos)
						break;
					start = comma + 1;
				}
				return "";
			}
			default:
				value = text;
				return "";
			}
		}

		const char* KindName(ParameterKind kind)
		{
			switch (kind)
			{
			case ParameterKind::Integer: return "whole number";
			case ParameterKind::Number: return "number";
			case ParameterKind::Toggle: return "true|false";
			case ParameterKind::Choice: return "choice";
			case ParameterKind::List: return "a,b,c";
			default: return "text";
			}
		}
	}

	CliOptions ParseCommandLine(const std::vector<std::string>& arguments)
	{
		CliOptions options;
		options.repository = std::filesystem::current_path();
		for (std::size_t index = 0; index < arguments.size(); ++index)
		{
			const std::string& argument = arguments[index];
			if (!options.command.empty())
				options.values.push_back(argument == "--help" || argument == "-h" ? std::string("help") : argument);
			else if (argument == "--help" || argument == "-h" || argument == "/?")
				options.command = "help";
			else if (argument == "--version")
				options.command = "version";
			else if (argument == "--json")
				options.json = true;
			else if (argument == "--no-index")
				options.refreshIndex = false;
			else if ((argument == "--repo" || argument == "-C" || argument == "--data") && index + 1 < arguments.size())
				(argument == "--data" ? options.dataFolder : options.repository) = FromUtf8(arguments[++index]);   // -C as in git
			else if (argument.rfind("--", 0) == 0)
				options.error = "Unknown option " + argument;
			else
				options.command = argument;
		}
		if (options.command.empty() && options.error.empty())
			options.command = "help";
		return options;
	}

	std::string CliArguments(const Command& command, const std::vector<std::string>& values, Json& arguments)
	{
		arguments = Json::object();
		std::vector<const CommandParameter*> positional;
		for (const CommandParameter& parameter : command.parameters)
			if (parameter.required)
				positional.push_back(&parameter);
		std::size_t nextPositional = 0;
		for (const std::string& value : values)
		{
			const std::size_t equals = value.find('=');
			const std::string key = equals == std::string::npos ? "" : value.substr(0, equals);
			const auto named = std::find_if(command.parameters.begin(), command.parameters.end(),
				[&](const CommandParameter& parameter) { return !key.empty() && parameter.name == key; });
			const CommandParameter* parameter = nullptr;
			std::string text = value;
			if (named != command.parameters.end())
			{
				parameter = &*named;
				text = value.substr(equals + 1);
			}
			else if (!key.empty() && std::all_of(key.begin(), key.end(), [](unsigned char letter) { return std::isalnum(letter) != 0 || letter == '_'; }))
			{
				// "lmit=5" is a typo, not text: say so instead of searching for it. Text with '=' in it goes as name=value.
				std::string known;
				for (const CommandParameter& candidate : command.parameters)
					known += (known.empty() ? "" : ", ") + candidate.name;
				return (command.name + " has no parameter '" + key + "'" + (known.empty() ? std::string(" (it takes none)") : "; it takes " + known) +
					". For text with '=' in it, name the parameter: " + (positional.empty() ? std::string("name") : positional.front()->name) + "=" + value);
			}
			else if (nextPositional < positional.size())
				parameter = positional[nextPositional++];
			else
				return ("Too many values for " + command.name + "; see 'rs help " + command.name + "'");
			// name=@file reads a long text (a page, an agent's texts) from a file instead of the command line.
			if (parameter->kind == ParameterKind::Text && text.size() > 1 && text[0] == '@')
			{
				std::ifstream file(FromUtf8(text.substr(1)), std::ios::binary);
				if (!file)
					return ("Cannot read " + text.substr(1) + " for " + parameter->name);
				std::stringstream content;
				content << file.rdbuf();
				text = content.str();
			}
			Json converted;
			const std::string problem = Convert(*parameter, text, converted);
			if (!problem.empty())
				return problem;
			arguments[parameter->name] = std::move(converted);
		}
		return "";
	}

	std::string CommandUsage(const Command& command)
	{
		std::string usage = command.name;
		for (const CommandParameter& parameter : command.parameters)
			usage += parameter.required ? " <" + parameter.name + ">" : " [" + parameter.name + "=...]";
		usage += "\n  " + command.summary + "\n";
		for (const CommandParameter& parameter : command.parameters)
		{
			usage += "  " + parameter.name + " (" + KindName(parameter.kind) + (parameter.required ? "" : ", optional") + ")  " + parameter.description;
			if (!parameter.choices.empty())
			{
				std::string choices;
				for (const std::string& choice : parameter.choices)
					choices += (choices.empty() ? "" : "|") + choice;
				usage += "  [" + choices + "]";
			}
			usage += "\n";
		}
		return usage;
	}
}
