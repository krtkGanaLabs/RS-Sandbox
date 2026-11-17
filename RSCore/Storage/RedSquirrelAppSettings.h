#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelSettings.h"
#include "RedSquirrelTaskHub.h"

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

	// Settings › Performance over the index settings the host passed: parse threads (auto is half of cores, 1 to 8)
	// and when changed files are picked up. Read once at start. cores 0 asks the machine.
	void ApplyPerformanceSettings(AppConfigStore& config, IndexSettings& index, unsigned int cores = 0);

	// allow_scripts (default off) into the process layer: while it is off, no PowerShell, cmd or shell script starts. The app and rs
	// call it once after the core starts; WriteSetting keeps it current. Tests that never call it keep scripts allowed.
	void ApplyScriptSettings(AppConfigStore& config);

	// Settings › Ask: ask_use_grep into the retrieval settings the host passes. Read at start and after a change.
	void ApplyRetrievalSettings(AppConfigStore& config, RetrievalSettings& retrieval);

	// Settings › Performance for the shared background pool: background_threads, background_priority, activity_history and
	// pause_when_apace_busy. Read once at start; the host may call TaskHub::Configure again after a change.
	TaskHubSettings ReadTaskHubSettings(AppConfigStore& config);

	class UserDataStore;
	// Keys that would name a key, token or password: never mirrored to a file, exported or imported.
	bool IsSecretSettingKey(const std::string& key);
	// UserData/settings.json against the database. Where both hold a value the database wins (rs set_setting changes only
	// the database); a value only the file holds (a new or lost database) is written back. The first start fills the file
	// from the database. Returns the keys written back.
	std::vector<std::string> SyncSettingsWithUserData(AppConfigStore& config, UserDataStore& data);
	void MirrorSetting(UserDataStore& data, const std::string& key, const std::string& value);
	// Settings › Export settings: every declared setting with its value (stored or default) as a settings document.
	nlohmann::json ExportSettingsDocument(AppConfigStore& config, const std::string& stamp);
	// Settings › Import settings: each known, non-secret setting through WriteSetting. applied counts the ones taken;
	// the result lists the ones refused.
	std::vector<std::string> ImportSettingsDocument(AppConfigStore& config, const nlohmann::json& document, int& applied);

	// Settings › Your data › Export: besides the settings document, the UserData files a tester sends back with feedback,
	// copied next to it when they exist: the flow preset ratings and notes (flow-feedback.json) and the PR review
	// checklist (pr-checklist.json). Never a key or token: the settings carry none, and a file with a secret-looking key
	// is left out (listed in skipped). Returns the file names written into targetFolder, settings first.
	const std::vector<std::string>& FeedbackExportFiles();
	std::vector<std::string> ExportUserDataBundle(const nlohmann::json& settingsDocument, const std::filesystem::path& userDataFolder,
		const std::filesystem::path& settingsFile, std::vector<std::string>& skipped, std::string& error);
}
