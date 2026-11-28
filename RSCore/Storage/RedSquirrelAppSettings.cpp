#include "RedSquirrelAppSettings.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <thread>

#include "RedSquirrelProcess.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelUserData.h"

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
			{ "show_labs", "Show the Labs pages (Walkthrough, Wiki) in Code", { "yes", "no" }, "no" },
			{ "companion", "The squirrel in the side bar: the full figure, or a small pill with its head and the phase", { "full", "pill" }, "full" },
			{ "git_auto_fetch", "Fetch the remote now and then, only while the repository is quiet: off, or every 2, 5 or 15 minutes",
				{ "off", "2", "5", "15" }, "2" },
			{ "review_on_switch", "Build the review of a branch when you switch to it", { "on", "off" }, "on" },
			{ "show_model_flows", "Offline, list the flows that need a model (greyed until connected)", { "on", "off" }, "off" },
			{ "brief_asks_page", "Copy to agent asks the agent for an Atlas page back", { "on", "off" }, "on" },
			{ "ado_sync", "Azure DevOps (read only): auto (on open and every 5 minutes while the window is used), manual (only on Refresh) "
				"or off (no browser, nothing leaves this PC; the last copy still shows). Offline mode holds it off too", { "auto", "manual", "off" }, "auto" },
			{ "ado_replay_folder", "A folder of recorded Azure DevOps replies (local files) that stands in for the network, for demos and tests; empty for the real sync", {}, "" },
			{ "ado_team", "The Azure DevOps team whose board the PR panel shows; empty is \"<project> Team\"", {}, "" },
			{ "wiki_folder", "The folder of Markdown pages the Code place's Wiki lists: absolute, or inside the repository; empty for none", {}, "" },
			{ "wiki_guidelines", "The team guidelines page, a Markdown file in the wiki folder, pinned on top of the Wiki", {}, "" },
			{ "ask_use_grep", "Ask also searches the files as plain text for a quoted string or a name the index does not know, and adds a few hits", { "on", "off" }, "on" },
			{ "ask_context_panel", "Show what the conversation uses (session, pinned and cited places, tokens) beside the Ask view", { "on", "off" }, "on" },
			{ "index_threads", "Threads that parse files while indexing: auto (half the processor cores, 1 to 8) or 1 to 8. From the next start",
				{ "auto", "1", "2", "3", "4", "5", "6", "7", "8" }, "auto" },
			{ "background_threads", "Threads for background checks and Atlas work, 1 to 4", { "1", "2", "3", "4" }, "3" },
			{ "background_priority", "Run background work (checks, indexing) at below-normal or normal priority", { "below_normal", "normal" }, "below_normal" },
			{ "pause_when_apace_busy", "Inside APACE, hold background work while a process runs", { "on", "off" }, "on" },
			{ "atlas_refresh", "When the index and the Atlas pick up changed files: on_change, every (atlas_refresh_minutes) or manual (Reindex only). From the next start",
				{ "on_change", "every", "manual" }, "on_change" },
			{ "atlas_refresh_minutes", "With atlas_refresh every: how often, in minutes", { "5", "15", "30", "60" }, "15" },
			{ "activity_history", "How many finished items the Activity drawer lists", { "10", "25", "50", "100" }, "25" },
			{ "ado_organisation", "The Azure DevOps organisation; empty takes it from the git remote", {}, "" },
			{ "ado_project", "The Azure DevOps project; empty takes it from the git remote", {}, "" },
			{ "github_repository", "The GitHub repository as owner/name; empty for none", {}, "" },
			{ "chat_layout", "The chat and the Atlas as two full-width views of the centre (separate) or side by side (beside)", { "separate", "beside" }, "separate" },
			{ "layout_built_for", "The chat layout the saved window layout was built for; a different one is built again once", { "separate", "beside" }, "" },
			{ "screenshots", "The screenshot camera in the header and the timed screenshots", { "on", "off" }, "on" },
			{ "screenshot_copy", "Copy each screenshot to the clipboard too", { "on", "off" }, "off" },
			{ "index_at_start", "Index the repository when RedSquirrel starts", { "on", "off" }, "off" },
			{ "analysis_tools_on", "Static analysers switched on or off in Tests > Static: a JSON object of tool id to true or false; empty runs every tool found", {}, "" },
			{ "analysis_level_msvc", "How strict MSVC Code Analysis is: bugs, recommended or full", { "bugs", "recommended", "full" }, "recommended" },
			{ "analysis_level_clang-tidy", "How strict clang-tidy is: bugs, recommended or full", { "bugs", "recommended", "full" }, "recommended" },
			{ "analysis_level_cppcheck", "How strict cppcheck is: bugs, recommended or full", { "bugs", "recommended", "full" }, "recommended" },
			{ "analysis_path_msvc", "Path to cl.exe when it is not found by itself; empty to search", {}, "" },
			{ "analysis_path_clang-tidy", "Path to clang-tidy when it is not found by itself; empty to search", {}, "" },
			{ "analysis_path_cppcheck", "Path to cppcheck when it is not found by itself; empty to search", {}, "" },
			{ "analysis_path_cmake", "Path to cmake when it is not found by itself; empty to search", {}, "" },
			{ "analysis_path_ninja", "Path to ninja when it is not found by itself; empty to search", {}, "" },
			{ "nightly_enabled", "Run the Nightly check by itself at its time while the app is open (Tests > Nightly)", { "on", "off" }, "off" },
			{ "nightly_time", "The time of day the Nightly check runs, 24 hour HH:MM", {}, "02:30" },
			{ "nightly_days", "The days of the week the Nightly check runs, e.g. Mon,Tue,Wed,Thu,Fri", {}, "Mon,Tue,Wed,Thu,Fri" },
			{ "nightly_since", "When the Nightly check was switched on (local time, YYYY-MM-DD HH:MM); nights before it are not caught up", {}, "" },
			{ "nightly_tier", "Which click-through scripts the Nightly check runs: fast, merge, full or nightly (a tier includes the lower ones; nightly is all)",
				{ "fast", "merge", "full", "nightly" }, "nightly" },
			{ "nightly_build_mode", "The Nightly build step: installed (use the running build) or command (run nightly_build_command first)", { "installed", "command" }, "installed" },
			{ "nightly_build_command", "The build command of the Nightly check, e.g. cmake --build out/build/x64-release --config Release; used when nightly_build_mode is command", {}, "" },
			{ "agent_build_timeout_seconds", "How long the build tool of an agent job (bisect, review, task) may run in the job's own worktree, in seconds; it uses the Nightly build command", {}, "1500" },
			{ "agent_test_timeout_seconds", "How long the tests.run tool of an agent job may run the unit test programs, in seconds", {}, "600" },
			{ "nightly_steps", "The steps of the Nightly check that are on: unit, ui, testbench, static, scale (comma separated; scale is off by default)", {}, "unit,ui,testbench,static" },
			{ "nightly_repo", "The repository folder the Nightly check tests (its tests/ui, tests/scale and branch); empty is the open repository", {}, "" },
			{ "nightly_gtest_filter", "A --gtest_filter for every unit test executable of the Nightly check, e.g. Nightly*:Axis.*; empty runs all unit tests", {}, "" },
			{ "nightly_testbench_config", "Path to TestBench's bench.json for the Nightly check; empty skips the TestBench step", {}, "" },
			{ "nightly_testbench_suites", "The TestBench suites the Nightly check runs, comma separated; empty runs the suites of the session Nightly", {}, "" },
			{ "nightly_llama_folder", "A llama.cpp source folder for the click scripts whose maker is llama or world; empty skips those scripts", {}, "" },
			{ "nightly_git_bash", "Path to git bash (bash.exe) for the click-script fixtures; empty looks in the usual place", {}, "" },
			{ "bench_build_command", "The build command of Bench (Tests > Bench), e.g. cmake --build out/build/x64-release --config Release; a cmake --build line is configured and built in Bench's own folder. Empty: the Nightly build command", {}, "" },
			{ "bench_build_folder", "Bench's own build folder; empty is <app data>/bench/<repository>/build (never your own build folder)", {}, "" },
			{ "bench_test_programs", "The gtest programs Bench runs, comma separated names or globs, e.g. RSCoreTests, *Tests; empty is the four usual programs", {}, "" },
			{ "bench_shards", "How many parallel shards Bench runs the unit tests in; empty is min(4, cores / 2)", {}, "" },
			{ "bench_serial_filter", "gtest filter of the tests Bench runs alone after the shards (timing tests); - for none; empty is SyncTest.*:LocalModelManager.*:TaskHub*", {}, "" },
			{ "bench_scripts", "Click scripts Bench runs: a tier (fast, merge, full, nightly) or script names, comma separated; empty runs none", {}, "" },
			{ "bench_script_parallel", "How many click scripts Bench runs at a time", {}, "2" },
			{ "bench_build_timeout_minutes", "How long the Bench build may take, in minutes", {}, "120" },
			{ "bench_test_timeout_minutes", "How long one gtest program of a Bench lane may take, in minutes", {}, "30" },
			{ "bench_script_timeout_minutes", "How long one Bench click script may take, in minutes", {}, "30" },
			{ "model_slot", "Who answers in Ask: local (the local model; the index answers when it is off), rules (always the index), or empty for the usual models", {}, "" },
			{ "review_source", "Who explains the findings of a PR review: rules (the rule text, no model) or local (the local model writes the reason and the order; it never adds a finding)", { "rules", "local" }, "rules" },
			{ "agent_api", "Let Copy to agent's Send to use an API model. This build has no provider: on or off, nothing is sent to one", { "on", "off" }, "off" },
			{ "mcp_enabled", "Let an outside agent (Claude Code, Copilot) work through RedSquirrel's MCP server (rs mcp-agent over stdio): it gets the packet, starts jobs, uses the job's tools inside the job's worktree and hands in a result. Off: the server answers initialize and refuses every tool", { "on", "off" }, "off" },
			{ "agent_task_mode_default", "How a new Task job runs: step (a confirm card between steps, the default) or auto (all steps, then one review of the commits; it still stops and asks on a failing check, a budget, an approve-class tool and before your branch moves)", { "step", "auto" }, "step" },
			{ "merge_resolver", "Who resolves the conflicts of Merge agent branch: rules (whitespace, identical change, include order; anything else stops with Needs you). v1 has no other resolver", { "rules" }, "rules" },
			{ "apace_program", "The APACE program (an .exe) that Run APACE in Settings starts; empty for none. It is started as it is, with no arguments and no shell", {}, "" },
			{ "allow_scripts", "Let flows and tools run PowerShell, cmd or shell scripts. Off by default; only a person in Settings turns it on (not rs set_setting, not an imported settings file)",
				{ "yes", "no" }, "no" },
			{ "workspace_folder", "The folder whose repositories the side bar lists; empty for the default", {}, "" },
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
		if (key == "allow_scripts")
			SetScriptsAllowed(value == "yes");
		// The app keeps every setting in UserData/settings.json too, so a lost database loses none of them.
		if (UserDataStore& data = UserDataStore::Instance(); data.IsOpen())
			MirrorSetting(data, key, value);
		return {};
	}

	void ApplyPerformanceSettings(AppConfigStore& config, IndexSettings& index, unsigned int cores)
	{
		// Only where the host left the default, so a host or test that sets threads or watching keeps its choice.
		if (index.parseThreads == 0)
		{
			const std::string threads = ReadSetting(config, "index_threads");
			const int available = static_cast<int>(cores == 0 ? std::thread::hardware_concurrency() : cores);
			const int half = available / 2;
			const int wanted = (threads == "auto" ? std::clamp(half, 1, 8) : std::stoi(threads));
			// Never more parse threads than the machine has cores.
			int n = (std::min)(wanted, available + 1);
			index.parseThreads = (std::max)(n, 1);
		}
		index.belowNormalPriority = (ReadSetting(config, "background_priority") == "below_normal");
		const std::string refresh = ReadSetting(config, "atlas_refresh");
		if (refresh == "manual")
			index.watch = false;
		else if (refresh == "every" && index.watch)
			index.watchIntervalSeconds = std::stod(ReadSetting(config, "atlas_refresh_minutes")) * 60.0;
	}

	void ApplyScriptSettings(AppConfigStore& config)
	{
		SetScriptsAllowed(ReadSetting(config, "allow_scripts") == "yes");
	}

	void ApplyRetrievalSettings(AppConfigStore& config, RetrievalSettings& retrieval)
	{
		retrieval.askUseGrep = (ReadSetting(config, "ask_use_grep") != "off");
	}

	TaskHubSettings ReadTaskHubSettings(AppConfigStore& config)
	{
		TaskHubSettings hub;
		hub.backgroundThreads = std::stoi(ReadSetting(config, "background_threads"));
		hub.belowNormalPriority = (ReadSetting(config, "background_priority") == "below_normal");
		hub.historyLimit = std::stoi(ReadSetting(config, "activity_history"));
		hub.pauseWhenApaceBusy = (ReadSetting(config, "pause_when_apace_busy") == "on");
		return hub;
	}

	bool IsSecretSettingKey(const std::string& key)
	{
		std::string lower = key;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		if (lower == "allow_scripts")
			return true;   // a switch for what may run on this PC: kept out of exports, imports and the mirror like a secret
		for (const char* word : { "token", "password", "secret", "apikey", "api_key", "credential" })
			if (lower.find(word) != std::string::npos)
				return true;
		return (lower.size() > 4 && lower.compare(lower.size() - 4, 4, "_pat") == 0);
	}

	void MirrorSetting(UserDataStore& data, const std::string& key, const std::string& value)
	{
		if (IsSecretSettingKey(key) || FindSetting(key) == nullptr)
			return;
		data.Update("settings", [&](nlohmann::json& document)
		{
			if (!document.contains("settings") || !document["settings"].is_object())
				document["settings"] = nlohmann::json::object();
			document["settings"][key] = value;
		});
	}

	std::vector<std::string> SyncSettingsWithUserData(AppConfigStore& config, UserDataStore& data)
	{
		std::vector<std::string> restored;
		const nlohmann::json saved = data.Value("settings", "settings");
		for (const SettingDefinition& definition : SettingDefinitions())
		{
			if (IsSecretSettingKey(definition.key))
				continue;
			if (const std::optional<std::string> stored = config.Get(definition.key))
				MirrorSetting(data, definition.key, *stored);
			else if (saved.is_object() && saved.contains(definition.key) && saved[definition.key].is_string()
				&& WriteSetting(config, definition.key, saved[definition.key].get<std::string>()).empty())
				restored.push_back(definition.key);
		}
		if (!data.Get("settings").contains("settings"))
			data.SetValue("settings", "settings", nlohmann::json::object());   // the first start writes the file even with nothing stored
		return restored;
	}

	nlohmann::json ExportSettingsDocument(AppConfigStore& config, const std::string& stamp)
	{
		nlohmann::json values = nlohmann::json::object();
		for (const SettingDefinition& definition : SettingDefinitions())
			if (!IsSecretSettingKey(definition.key))
				values[definition.key] = ReadSetting(config, definition.key);
		return { { "$schema", SchemaId("settings") }, { "version", kUserDataVersion }, { "exported", stamp }, { "settings", values } };
	}

	std::vector<std::string> ImportSettingsDocument(AppConfigStore& config, const nlohmann::json& document, int& applied)
	{
		applied = 0;
		std::vector<std::string> problems;
		const nlohmann::json values = document.is_object() ? document.value("settings", nlohmann::json()) : nlohmann::json();
		if (!values.is_object())
		{
			problems.push_back("Not a settings file: it has no \"settings\" object");
			return problems;
		}
		for (auto item = values.begin(); item != values.end(); ++item)
		{
			if (IsSecretSettingKey(item.key()))
			{
				problems.push_back(item.key() + " looks like a secret; not imported");
				continue;
			}
			if (!item.value().is_string())
			{
				problems.push_back(item.key() + " is not text");
				continue;
			}
			if (FindSetting(item.key()) != nullptr && ReadSetting(config, item.key()) == item.value().get<std::string>())
			{
				++applied;   // already so; an unset setting reads as its default, which may not be one of its choices
				continue;
			}
			const std::string problem = WriteSetting(config, item.key(), item.value().get<std::string>());
			if (problem.empty())
				++applied;
			else
				problems.push_back(problem);
		}
		return problems;
	}

	const std::vector<std::string>& FeedbackExportFiles()
	{
		static const std::vector<std::string> files = { "flow-feedback.json", "pr-checklist.json" };
		return files;
	}

	namespace
	{
		// Whether a JSON document names a key, token or password anywhere (an object key), so it is never exported.
		bool HoldsSecret(const nlohmann::json& document)
		{
			if (document.is_object())
			{
				for (const auto& [key, value] : document.items())
					if (IsSecretSettingKey(key) || HoldsSecret(value))
						return true;
			}
			else if (document.is_array())
			{
				for (const nlohmann::json& value : document)
					if (HoldsSecret(value))
						return true;
			}
			return false;
		}
	}

	std::vector<std::string> ExportUserDataBundle(const nlohmann::json& settingsDocument, const std::filesystem::path& userDataFolder,
		const std::filesystem::path& settingsFile, std::vector<std::string>& skipped, std::string& error)
	{
		std::vector<std::string> written;
		if (!WriteFileAtomic(settingsFile, settingsDocument.dump(1, '\t'), error, false))
			return written;
		written.push_back(settingsFile.filename().string());
		const std::filesystem::path target = settingsFile.parent_path();
		for (const std::string& name : FeedbackExportFiles())
		{
			const std::filesystem::path source = userDataFolder / name;
			std::error_code missing;
			if (!std::filesystem::is_regular_file(source, missing))
				continue;   // not made yet: nothing to send
			std::ifstream stream(source, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			const nlohmann::json document = nlohmann::json::parse(text.str(), nullptr, false);
			if (document.is_discarded() || HoldsSecret(document))
			{
				skipped.push_back(name);   // unreadable, or it names a secret: left out
				continue;
			}
			std::string problem;
			if (WriteFileAtomic(target / name, text.str(), problem, false))
				written.push_back(name);
			else
				skipped.push_back(name + ": " + problem);
		}
		return written;
	}
}
