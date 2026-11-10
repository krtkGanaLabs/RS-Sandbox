#include "RedSquirrelCommand.h"

#include <algorithm>
#include <cmath>

namespace redsquirrel
{
	namespace
	{
		const char* JsonType(ParameterKind kind)
		{
			switch (kind)
			{
			case ParameterKind::Integer: return "integer";
			case ParameterKind::Number: return "number";
			case ParameterKind::Toggle: return "boolean";
			case ParameterKind::List: return "array";
			default: return "string";
			}
		}

		std::string CheckValue(const CommandParameter& parameter, const Json& value)
		{
			const std::string name = "'" + parameter.name + "'";
			switch (parameter.kind)
			{
			case ParameterKind::Text:
				if (!value.is_string())
					return (name + " must be text");
				return parameter.required && value.get<std::string>().empty() ? name + " is required" : "";
			case ParameterKind::Choice:
			{
				std::string choices;
				for (const std::string& choice : parameter.choices)
					choices += (choices.empty() ? "" : ", ") + choice;
				if (!value.is_string())
					return (name + " must be one of: " + choices);
				return std::find(parameter.choices.begin(), parameter.choices.end(), value.get<std::string>()) != parameter.choices.end()
					? "" : name + " must be one of: " + choices;
			}
			case ParameterKind::Toggle:
				return value.is_boolean() ? "" : name + " must be true or false";
			case ParameterKind::List:
				if (!value.is_array())
					return (name + " must be a list");
				for (const Json& item : value)
					if (!item.is_string())
						return (name + " must be a list of texts");
				return "";
			case ParameterKind::Integer:
			case ParameterKind::Number:
			{
				const bool fits = parameter.kind == ParameterKind::Integer ? value.is_number_integer() : value.is_number();
				if (!fits)
					return (name + (parameter.kind == ParameterKind::Integer ? " must be a whole number" : " must be a number"));
				const double number = value.get<double>();
				if (!std::isfinite(number))
					return (name + " must be a finite number");
				// A whole-number parameter's limits read as whole numbers: "at least 1", not "at least 1.0".
				const auto limitText = [&parameter](double limit) {
					return (parameter.kind == ParameterKind::Integer ? std::to_string(static_cast<long long>(limit)) : Json(limit).dump());
				};
				if (parameter.minimum && number < *parameter.minimum)
					return (name + " must be at least " + limitText(*parameter.minimum));
				if (parameter.maximum && number > *parameter.maximum)
					return (name + " must be at most " + limitText(*parameter.maximum));
				return "";
			}
			}
			return "";
		}
	}

	const char* CommandTierName(CommandTier tier)
	{
		switch (tier)
		{
		case CommandTier::Navigate: return "navigate";
		case CommandTier::Change: return "change";
		case CommandTier::Approve: return "approve";
		}
		return "navigate";
	}

	Json ParameterSchema(const std::vector<CommandParameter>& parameters)
	{
		Json properties = Json::object();
		Json required = Json::array();
		for (const CommandParameter& parameter : parameters)
		{
			Json property = { { "type", JsonType(parameter.kind) }, { "description", parameter.description } };
			if (parameter.kind == ParameterKind::Choice)
				property["enum"] = parameter.choices;
			if (parameter.kind == ParameterKind::List)
				property["items"] = { { "type", "string" } };
			if (parameter.minimum)
				property["minimum"] = *parameter.minimum;
			if (parameter.maximum)
				property["maximum"] = *parameter.maximum;
			properties[parameter.name] = std::move(property);
			if (parameter.required)
				required.push_back(parameter.name);
		}
		return { { "type", "object" }, { "properties", std::move(properties) }, { "required", std::move(required) } };
	}

	std::string CheckArguments(const Command& command, const Json& arguments, Json& checked)
	{
		if (!arguments.is_object())
			return "The arguments must be an object";
		for (const auto& [key, value] : arguments.items())
		{
			const bool known = std::any_of(command.parameters.begin(), command.parameters.end(),
				[&](const CommandParameter& parameter) { return parameter.name == key; });
			if (!known)
				return ("'" + key + "' is not a parameter of " + command.name);
		}
		checked = Json::object();
		for (const CommandParameter& parameter : command.parameters)
		{
			if (!arguments.contains(parameter.name) || arguments[parameter.name].is_null())
			{
				if (parameter.required)
					return ("'" + parameter.name + "' is required");
				if (!parameter.defaultValue.is_null())
					checked[parameter.name] = parameter.defaultValue;
				continue;
			}
			const std::string problem = CheckValue(parameter, arguments[parameter.name]);
			if (!problem.empty())
				return problem;
			checked[parameter.name] = arguments[parameter.name];
		}
		return "";
	}
}
