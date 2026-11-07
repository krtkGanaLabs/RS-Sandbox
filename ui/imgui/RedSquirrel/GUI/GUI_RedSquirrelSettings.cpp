#include "GUI_RedSquirrelSettings.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

#include "IconsFontAwesome7.h"
#include "RedSquirrelCredentials.h"

namespace redsquirrel
{
	GUI_RedSquirrelSettings::GUI_RedSquirrelSettings(RedSquirrelBridge& bridgeToUse)
		: bridge(bridgeToUse)
	{
	}

	void GUI_RedSquirrelSettings::Start()
	{
		bridge.GetProviders();
		bridge.GetModels();
	}

	void GUI_RedSquirrelSettings::HandOverSavedKeys()
	{
		for (const ProviderRow& provider : providers)
		{
			if (provider.apiKeyEnv.empty())
				continue;
			if (const auto saved = RedSquirrelCredentials::Load(provider.apiKeyEnv))
				bridge.SetApiKey(provider.apiKeyEnv, *saved);
		}
		savedKeysHandedOver = true;
		bridge.GetProviders();   // refresh the "key present" flags
	}

	void GUI_RedSquirrelSettings::OnEvent(const Event& event)
	{
		if (!event.ok && !event.error.empty() && event.type == EventType::SetApiKey)
			lastMessage = event.error;

		switch (event.type)
		{
		case EventType::Providers:
			if (!event.payload.is_array())
				return;
			providers.clear();
			for (const Json& row : event.payload)
			{
				ProviderRow provider;
				provider.name = row.value("name", "");
				provider.kind = row.value("kind", "");
				provider.baseUrl = row.value("base_url", "");
				provider.apiKeyEnv = row.value("api_key_env", "");
				provider.hasKey = row.value("has_key", false);
				providers.push_back(std::move(provider));
			}
			if (!savedKeysHandedOver)
				HandOverSavedKeys();
			break;
		case EventType::Models:
			if (!event.payload.is_array())
				return;
			models.clear();
			for (const Json& row : event.payload)
			{
				ModelRow model;
				model.profile = row.value("profile", "");
				model.target = row.value("target", "");
				models.push_back(std::move(model));
			}
			break;
		case EventType::CheckModel:
		{
			const std::string target = event.payload.value("target", event.ctxStr);
			for (ModelRow& model : models)
			{
				if (model.target != target)
					continue;
				const bool ready = event.ok && event.payload.value("ok", false);
				model.state = ready ? StatusState::Ready : StatusState::Failed;
				model.error = ready ? "" : event.payload.value("error", event.error);
			}
			break;
		}
		case EventType::SetApiKey:
			if (event.ok && !event.payload.value("ok", false))
				lastMessage = event.payload.value("error", "");
			break;
		default:
			break;
		}
	}

	void GUI_RedSquirrelSettings::Draw(const RedSquirrelTheme& theme)
	{
		if (!isOpen)
			return;
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(560.0f), theme.metrics.Scaled(420.0f)), ImGuiCond_FirstUseEver);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusSmall));
		const bool visible = ImGui::Begin(ICON_FA_GEAR "  Settings###RedSquirrel/Settings", &isOpen,
			ImGuiWindowFlags_NoCollapse);
		if (visible && ImGui::BeginTabBar("##RedSquirrelSettingsTabs"))
		{
			if (ImGui::BeginTabItem("Models"))
			{
				DrawModels(theme);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Keys"))
			{
				DrawKeys(theme);
				ImGui::EndTabItem();
			}
			if (ImGui::BeginTabItem("Appearance"))
			{
				DrawAppearance();
				ImGui::EndTabItem();
			}
			ImGui::EndTabBar();
		}
		if (visible && !lastMessage.empty())
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "%s", lastMessage.c_str());
		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	void GUI_RedSquirrelSettings::DrawModels(const RedSquirrelTheme& theme)
	{
		ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)),
			"Which model each kind of task uses. Check a model before using it.");
		ImGui::Spacing();
		if (!ImGui::BeginTable("##RedSquirrelModels", 3, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
			return;
		ImGui::TableSetupColumn("Task", ImGuiTableColumnFlags_WidthFixed);
		ImGui::TableSetupColumn("Model");
		ImGui::TableSetupColumn("##status", ImGuiTableColumnFlags_WidthFixed);
		for (ModelRow& model : models)
		{
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(model.profile.c_str());
			ImGui::TableNextColumn();
			ImGui::TextUnformatted(model.target.c_str());
			ImGui::TableNextColumn();
			const char* tooltip = model.state == StatusState::Ready ? "Ready"
				: model.state == StatusState::Failed ? model.error.c_str()
				: model.state == StatusState::Checking ? "Checking..." : "Not checked yet";
			StatusDot(theme, model.state, tooltip);
			ImGui::SameLine();
			if (IconButton(model.target.c_str(), ICON_FA_HOUSE, "Check this model"))
			{
				model.state = StatusState::Checking;
				bridge.CheckModel(model.target);
			}
		}
		ImGui::EndTable();
	}

	void GUI_RedSquirrelSettings::DrawKeys(const RedSquirrelTheme& theme)
	{
		ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)),
			"Keys are kept in Windows Credential Manager for your user only. Never in files.");
		ImGui::Spacing();
		for (ProviderRow& provider : providers)
		{
			if (provider.apiKeyEnv.empty())
				continue;   // local servers and Copilot need no key here
			ImGui::PushID(provider.name.c_str());
			ImGui::TextUnformatted(provider.name.c_str());
			ImGui::SameLine();
			ImGui::TextColored(ToVec4(provider.hasKey ? theme.Get(Token::Success) : theme.Get(Token::TextMuted)),
				provider.hasKey ? ICON_FA_CIRCLE_CHECK " key set" : "no key");
			ImGui::SetNextItemWidth(theme.metrics.Scaled(320.0f));
			ImGui::InputTextWithHint("##key", provider.apiKeyEnv.c_str(), provider.keyInput.data(),
				provider.keyInput.size(), ImGuiInputTextFlags_Password);
			ImGui::SameLine();
			const std::string typed(provider.keyInput.data());
			ImGui::BeginDisabled(typed.empty());
			if (ImGui::Button("Save"))
			{
				if (RedSquirrelCredentials::Store(provider.apiKeyEnv, typed))
					bridge.SetApiKey(provider.apiKeyEnv, typed);
				else
					lastMessage = "Could not save the key in Credential Manager.";
				std::fill(provider.keyInput.begin(), provider.keyInput.end(), '\0');
				bridge.GetProviders();
			}
			ImGui::EndDisabled();
			ImGui::SameLine();
			if (ImGui::Button("Remove"))
			{
				RedSquirrelCredentials::Remove(provider.apiKeyEnv);
				bridge.SetApiKey(provider.apiKeyEnv, "");
				bridge.GetProviders();
			}
			ImGui::PopID();
			ImGui::Spacing();
		}
	}

	namespace
	{
		std::string ReadText(const std::filesystem::path& path)
		{
			std::ifstream file(path);
			std::stringstream text;
			text << file.rdbuf();
			return text.str();
		}

		const char* Flag(bool value) { return value ? "true" : "false"; }

		bool FlagOr(const Overrides& overrides, std::string_view key, bool fallback)
		{
			const auto found = overrides.values.find(key);
			return (found == overrides.values.end() ? fallback : (found->second == "true" || found->second == "1"));
		}
	}

	void GUI_RedSquirrelSettings::SetAppearanceFile(std::filesystem::path path)
	{
		appearanceFile = std::move(path);
		const Overrides saved = Overrides::Parse(ReadText(appearanceFile));
		appearance.followHostAccent = FlagOr(saved, "follow_host_accent", appearance.followHostAccent);
		appearance.showMascot = FlagOr(saved, "show_mascot", appearance.showMascot);
		appearance.reduceMotion = FlagOr(saved, "reduce_motion", appearance.reduceMotion);
	}

	void GUI_RedSquirrelSettings::SaveAppearance()
	{
		if (appearanceFile.empty())
			return;
		const std::string updated = Overrides::Update(ReadText(appearanceFile), {
			{ "follow_host_accent", Flag(appearance.followHostAccent) },
			{ "show_mascot", Flag(appearance.showMascot) },
			{ "reduce_motion", Flag(appearance.reduceMotion) } });
		std::ofstream file(appearanceFile, std::ios::trunc);
		file << updated;
		if (!file)
			lastMessage = "Could not save " + appearanceFile.string();
	}

	void GUI_RedSquirrelSettings::DrawAppearance()
	{
		bool changed = ImGui::Checkbox("Use the host's accent colour", &appearance.followHostAccent);
		changed |= ImGui::Checkbox("Show the red squirrel", &appearance.showMascot);
		changed |= ImGui::Checkbox("Reduce motion", &appearance.reduceMotion);
		if (changed)
			SaveAppearance();
	}
}
