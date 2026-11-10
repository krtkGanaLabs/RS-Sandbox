#pragma once

#include <functional>
#include <string>

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	// The settings as commands (area "settings"): settings lists them with their values; set_setting
	// changes one and needs Approve, so only a person in the app does it. onChanged runs after a value was
	// stored, for whatever must follow it at once.
	void AddSettingsCommands(CommandRegistry& registry, AppConfigStore& config,
		std::function<void(const std::string& key, const std::string& value)> onChanged = nullptr);

	// schema (area "data"): the schemas of RedSquirrel's files, so an agent knows what to return. No kind gives the
	// index of kinds; a kind gives its JSON Schema (or the flow's XSD). The same as rs schema list and rs schema get.
	void AddSchemaCommands(CommandRegistry& registry);
}
