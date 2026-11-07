#include "RedSquirrelSettingsCommands.h"

#include "RedSquirrelAppSettings.h"

namespace redsquirrel
{
	void AddSettingsCommands(CommandRegistry& registry, AppConfigStore& config,
		std::function<void(const std::string& key, const std::string& value)> onChanged)
	{
		registry.Add({ "settings", "settings", "List RedSquirrel's settings with their values and choices.", {},
			CommandTier::Navigate, [&config](const Json&)
			{
				CommandResult result;
				result.data = Json::array();
				for (const SettingDefinition& definition : SettingDefinitions())
				{
					const std::string value = ReadSetting(config, definition.key);
					std::string choices;
					for (const std::string& choice : definition.choices)
						choices += (choices.empty() ? "" : "|") + choice;
					result.text += definition.key + " = " + (value.empty() ? "(empty)" : value) + (choices.empty() ? "" : "   [" + choices + "]") +
						"\n    " + definition.summary + "\n";
					result.data.push_back({ { "key", definition.key }, { "value", value }, { "choices", definition.choices },
						{ "default", definition.defaultValue }, { "summary", definition.summary } });
				}
				return result;
			} });

		std::vector<std::string> keys;
		for (const SettingDefinition& definition : SettingDefinitions())
			keys.push_back(definition.key);
		registry.Add({ "settings", "set_setting", "Change one of RedSquirrel's settings (a person in the app only).",
			{ { "key", ParameterKind::Choice, "Which setting", true, {}, keys, {}, {} },
			  { "value", ParameterKind::Text, "Its new value; settings lists the choices", false, "", {}, {}, {} } },
			CommandTier::Approve, [&config, onChanged](const Json& arguments)
			{
				const std::string key = arguments["key"].get<std::string>();
				const std::string value = arguments["value"].get<std::string>();
				if (const std::string problem = WriteSetting(config, key, value); !problem.empty())
					return CommandResult::Failed(problem);
				if (onChanged)
					onChanged(key, value);
				CommandResult result;
				result.text = key + " = " + (value.empty() ? "(empty)" : value);
				return result;
			} });
	}
}
