#include "GUI_RedSquirrelSettings.h"
#include "RedSquirrelVersion.h"

#include <iterator>

#include "GUI_RedSquirrelWidgets.h"

#include <cstdio>

#include <algorithm>
#include <filesystem>
#include <map>
#include <cstring>
#include <fstream>
#include <sstream>

#include "imgui_internal.h"   // ImGuiDockNodeFlags_NoTabBar for the docked page
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "RedSquirrelActivityLog.h"
#include "RedSquirrelCredentials.h"

namespace redsquirrel
{
	namespace
	{
		const char* const kKindNames[] = { "anthropic", "chat-completions", "m365-copilot" };
		const char* const kKindLabels[] = { "Claude (Messages)", "Chat completions", "M365 Copilot (text only)" };

		int KindIndex(const std::string& name)
		{
			for (int index = 0; index < 3; ++index)
				if (name == kKindNames[index])
					return index;
			return 1;
		}
	}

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
		if (event.type == EventType::LocalModel)
			localModelMessage = event.ok ? "Running at " + event.payload.value("address", "") : event.error;
		if (!event.ok && !event.error.empty() && (event.type == EventType::SetApiKey || event.type == EventType::SaveProviders))
			lastMessage = event.error;
		if (event.ok && event.type == EventType::SaveProviders)
		{
			lastMessage = "Saved. New questions use the new list.";
			editsChanged = false;
		}

		switch (event.type)
		{
		case EventType::Providers:
			if (!event.payload.is_array())
				return;
			providers.clear();
			if (!editsChanged)
				edits.clear();
			for (const Json& row : event.payload)
			{
				if (!editsChanged)
				{
					ProviderEdit edit;
					const auto copy = [](auto& target, const std::string& text) { std::snprintf(target.data(), target.size(), "%s", text.c_str()); };
					copy(edit.name, row.value("name", ""));
					edit.kind = KindIndex(row.value("kind", ""));
					edit.tools = row.value("tools", true);
					edit.kept = row;
					copy(edit.baseUrl, row.value("base_url", ""));
					copy(edit.model, row.value("model", ""));
					copy(edit.apiKeyEnv, row.value("api_key_env", ""));
					edits.push_back(edit);
				}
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
		// Like the design's Settings page: a page in the reader's place. Without a place to dock into, large and centred.
		if (dockTarget != 0)
		{
			ImGui::SetNextWindowDockID(dockTarget, ImGuiCond_Appearing);
#ifdef IMGUI_HAS_DOCK
			// A page like the panels around it: no tab bar, so no small triangle to bring one back in its corner.
			ImGuiWindowClass page;
			page.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoTabBar;
			ImGui::SetNextWindowClass(&page);
#endif
		}
		else
		{
			const ImGuiViewport* viewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
				ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
			ImGui::SetNextWindowSize(ImVec2((std::min)(viewport->WorkSize.x * 0.7f, theme.metrics.Scaled(1100.0f)),
				(std::min)(viewport->WorkSize.y * 0.8f, theme.metrics.Scaled(760.0f))), ImGuiCond_Appearing);
		}
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme.metrics.Scaled(theme.metrics.radiusLarge));
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, theme.metrics.Scaled(theme.metrics.radiusSmall));
		// The version in the title, so a screenshot of Settings always says which build it was.
		const std::string windowTitle = std::string(ICON_FA_GEAR "  Settings  ·  RedSquirrel ") + kRedSquirrelVersion + "###RedSquirrel/Settings";
		const bool visible = BeginFloatingWindow(theme, windowTitle.c_str(), &isOpen,
			ImGuiWindowFlags_NoCollapse);
		if (visible)
		{
			// Sections on the left, the chosen one on the right: like a settings page, not a strip of tabs. Mode comes
			// first; offline, the model pages are not listed at all.
			static const char* const kSections[] = { "Models", "Keys", "Local model", "Changes", "Appearance", "Usage", "Mode & Git" };
			static const int kOrder[] = { kModeSection, 0, 1, 2, 3, 4, 5 };
			const auto listed = [](int index) { return (index > 2 || RedSquirrelCapabilities::ModelSettings()); };
			if (!listed(section))
				section = kModeSection;
			const float listWidth = theme.metrics.Scaled(150.0f);
			const float footer = lastMessage.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing();
			if (ImGui::BeginChild("##settingsSections", ImVec2(listWidth, -footer)))
			{
				for (const int index : kOrder)
				{
					if (!listed(index))
						continue;
					ImGui::PushID(index);
					if (NavRow(theme, "##section", nullptr, kSections[index], nullptr, section == index))
						section = index;
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			if (ImGui::BeginChild("##settingsPage", ImVec2(0.0f, -footer)))
			{
				TitleText(theme, kSections[section]);
				ImGui::Spacing();
				ImGui::PushTextWrapPos(0.0f);   // explanations wrap at the page edge
				switch (section)
				{
				case 0: DrawModels(theme); break;
				case 1: DrawKeys(theme); break;
				case 2: DrawLocalModel(theme); break;
				case 3: DrawChanges(theme); break;
				case 5: DrawUsage(theme); break;
				case kModeSection: DrawMode(theme); break;
				default: DrawAppearance(theme); break;
				}
				ImGui::PopTextWrapPos();
			}
			ImGui::EndChild();
		}
		if (visible && !lastMessage.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", lastMessage.c_str());
		ImGui::End();
		ImGui::PopStyleVar(2);
	}

	// Offline or connected: what RedSquirrel may do, and what each choice shows.
	void GUI_RedSquirrelSettings::DrawMode(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		TextColoredWrapped(secondary, "Whether RedSquirrel may use models. Offline shows only what works without one; the rest is hidden.");
		ImGui::Spacing();
		static const char* const kModes[] = { "Offline", "Connected" };
		int mode = RedSquirrelCapabilities::Mode() == ModelMode::Connected ? 1 : 0;
		if (SegmentedControl(theme, "##modelMode", kModes, 2, &mode))
		{
			RedSquirrelCapabilities::SetMode(mode == 1 ? ModelMode::Connected : ModelMode::Offline);
			bridge.ApplyModelMode();
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
		const auto list = [&](const char* title, Token tone, std::initializer_list<const char*> lines)
		{
			TextColoredWrapped(ToVec4(theme.Get(tone)), "%s", title);
			for (const char* line : lines)
			{
				ImGui::Bullet();
				ImGui::TextUnformatted(line);
			}
			ImGui::Spacing();
		};
		list("Offline: nothing leaves this PC", Token::Success, {
			"Files, code and the Atlas: summaries, flowcharts, caller paths, class and file diagrams",
			"Review of a branch, explain views and reports",
			"Memory and handoffs",
			"Copy for agent: the question with what RedSquirrel found, for any agent or a colleague",
			"rs and rs mcp: Claude or Copilot ask RedSquirrel, RedSquirrel asks no model" });
		list("Connected adds", Token::Accent, {
			"The chat, with its flows (Ask, Build, Auto), approvals, Undo and Redo",
			"Flows with a model step, and the run traces",
			"Settings for models, keys and the local model" });
		ImGui::Separator();
		ImGui::Spacing();
		ImGui::TextUnformatted("Git");
		TextColoredWrapped(secondary, "For the PR panel and the branch picker. RedSquirrel only reads and fetches; it never pulls or pushes here.");
		ImGui::Spacing();
		const float rowsWidth = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(620.0f));
		if (ImGui::BeginChild("##gitSettings", ImVec2(rowsWidth, 0.0f), ImGuiChildFlags_AutoResizeY))
		{
			DrawGitSettings(theme, bridge.Git());
			ImGui::Spacing();
			// Same column as the git rows, so every switch lines up on one edge.
			bool askAtStart = RedSquirrelCapabilities::Setting("ask_at_start") != "no";
			if (SwitchRow(theme, "##askAtStart", "Show the start setup when RedSquirrel starts", "The mode and git choices, once at each start.", &askAtStart))
				RedSquirrelCapabilities::SetSetting("ask_at_start", askAtStart ? "yes" : "no");
		}
		ImGui::EndChild();
	}

	void GUI_RedSquirrelSettings::DrawModels(const RedSquirrelTheme& theme)
	{
		// Work asks for a size of model, not a vendor: which model plays each part.
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Work asks for a size of model, not a vendor. Pick which model plays each part.");
		ImGui::Spacing();
		const float labelWidth = theme.metrics.Scaled(220.0f);
		const auto part = [&](const char* name, const char* what)
		{
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(name);
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", what);
			ImGui::SameLine(labelWidth);
			ImGui::SetNextItemWidth(theme.metrics.Scaled(220.0f));
		};
		const std::string small = bridge.QuickModelName();
		part("Small", "titles, commit messages");
		if (ImGui::BeginCombo("##smallPart", small.empty() ? "nothing (rules only)" : small.c_str()))
		{
			if (ImGui::Selectable("nothing (rules only)", small.empty()))
				bridge.SetQuickModel("");
			for (const ProviderRow& provider : providers)
				if (ImGui::Selectable(provider.name.c_str(), provider.name == small))
					bridge.SetQuickModel(provider.name);
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		TextDisabledWrapped("waits at most 2.5 s, then RedSquirrel's own rule is used");

		const std::string standard = edits.empty() ? std::string() : std::string(edits.front().name.data());
		part("Standard", "most chats");
		ImGui::BeginDisabled(editsChanged || edits.empty());
		if (ImGui::BeginCombo("##standardPart", standard.empty() ? "add a model below" : standard.c_str()))
		{
			for (size_t index = 0; index < edits.size(); ++index)
				if (ImGui::Selectable(edits[index].name.data(), index == 0) && index > 0)
				{
					std::rotate(edits.begin(), edits.begin() + static_cast<std::ptrdiff_t>(index), edits.begin() + static_cast<std::ptrdiff_t>(index) + 1);
					SaveModels();   // the first model is the chat's default
				}
			ImGui::EndCombo();
		}
		ImGui::EndDisabled();
		if (editsChanged)
		{
			ImGui::SameLine();
			TextDisabledWrapped("save the table first");
		}

		const std::string strong = bridge.StrongModelName();
		part("Strong", "plans, reviews");
		if (ImGui::BeginCombo("##strongPart", strong.empty() ? "same as Standard" : strong.c_str()))
		{
			if (ImGui::Selectable("same as Standard", strong.empty()))
				bridge.SetStrongModel("");
			for (const ProviderRow& provider : providers)
				if (ImGui::Selectable(provider.name.c_str(), provider.name == strong))
					bridge.SetStrongModel(provider.name);
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		TextDisabledWrapped("the Build flow plans with it");
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(10.0f)));
		ImGui::Separator();
		ImGui::Spacing();

		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"The models the chat can use; the first is the default. Claude (Messages API), or any server that speaks "
			"chat completions (Copilot-style endpoints, a local llama.cpp server). Keys go in the Keys tab.");
		ImGui::Spacing();
		int removeAt = -1;
		if (ImGui::BeginTable("##RedSquirrelModels", 8, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
		{
			// Shares of the width: the address is the longest, the name the shortest.
			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.1f);
			ImGui::TableSetupColumn("Kind", ImGuiTableColumnFlags_WidthStretch, 1.3f);
			ImGui::TableSetupColumn("Address", ImGuiTableColumnFlags_WidthStretch, 2.6f);
			ImGui::TableSetupColumn("Model", ImGuiTableColumnFlags_WidthStretch, 1.7f);
			ImGui::TableSetupColumn("Key variable", ImGuiTableColumnFlags_WidthStretch, 1.7f);
			ImGui::TableSetupColumn("Tools", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
			ImGui::TableHeadersRow();
			for (size_t index = 0; index < edits.size(); ++index)
			{
				ProviderEdit& edit = edits[index];
				ImGui::PushID(static_cast<int>(index));
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				editsChanged |= ImGui::InputText("##name", edit.name.data(), edit.name.size());
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				editsChanged |= ImGui::Combo("##kind", &edit.kind, kKindLabels, 3);
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				editsChanged |= ImGui::InputTextWithHint("##url", "https://api.anthropic.com", edit.baseUrl.data(), edit.baseUrl.size());
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				editsChanged |= ImGui::InputText("##model", edit.model.data(), edit.model.size());
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-1.0f);
				editsChanged |= ImGui::InputTextWithHint("##key", "empty: no key", edit.apiKeyEnv.data(), edit.apiKeyEnv.size());
				ImGui::TableNextColumn();
				ImGui::BeginDisabled(edit.kind == 2);   // M365 Copilot never calls tools
				bool tools = edit.tools && edit.kind != 2;
				if (ImGui::Checkbox("##tools", &tools))
				{
					edit.tools = tools;
					editsChanged = true;
				}
				if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
					ImGui::SetTooltip(edit.kind == 2 ? "M365 Copilot answers with text only" : "Let this model call the code tools; off for text-only models");
				ImGui::EndDisabled();

				ImGui::TableNextColumn();
				const std::string name(edit.name.data());
				ModelRow* checked = nullptr;
				for (ModelRow& model : models)
					if (model.target == name)
						checked = &model;
				if (checked != nullptr)
				{
					const char* tooltip = checked->state == StatusState::Ready ? "Ready"
						: checked->state == StatusState::Failed ? checked->error.c_str()
						: checked->state == StatusState::Checking ? "Checking..." : "Not checked yet";
					StatusDot(theme, checked->state, tooltip);
					ImGui::SameLine();
				}
				ImGui::BeginDisabled(editsChanged || checked == nullptr);
				if (IconButton("##check", ICON_FA_PLUG_CIRCLE_CHECK, editsChanged ? "Save first, then check" : "Send a tiny request to check address, key and model")
					&& checked != nullptr)
				{
					checked->state = StatusState::Checking;
					bridge.CheckModel(name);
				}
				ImGui::EndDisabled();
				ImGui::TableNextColumn();
				if (IconButton("##remove", ICON_FA_TRASH, "Remove this model"))
					removeAt = static_cast<int>(index);
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (removeAt >= 0)
		{
			edits.erase(edits.begin() + removeAt);
			editsChanged = true;
		}
		if (ImGui::Button(ICON_FA_PLUS "  Add model"))
		{
			ProviderEdit edit;
			std::snprintf(edit.name.data(), edit.name.size(), "Local");
			edit.kind = 1;
			std::snprintf(edit.baseUrl.data(), edit.baseUrl.size(), "http://127.0.0.1:8080/v1");
			edits.push_back(edit);
			editsChanged = true;
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!editsChanged);
		if (ImGui::Button(ICON_FA_FLOPPY_DISK "  Save"))
			SaveModels();
		ImGui::SameLine();
		if (ImGui::Button("Undo changes"))
		{
			editsChanged = false;
			bridge.GetProviders();   // reloads the saved list into the table
		}
		ImGui::EndDisabled();

		// Connections: is each model reachable from here, at a glance.
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
		SectionTitle(theme, "Connections");
		if (BeginFlatCard(theme, "##connections"))
		{
			const auto dotRow = [&](Token tone, const std::string& text, const char* button, const std::function<void()>& press)
			{
				ImGui::AlignTextToFramePadding();
				TextColoredWrapped(ToVec4(theme.Get(tone)), ICON_FA_CIRCLE);
				ImGui::SameLine();
				ImGui::TextUnformatted(text.c_str());
				if (button != nullptr)
				{
					ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize(button).x - ImGui::GetStyle().FramePadding.x * 2.0f);
					if (ChipButton(theme, button) && press)
						press();
				}
			};
			for (const ProviderRow& provider : providers)
				dotRow(provider.hasKey ? Token::Success : Token::TextMuted,
					provider.name + " · " + (provider.hasKey ? "key set" : provider.apiKeyEnv.empty() ? "no key needed" : provider.apiKeyEnv + " not set"),
					"Check", [this] { bridge.GetProviders(); });
			const LocalModelServer::Status local = bridge.LocalModelState();
			dotRow(local == LocalModelServer::Status::Running ? Token::Success : local == LocalModelServer::Status::Failed ? Token::Error : Token::TextMuted,
				std::string("Local model (llama-server) · ") + LocalModelStatusName(local),
				local == LocalModelServer::Status::Running ? "Stop" : "Start",
				[this, local] { if (local == LocalModelServer::Status::Running) bridge.StopLocalModel(); else bridge.StartLocalModel(); });
			dotRow(Token::Warning, "Copilot and other agents · Copy for agent: a brief to paste, nothing sent from here", nullptr, nullptr);
		}
		EndFlatCard();
	}

	void GUI_RedSquirrelSettings::SaveModels()
	{
		Json rows = Json::array();
		for (const ProviderEdit& edit : edits)
		{
			Json row = edit.kept.is_object() ? edit.kept : Json::object();   // stream, retries and the rest stay as they were
			row.erase("has_key");
			row["name"] = std::string(edit.name.data());
			row["kind"] = kKindNames[edit.kind];
			row["base_url"] = std::string(edit.baseUrl.data());
			row["model"] = std::string(edit.model.data());
			row["api_key_env"] = std::string(edit.apiKeyEnv.data());
			row["tools"] = edit.tools;
			rows.push_back(std::move(row));
		}
		bridge.SaveProviders(rows);
	}

	void GUI_RedSquirrelSettings::DrawKeys(const RedSquirrelTheme& theme)
	{
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"Keys are kept in Windows Credential Manager for your user only. Never in files.");
		ImGui::Spacing();
		for (ProviderRow& provider : providers)
		{
			if (provider.apiKeyEnv.empty())
				continue;   // local servers and Copilot need no key here
			ImGui::PushID(provider.name.c_str());
			ImGui::TextUnformatted(provider.name.c_str());
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(provider.hasKey ? theme.Get(Token::Success) : theme.Get(Token::TextMuted)),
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
		appearance.placeColours = FlagOr(saved, "place_colours", appearance.placeColours);
		appearance.lightTheme = FlagOr(saved, "light_theme", appearance.lightTheme);
	}

	void GUI_RedSquirrelSettings::SaveAppearance()
	{
		if (appearanceFile.empty())
			return;
		const std::string updated = Overrides::Update(ReadText(appearanceFile), {
			{ "follow_host_accent", Flag(appearance.followHostAccent) },
			{ "show_mascot", Flag(appearance.showMascot) },
			{ "reduce_motion", Flag(appearance.reduceMotion) },
			{ "place_colours", Flag(appearance.placeColours) },
			{ "light_theme", Flag(appearance.lightTheme) } });
		std::ofstream file(appearanceFile, std::ios::trunc);
		file << updated;
		if (!file)
			lastMessage = "Could not save " + appearanceFile.string();
	}

	void GUI_RedSquirrelSettings::DrawLocalModel(const RedSquirrelTheme& theme)
	{
		const auto copy = [](auto& target, const std::string& text) { std::snprintf(target.data(), target.size(), "%s", text.c_str()); };
		if (!localModel.loaded)
		{
			const Json saved = bridge.LocalModelSettingsJson();
			copy(localModel.program, saved.value("program", ""));
			copy(localModel.model, saved.value("model", ""));
			localModel.useGpu = saved.value("use_gpu", true);
			localModel.context = saved.value("context", 8192);
			localModel.threads = saved.value("threads", 0);
			localModel.port = saved.value("port", 8080);
			copy(localModel.sha256, saved.value("sha256", ""));
			localModel.loaded = true;
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"A model on this PC, through llama.cpp's llama-server. Build it with tools/local-models; the model file is yours to add.");
		ImGui::Spacing();
		bool changed = false;
		changed |= ImGui::InputTextWithHint("llama-server", "...\\RedSquirrel\\llama\\cuda\\llama-server.exe", localModel.program.data(), localModel.program.size());
		changed |= ImGui::InputTextWithHint("Model file", "...\\models\\Phi-4-mini-instruct-Q4_K_M.gguf", localModel.model.data(), localModel.model.size());
		if (ImGui::RadioButton("Graphics card (all layers)", localModel.useGpu))
		{
			localModel.useGpu = true;
			changed = true;
		}
		ImGui::SameLine();
		if (ImGui::RadioButton("Processor only", !localModel.useGpu))
		{
			localModel.useGpu = false;
			changed = true;
		}
		if (!localModel.useGpu)
		{
			changed |= ImGui::InputInt("Threads", &localModel.threads);
			ImGui::SameLine();
			TextDisabledWrapped("0 = performance cores (%d here)%s", RecommendedThreads(), CpuHasAvx2() ? "" : "; no AVX2 on this CPU");
		}
		changed |= ImGui::InputInt("Context (tokens)", &localModel.context, 1024);
		changed |= ImGui::InputInt("Port", &localModel.port);
		changed |= ImGui::InputTextWithHint("SHA-256", "optional: the model must have this hash", localModel.sha256.data(), localModel.sha256.size());
		if (changed)
			bridge.SaveLocalModelSettings({ { "program", std::string(localModel.program.data()) }, { "model", std::string(localModel.model.data()) },
				{ "use_gpu", localModel.useGpu }, { "context", localModel.context }, { "threads", localModel.threads }, { "port", localModel.port },
				{ "sha256", std::string(localModel.sha256.data()) } });

		ImGui::Spacing();
		const LocalModelServer::Status state = bridge.LocalModelState();
		ImGui::Text("Status: %s", LocalModelStatusName(state));
		ImGui::SameLine();
		ImGui::BeginDisabled(state == LocalModelServer::Status::Starting);
		if (state == LocalModelServer::Status::Running ? ImGui::Button(ICON_FA_STOP "  Stop") : ImGui::Button(ICON_FA_PLAY "  Start"))
		{
			if (state == LocalModelServer::Status::Running)
				bridge.StopLocalModel();
			else
			{
				localModelMessage = "Loading the model...";
				bridge.StartLocalModel();
			}
		}
		ImGui::EndDisabled();
		if (state == LocalModelServer::Status::Running)
		{
			ImGui::SameLine();
			if (ImGui::Button(ICON_FA_PLUS "  Add to models"))
			{
				ProviderEdit edit;
				std::snprintf(edit.name.data(), edit.name.size(), "Local");
				edit.kind = 1;   // chat completions
				copy(edit.baseUrl, bridge.LocalModelAddress());
				copy(edit.model, "local");
				edit.tools = false;   // small models call tools badly; they answer from the context
				edits.push_back(edit);
				editsChanged = true;
				localModelMessage = "Added to Models; save it there.";
			}
		}
		if (!localModelMessage.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", localModelMessage.c_str());

		ImGui::Separator();
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"A local model makes a good Small model (Models, at the top): it is fast and costs nothing.");
	}

	// What the models cost this week, from the activity log every run writes: per day, and per client (the chat, rs, MCP).
	void GUI_RedSquirrelSettings::DrawUsage(const RedSquirrelTheme& theme)
	{
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"Tokens this week, so the small model's summaries and the agents' runs are never a surprise.");
		if (!usageRead || ImGui::Button(ICON_FA_ARROWS_ROTATE "  Read again"))
		{
			usageRead = true;
			usageDays.clear();
			usageByClient.clear();
			const std::filesystem::path folder = bridge.Session().ActivityFolder();
			std::map<std::string, UsageDay> byDay;
			std::map<std::string, long long> byClient;
			if (!folder.empty())
				for (const Json& entry : ReadActivity(folder, { 7, "", 100000 }))
				{
					const Json tokens = entry.value("tokens", Json::object());
					const long long input = tokens.value("input", 0LL);
					const long long output = tokens.value("output", 0LL);
					if (input == 0 && output == 0)
						continue;
					const std::string time = entry.value("time", "");
					UsageDay& day = byDay[time.substr(0, (std::min)(time.size(), std::size_t(10)))];
					day.day = time.substr(0, (std::min)(time.size(), std::size_t(10)));
					day.input += input;
					day.output += output;
					day.cacheRead += tokens.value("cacheRead", 0LL);
					++day.runs;
					std::string client = entry.value("client", "");
					client = client.substr(0, client.find(':'));
					byClient[client.empty() ? "other" : client] += input + output;
				}
			for (auto& [key, day] : byDay)
				usageDays.push_back(day);
			for (auto& [client, total] : byClient)
				usageByClient.emplace_back(client, total);
			std::sort(usageByClient.begin(), usageByClient.end(), [](const auto& left, const auto& right) { return left.second > right.second; });
		}
		ImGui::Spacing();
		if (usageDays.empty())
		{
			TextColoredWrapped(muted, "No model runs this week. Chats, rs and MCP runs show here once a model answers.");
			return;
		}
		long long input = 0;
		long long output = 0;
		long long cached = 0;
		long long most = 1;
		int runs = 0;
		for (const UsageDay& day : usageDays)
		{
			input += day.input;
			output += day.output;
			cached += day.cacheRead;
			runs += day.runs;
			most = (std::max)(most, day.input + day.output);
		}
		const auto thousands = [](long long value) { return value >= 10000 ? std::to_string(value / 1000) + "k" : std::to_string(value); };
		ImGui::Text("%s in · %s out · %s read from the cache · %d runs", thousands(input).c_str(), thousands(output).c_str(),
			thousands(cached).c_str(), runs);
		ImGui::Spacing();
		// One bar per day: input and output together, the longest day full width.
		const float barWidth = (std::min)(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(200.0f), theme.metrics.Scaled(520.0f));
		for (const UsageDay& day : usageDays)
		{
			TextColoredWrapped(muted, "%s", day.day.c_str());
			ImGui::SameLine(theme.metrics.Scaled(110.0f));
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float height = ImGui::GetTextLineHeight();
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(origin, ImVec2(origin.x + barWidth, origin.y + height), ToU32(theme.Get(Token::Surface2)), theme.metrics.Scaled(4.0f));
			const float filled = barWidth * static_cast<float>(day.input + day.output) / static_cast<float>(most);
			drawList->AddRectFilled(origin, ImVec2(origin.x + (std::max)(filled, 2.0f), origin.y + height), ToU32(theme.Get(Token::Accent)),
				theme.metrics.Scaled(4.0f));
			ImGui::Dummy(ImVec2(barWidth, height));
			ImGui::SameLine();
			TextColoredWrapped(muted, "%s · %d runs", thousands(day.input + day.output).c_str(), day.runs);
		}
		ImGui::Spacing();
		SectionTitle(theme, "By where it ran");
		for (const auto& [client, total] : usageByClient)
		{
			ImGui::TextUnformatted(client == "chat" ? "This app's chat" : client == "cli" ? "rs (command line)" : client == "mcp" ? "MCP clients" : client.c_str());
			ImGui::SameLine(theme.metrics.Scaled(220.0f));
			TextColoredWrapped(muted, "%s tokens", thousands(total).c_str());
		}
		ImGui::Spacing();
		TextColoredWrapped(muted, "Per part (Small, Standard, Strong) once runs record which model played it.");
	}

	void GUI_RedSquirrelSettings::DrawChanges(const RedSquirrelTheme& theme)
	{
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Where an approved change goes. Files you are editing are never touched.");
		ImGui::Spacing();
		const bool inWorkingTree = bridge.ApplyMode() == "working_tree";
		const float gap = theme.metrics.Space(3);
		const float available = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(760.0f));
		const bool sideBySide = available > theme.metrics.Scaled(520.0f);
		const float cardWidth = sideBySide ? (available - gap) * 0.5f : available;
		const auto pair = [&](const char* id, const char* firstTitle, const char* firstText, const char* secondTitle, const char* secondText,
			bool secondChosen, const std::function<void(bool)>& choose)
		{
			ImGui::PushID(id);
			if (ChoiceCard(theme, "##first", firstTitle, firstText, !secondChosen, cardWidth))
				choose(false);
			if (sideBySide)
				ImGui::SameLine(0.0f, gap);
			if (ChoiceCard(theme, "##second", secondTitle, secondText, secondChosen, cardWidth))
				choose(true);
			ImGui::PopID();
		};
		SectionTitle(theme, "Approved changes go");
		pair("##apply", "On their own branch",
			"Each change is one commit on an llmgen/ branch. Your checkout is never touched; Undo and Redo move that branch.",
			"Uncommitted, on my branch", "The files change in your checkout, for Visual Studio's Git Changes. You commit or undo them there.",
			inWorkingTree, [this](bool second) { bridge.SetApplyMode(second ? "working_tree" : "commit"); });

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
		SectionTitle(theme, "Activity log");
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "What was run, by whom, and the outcome. Personal; 'rs log' reads it.");
		ImGui::Spacing();
		const bool full = bridge.LogDetail() == "full";
		pair("##log", "Summary", "Commands and runs with shortened arguments; no code, no answers.",
			"Full", "Also whole arguments and answers, which hold code. Sealed so only you on this PC can read them.",
			full, [this](bool second) { bridge.SetLogDetail(second ? "full" : "summary"); });
	}

	void GUI_RedSquirrelSettings::DrawAppearance(const RedSquirrelTheme& theme)
	{
		static const char* const kThemes[] = { "Dark", "Light" };
		int chosen = appearance.lightTheme ? 1 : 0;
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Colours");
		ImGui::SameLine(theme.metrics.Scaled(160.0f));
		bool changed = SegmentedControl(theme, "##theme", kThemes, 2, &chosen);
		if (changed)
			appearance.lightTheme = chosen == 1;
		TextDisabledWrapped("Inside a host (APACE), its own colours are used.");
		changed |= SwitchRow(theme, "##hostAccent", "Use the host's accent colour", "Inside APACE, buttons and capsules take its colour.", &appearance.followHostAccent);
		changed |= SwitchRow(theme, "##mascot", "Show the red squirrel", "The companion in the side bar and on Home.", &appearance.showMascot);
		changed |= SwitchRow(theme, "##motion", "Reduce motion", "The squirrel and the capsules keep still; nothing glides.", &appearance.reduceMotion);
		changed |= SwitchRow(theme, "##placeColours", "A colour for each place", "Atlas teal, PR violet, Memory amber, Flows green; Home and the chat keep "
			"the squirrel's copper. Off: copper everywhere.", &appearance.placeColours);
		if (changed)
			SaveAppearance();
	}
}
