#include "RedSquirrelAppSettings.h"

#include <algorithm>

namespace redsquirrel
{
	const std::vector<SettingDefinition>& SettingDefinitions()
	{
		static const std::vector<SettingDefinition> definitions = {
			{ "apply_mode", "Where an approved change goes: a commit on an llmgen/ branch, or uncommitted on the current branch for Visual Studio",
				{ "commit", "working_tree" }, "commit" },
			{ "log_detail", "How much the activity log keeps: summary (no answers) or full (answers too, sealed for this person)",
				{ "summary", "full" }, "summary" },
			{ "quick_model", "The model for quick tasks (titles, commit messages, choosing a flow); empty uses templates", {}, "" },
			{ "model_mode", "Whether RedSquirrel may use models: offline (nothing leaves this PC: no model runs and no Azure DevOps sync) or connected",
				{ "offline", "connected" }, "offline" },
			{ "strong_model", "The model for hard steps (plans, reviews); empty uses the standard one", {}, "" },
			{ "ask_at_start", "Show the start setup (mode and git) when RedSquirrel starts", { "yes", "no" }, "yes" },
			{ "companion", "The squirrel in the side bar: the full figure, or a small pill with its head and the phase", { "full", "pill" }, "full" },
			{ "git_auto_fetch", "Fetch the remote now and then, only while the repository is quiet: off, or every 2, 5 or 15 minutes",
				{ "off", "2", "5", "15" }, "2" },
			{ "review_on_switch", "Build the review of a branch when you switch to it", { "on", "off" }, "on" },
			{ "show_model_flows", "Offline, list the flows that need a model (greyed until connected)", { "on", "off" }, "off" },
			{ "brief_asks_page", "Copy for agent asks the agent for an Atlas page back", { "on", "off" }, "on" },
			{ "ado_sync", "Azure DevOps (read only): auto (on open and every 5 minutes while the window is used), manual (only on Refresh) "
				"or off (no browser, nothing leaves this PC; the last copy still shows). Offline mode holds it off too", { "auto", "manual", "off" }, "auto" },
			{ "ado_team", "The Azure DevOps team whose board the PR panel shows; empty is \"<project> Team\"", {}, "" },
		};
		return definitions;
	}

	const SettingDefinition* FindSetting(const std::string& key)
	{
		const std::vector<SettingDefinition>& definitions = SettingDefinitions();
		const auto found = std::find_if(definitions.begin(), definitions.end(), [&key](const SettingDefinition& definition) { return definition.key == key; });
		return found != definitions.end() ? &*found : nullptr;
	}

	std::string ReadSetting(AppConfigStore& config, const std::string& key)
	{
		const SettingDefinition* definition = FindSetting(key);
		const std::optional<std::string> stored = config.Get(key);
		if (definition == nullptr)
			return stored.value_or("");
		const bool allowed = stored && (definition->choices.empty()
			|| std::find(definition->choices.begin(), definition->choices.end(), *stored) != definition->choices.end());
		return allowed ? *stored : definition->defaultValue;
	}

	std::string WriteSetting(AppConfigStore& config, const std::string& key, const std::string& value)
	{
		const SettingDefinition* definition = FindSetting(key);
		if (definition == nullptr)
			return ("No setting " + key);
		if (!definition->choices.empty() && std::find(definition->choices.begin(), definition->choices.end(), value) == definition->choices.end())
		{
			std::string choices;
			for (const std::string& choice : definition->choices)
				choices += (choices.empty() ? "" : ", ") + choice;
			return (key + " is one of: " + choices);
		}
		if (value.find_first_of("\r\n") != std::string::npos || value.size() > 200)
			return (key + " takes one short line");
		config.Set(key, value);
		return {};
	}
}
