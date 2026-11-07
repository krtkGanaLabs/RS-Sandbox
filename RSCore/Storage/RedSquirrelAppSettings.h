#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAppConfigStore.h"

namespace redsquirrel
{
	// One setting of the app config that people may change by name. The list is the one place a setting
	// is declared: its default, its choices and what it does. Settings with no choices take any text.
	struct SettingDefinition
	{
		std::string key;
		std::string summary;
		std::vector<std::string> choices;
		std::string defaultValue;
	};

	const std::vector<SettingDefinition>& SettingDefinitions();
	const SettingDefinition* FindSetting(const std::string& key);

	// The stored value, or the default when none is stored (also for an unknown key: empty).
	std::string ReadSetting(AppConfigStore& config, const std::string& key);
	// Stores a value after checking it; returns the problem, empty when it was stored.
	std::string WriteSetting(AppConfigStore& config, const std::string& key, const std::string& value);
}
