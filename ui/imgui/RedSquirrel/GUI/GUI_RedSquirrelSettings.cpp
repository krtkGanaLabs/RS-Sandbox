#include "GUI_RedSquirrelSettings.h"
#include "RedSquirrelUiBackground.h"
#include "RedSquirrelVersion.h"
#include "RedSquirrelBuildInfo.h"
#include "RedSquirrelProcess.h"

#include <iterator>

#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelIcons.h"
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
#include "GUI_RedSquirrelGreyed.h"
#include "RedSquirrelLog.h"
#include "GUI_RedSquirrelReviewKit.h"
#include "RedSquirrelActivityLog.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelAgentMcpServer.h"
#include "RedSquirrelLibrary.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelSecretStore.h"
#include "RedSquirrelShare.h"
#include "RedSquirrelUserData.h"
#include "RSCore.h"
#include "RedSquirrelIndexPack.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelAnswerEval.h"
#include "RedSquirrelLocalModelManager.h"
#include "RedSquirrelFolderPicker.h"
#include "RedSquirrelProcess.h"

#include <ctime>
#include <thread>
#include <utility>

namespace redsquirrel
{
	namespace
	{
		// A small icon in a tone, on the line the next wrapped text continues.
		void LeadIcon(const RedSquirrelTheme& theme, const char* icon, Token tone)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(tone)));
			ImGui::TextUnformatted(icon);
			ImGui::PopStyleColor();
			ImGui::SameLine(0.0f, theme.metrics.Space(2));
		}

		// The icon of a status colour: green ok, red failed, amber warning, anything else a note.
		const char* StatusIcon(Token tone)
		{
			return (tone == Token::Success ? icons::Ok : tone == Token::Error ? icons::Failed : tone == Token::Warning ? icons::Warning : icons::Note);
		}
	}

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
			if (auto saved = SecretStore::Load(provider.apiKeyEnv))
			{
				bridge.SetApiKey(provider.apiKeyEnv, *saved);
				std::fill(saved->begin(), saved->end(), '\0');
			}
		}
		savedKeysHandedOver = true;
		bridge.GetProviders();   // refresh the "key present" flags
	}

	// An answer with a field of the wrong type (a null name, a number for a text) makes nlohmann throw; on the UI thread
	// that ends the program. The page keeps what it had and the log says which answer it was.
	void GUI_RedSquirrelSettings::OnEvent(const Event& event)
	{
		try
		{
			HandleEvent(event);
		}
		catch (const std::exception& problem)
		{
			Log(LogLevel::Error, std::string("Settings: could not read an answer (event ") + std::to_string(static_cast<int>(event.type)) + "): " + problem.what());
		}
		catch (...)
		{
			Log(LogLevel::Error, "Settings: could not read an answer (event " + std::to_string(static_cast<int>(event.type)) + ")");
		}
	}

	void GUI_RedSquirrelSettings::HandleEvent(const Event& event)
	{
		if (event.type == EventType::Providers || event.type == EventType::SaveProviders)
			Log(LogLevel::Info, std::string("Settings: ") + (event.type == EventType::Providers ? "providers loaded" : "providers saved") + (event.ok ? "" : " (failed: " + event.error + ")"));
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
			if (!ImGui::IsWindowDocked())
			{
				// Floating, it stays beside a drawer on the right (Activity, Guide me) instead of under it: moved left,
				// and made narrower only when it is wider than the room that is left.
				const ImGuiViewport* viewport = ImGui::GetMainViewport();
				const float workRight = viewport->WorkPos.x + viewport->WorkSize.x;
				const ImVec2 windowAt = ImGui::GetWindowPos();
				const ImVec2 windowSize = ImGui::GetWindowSize();
				if (windowAt.x + windowSize.x > workRight + 0.5f)
				{
					const float fitted = (std::min)(windowSize.x, viewport->WorkSize.x);
					ImGui::SetWindowSize(ImVec2(fitted, windowSize.y));
					ImGui::SetWindowPos(ImVec2((std::max)(viewport->WorkPos.x, workRight - fitted), windowAt.y));
				}
			}
			// Sections on the left, the chosen one on the right: like a settings page, not a strip of tabs. Mode comes
			// first; offline, the model pages are not listed at all.
			static const char* const kSections[] = { "Models", "Connections and keys", "Local model", "Changes", "Appearance", "Usage", "Mode & Git",
				"Performance", "Your data", "Agents", "Run APACE", "About" };
			static const int kOrder[] = { kModeSection, 0, kConnectionsSection, 2, kAgentsSection, kRunApaceSection, kPerformanceSection, 3, 5, 4, kDataSection, kAboutSection };
			// Connections hold Azure DevOps and the libraries too, so they stay listed offline; only the model pages go.
			const auto listed = [](int index) { return ((index != 0 && index != 2) || RedSquirrelCapabilities::ModelSettings()); };
			if (!listed(section))
				section = kModeSection;
			const float listWidth = theme.metrics.Scaled(180.0f);
			const float footer = lastMessage.empty() ? 0.0f : ImGui::GetTextLineHeightWithSpacing();
			if (ImGui::BeginChild("##settingsSections", ImVec2(listWidth, -footer)))
			{
				for (const int index : kOrder)
				{
					if (!listed(index))
						continue;
					ImGui::PushID(index);
					// The name in the id too, so a script can pick a page by what it reads.
					const std::string rowId = std::string(kSections[index]) + "##section";
					if (NavRow(theme, rowId.c_str(), nullptr, kSections[index], nullptr, section == index))
					{
						static const char* const kPageNames[] = { "models", "connections", "local_model", "changes", "appearance", "usage", "mode", "performance", "data", "agents", "run_apace", "about" };
						ChooseVia(uiCall, "settings.open", { { "page", kPageNames[index] } }, [&] { section = index; });
					}
					ImGui::PopID();
				}
			}
			ImGui::EndChild();
			ImGui::SameLine(0.0f, theme.metrics.Space(4));
			if (ImGui::BeginChild("##settingsPage", ImVec2(0.0f, -footer)))
			{
				{
					static const char* const kIcons[] = { ICON_FA_MICROCHIP, ICON_FA_KEY, ICON_FA_BOX_OPEN, ICON_FA_LIST_CHECK, ICON_FA_PALETTE, ICON_FA_CHART_LINE,
						ICON_FA_CODE_BRANCH, ICON_FA_GAUGE_HIGH, ICON_FA_DATABASE, ICON_FA_ROBOT, ICON_FA_PLAY, ICON_FA_CIRCLE_INFO };
					static const char* const kLines[] = { "Which models answer, and whether each is reachable from here.", "Azure DevOps, libraries and the keys they use.",
						"A model that runs on this PC.", "What an approved change may do, and the log of it.", "Theme and colours.", "What the models were used for, and what it cost.",
						"Whether RedSquirrel may use models, and how it reads git.", "How much of this PC background work may use.", "What RedSquirrel keeps on this PC, and packs to share.", "Let an outside agent work through RedSquirrel: the packet, the job's tools and the result.",
						"Start the APACE program from here and watch its output; and whether scripts may run at all.",
						"The version, what this build can do, and that RedSquirrel listens on no port." };
					PageHeader(theme, kIcons[section], kSections[section], kLines[section]);
				}
				ImGui::PushTextWrapPos(0.0f);   // explanations wrap at the page edge
				// The model pages stay listed; when the feature table says no they are greyed under a line with the reason.
				const auto modelPage = [&](auto drawPage)
				{
					const FeatureState modelSettings = RedSquirrelCapabilities::Check(Feature::ModelSettings);
					if (!modelSettings.allowed)
						TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", modelSettings.reason);
					BeginGreyed(modelSettings);
					drawPage();
					ImGui::EndDisabled();
				};
				switch (section)
				{
				case 0: modelPage([&] { DrawModels(theme); }); break;
				case kConnectionsSection: DrawConnections(theme); break;
				case kPerformanceSection: DrawPerformance(theme); break;
				case 2: modelPage([&] { DrawLocalModel(theme); }); break;
				case 3: DrawChanges(theme); break;
				case 5: DrawUsage(theme); break;
				case kModeSection: DrawMode(theme); break;
				case kDataSection: DrawData(theme); break;
				case kAgentsSection: DrawAgents(theme); break;
				case kRunApaceSection: DrawRunApace(theme); break;
				case kAboutSection: DrawAbout(theme); break;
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

	std::string GUI_RedSquirrelSettings::AboutText() const
	{
		return BuildFeaturesText(RedSquirrelCapabilities::Name(RedSquirrelCapabilities::Mode()), ScriptsAllowed());
	}

	// The version and the build features: what an IT check reads. The same text `rs about` prints.
	void GUI_RedSquirrelSettings::DrawAbout(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		ImGui::Text("RedSquirrel %s", kRedSquirrelVersion);
		ImGui::Spacing();
		std::istringstream lines(AboutText());
		std::string line;
		while (std::getline(lines, line))
		{
			if (line == "Build features")
				ImGui::TextUnformatted(line.c_str());
			else
				TextColoredWrapped(secondary, "%s", line.c_str());
		}
	}

	// Offline or connected: what RedSquirrel may do, and what each choice shows.
	void GUI_RedSquirrelSettings::DrawMode(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(secondary, "Everything that needs a model or a remote provider stays visible but is switched off here. Git, Azure DevOps and the index work as before.");
		if (const FeatureState chat = RedSquirrelCapabilities::Check(Feature::Chat); !chat.allowed)
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", chat.reason);
		ImGui::Spacing();
		static const char* const kModes[] = { "Offline", "Connected" };
		int mode = RedSquirrelCapabilities::Mode() == ModelMode::Connected ? 1 : 0;
		ImGui::BeginDisabled(true);   // Connected comes later
		if (SegmentedControl(theme, "##modelMode", kModes, 2, &mode))
		{
			RedSquirrelCapabilities::SetMode(mode == 1 ? ModelMode::Connected : ModelMode::Offline);
			bridge.ApplyModelMode();
		}
		ImGui::EndDisabled();   // the switch stays disabled
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
		{
			if (!RedSquirrelCapabilities::Check(Feature::Chat).allowed)
				ImGui::SetTooltip("%s", RedSquirrelCapabilities::Check(Feature::Chat).reason);
			else
				ImGui::SetTooltip("Connected mode comes in a later build; this one runs offline.");
		}
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
		const auto list = [&](const char* title, Token tone, std::initializer_list<const char*> lines)
		{
			LeadIcon(theme, tone == Token::Success ? icons::Locked : icons::Connection, tone);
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
			"Copy to agent: the question with what RedSquirrel found, for any agent or a colleague",
			"rs and rs mcp: Claude or Copilot ask RedSquirrel, RedSquirrel asks no model" });
		list("Connected adds", Token::Accent, {
			"The chat, with its playbooks (Ask, Build, Auto), approvals, Undo and Redo",
			"Playbooks with a model step, and the run traces",
			"Settings for models, keys and the local model" });
		ImGui::Separator();
		ImGui::Spacing();
		LeadIcon(theme, icons::Branch, Token::TextMuted);
		ImGui::TextUnformatted("Git");
LeadIcon(theme, icons::Note, Token::TextMuted);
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
			bool showLabs = RedSquirrelCapabilities::Setting("show_labs") == "yes";
			if (SwitchRow(theme, "##showLabs", "Show Labs pages", "Walkthrough and Wiki in Code: early pages, still changing.", &showLabs))
				RedSquirrelCapabilities::SetSetting("show_labs", showLabs ? "yes" : "no");
		}
		ImGui::EndChild();
	}

	namespace
	{
		const char* ApacePhaseName(ApaceRunner::Phase phase)
		{
			switch (phase)
			{
			case ApaceRunner::Phase::Starting: return "starting";
			case ApaceRunner::Phase::Running: return "running";
			case ApaceRunner::Phase::Exited: return "exited";
			case ApaceRunner::Phase::Stopped: return "stopped";
			case ApaceRunner::Phase::Failed: return "failed";
			default: return "idle";
			}
		}
	}

	void GUI_RedSquirrelSettings::SetApaceProgram(const std::string& path)
	{
		std::snprintf(apaceProgram.data(), apaceProgram.size(), "%s", path.c_str());
		RedSquirrelCapabilities::SetSetting("apace_program", path);
		apaceLoaded = true;
	}

	std::string GUI_RedSquirrelSettings::ApaceProgram() const
	{
		return (apaceLoaded ? std::string(apaceProgram.data()) : RedSquirrelCapabilities::Setting("apace_program"));
	}

	std::string GUI_RedSquirrelSettings::StartApace()
	{
		if (apaceRunner->Active() || apaceNotice->requested.load())
			return "APACE is already running; stop it first.";
		{
			std::scoped_lock lock(apaceNotice->mutex);
			apaceNotice->text.clear();
		}
		apaceNotice->requested = true;
		const std::string program = ApaceProgram();
		ApaceRunner::RunOptions options;
		options.remoteControl = ApaceRunner::LinkBuiltIn();
#ifdef REDSQUIRREL_WITH_APACE_LINK
		options.remoteControlPort = GUI_RedSquirrelApaceLink::Instance().Port();   // APACE listens where the link asks
#endif
		UiBackground::Instance().Post([runner = apaceRunner, notice = apaceNotice, program, options]() mutable
		{
			options.workspace = RedSquirrelCapabilities::Setting("apace_workspace");   // a file: read here, off the UI thread
			std::string error;
			runner->Run(program, options, error);
			{
				std::scoped_lock lock(notice->mutex);
				notice->text = error;
			}
			notice->requested = false;
		});
		return {};
	}

	Json GUI_RedSquirrelSettings::ApaceStateJson() const
	{
		const ApaceRunner::Snapshot now = apaceRunner->State();
		Json state = { { "apace_status", ApacePhaseName(now.phase) }, { "apace_exit", now.phase == ApaceRunner::Phase::Exited ? std::to_string(now.exitCode) : std::string("none") },
			{ "scripts_allowed", ScriptsAllowed() ? "yes" : "no" }, { "script_step", ScriptsAllowed() ? "available" : "greyed" },
			{ "apace_workspace", apaceWorkspace[0] == '\0' ? "default" : "set" } };
#ifdef REDSQUIRREL_WITH_APACE_LINK
		state.update(GUI_RedSquirrelApaceLink::Instance().StateJson());   // apace_link_ready, apace_link_simulation, apace_process_<name>, ...
#endif
		return state;
	}

	// Settings > Run APACE. Only this one program can be started: an existing .exe, no arguments, no shell. Start and Stop are
	// posted to UiBackground (the runner checks the disk and owns the process on its own thread); this page only draws.
	void GUI_RedSquirrelSettings::DrawRunApace(const RedSquirrelTheme& theme)
	{
		if (!apaceLoaded && !apaceLoading)
		{
			// The two fields come from the settings file: read in the background, filled in on the UI thread.
			apaceLoading = true;
			UiBackground::Instance().Post([this]
			{
				const std::string program = RedSquirrelCapabilities::Setting("apace_program");
				const std::string workspace = RedSquirrelCapabilities::Setting("apace_workspace");
				UiBackground::Instance().ToUi([this, program, workspace]
				{
					if (!apaceLoaded)   // not when a path was set meanwhile
					{
						std::snprintf(apaceProgram.data(), apaceProgram.size(), "%s", program.c_str());
						std::snprintf(apaceWorkspace.data(), apaceWorkspace.size(), "%s", workspace.c_str());
						apaceLoaded = true;
					}
					apaceLoading = false;
				});
			});
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"Starts the APACE program named here, as it is: no command line, no shell. Its output shows below; Stop ends it.");
		ImGui::Spacing();
		if (ImGui::InputTextWithHint("APACE program", "C:\\...\\APACE.exe", apaceProgram.data(), apaceProgram.size()))
			RedSquirrelCapabilities::SetSetting("apace_program", apaceProgram.data());
		if (HasFolderPicker())
		{
			ImGui::SameLine();
			if (MotionButton(ICON_FA_FOLDER_OPEN "  Browse##apaceBrowse"))
				if (const std::optional<std::string> picked = PickFile("Choose the APACE program", "exe"))
					SetApaceProgram(*picked);
		}

		// The folder it runs in. Empty: the program's own folder, as it always was.
		if (ImGui::InputTextWithHint("APACE workspace folder", "empty = the program's own folder", apaceWorkspace.data(), apaceWorkspace.size()))
			RedSquirrelCapabilities::SetSetting("apace_workspace", apaceWorkspace.data());

		// A folder beside the program that looks like its workspace is never used silently: this card asks once, and the
		// answer goes into the field above. The lookup reads the disk, so it runs in the background.
		if (apaceLoaded)
		{
			const std::string program = apaceProgram.data();
			std::string suggested;
			bool lookedUp = false;
			{
				std::scoped_lock lock(apaceSuggestion->mutex);
				lookedUp = (apaceSuggestion->program == program);
				suggested = lookedUp ? apaceSuggestion->folder : std::string();
			}
			if (!lookedUp && !apaceSuggestion->pending.exchange(true))
				UiBackground::Instance().Post([suggestion = apaceSuggestion, program]
				{
					const std::string folder = ApaceRunner::SuggestedWorkspace(program);
					{
						std::scoped_lock lock(suggestion->mutex);
						suggestion->program = program;
						suggestion->folder = folder;
					}
					suggestion->pending = false;
				});
			if (!suggested.empty() && apaceWorkspace[0] == '\0')
			{
				BeginCard(theme);
				TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "Found %s. Use it as the working folder?", suggested.c_str());
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Until you choose, the program runs in its own folder, as before.");
				if (MotionButton("Use it##apaceWorkspaceUse"))
				{
					std::snprintf(apaceWorkspace.data(), apaceWorkspace.size(), "%s", suggested.c_str());
					RedSquirrelCapabilities::SetSetting("apace_workspace", apaceWorkspace.data());
				}
				ImGui::SameLine();
				if (MotionButton("Keep as is##apaceWorkspaceKeep"))
				{
					// The program's own folder, written out: the choice is kept and the card does not come back.
					std::snprintf(apaceWorkspace.data(), apaceWorkspace.size(), "%s", ApaceRunner::DefaultWorkspace(program).c_str());
					RedSquirrelCapabilities::SetSetting("apace_workspace", apaceWorkspace.data());
				}
				EndCard(theme);
			}
		}
#ifdef REDSQUIRREL_WITH_APACE_LINK
		// The port APACE's remote control listens on, on this PC only (127.0.0.1). Applied when the field is left.
		ImGui::SetNextItemWidth(theme.metrics.Scaled(120.0f));
		ImGui::InputTextWithHint("APACE link port", std::to_string(GUI_RedSquirrelApaceLink::Instance().Port()).c_str(), apacePort.data(), apacePort.size(), ImGuiInputTextFlags_CharsDecimal);
		if (ImGui::IsItemDeactivatedAfterEdit())
		{
			const int port = std::atoi(apacePort.data());
			if (port >= 1 && port <= 65535)
			{
				RedSquirrelCapabilities::SetSetting("apace_port", std::to_string(port));
				GUI_RedSquirrelApaceLink::Instance().UsePort(port);
			}
			apacePort[0] = '\0';   // the hint shows the port in use
		}
#endif

		// The runner's report, copied again only when it says something changed.
		const unsigned long long revision = apaceRunner->Revision();
		const bool changed = (revision != apaceShownRevision);
		if (changed)
		{
			apaceShown = apaceRunner->State();
			apaceShownRevision = apaceShown.revision;
		}
		const ApaceRunner::Snapshot& now = apaceShown;
		const bool active = (now.phase == ApaceRunner::Phase::Starting || now.phase == ApaceRunner::Phase::Running);
		const bool waiting = apaceNotice->requested.load();
		ImGui::BeginDisabled(active || waiting);
		if (MotionButton(ICON_FA_PLAY "  Run##apaceRun"))
		{
			StartApace();
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!active);
		if (MotionButton(ICON_FA_STOP "  Stop##apaceStop"))
			UiBackground::Instance().Post([runner = apaceRunner] { runner->Stop(); });
		ImGui::EndDisabled();
		ImGui::SameLine();
		std::string status = "Not running";
		Token tone = Token::TextMuted;
		switch (now.phase)
		{
		case ApaceRunner::Phase::Starting: status = "Starting..."; break;
		case ApaceRunner::Phase::Running:
			status = "Running";
			tone = Token::Success;
#ifdef REDSQUIRREL_WITH_APACE_LINK
			if (GUI_RedSquirrelApaceLink::Instance().Service().Snapshot()->reachable)
				status = "Running, remote control listening on port " + std::to_string(GUI_RedSquirrelApaceLink::Instance().Port());
#endif
			break;
		case ApaceRunner::Phase::Exited:
			status = "Exited with code " + std::to_string(now.exitCode);
			tone = (now.exitCode == 0 ? Token::TextMuted : Token::Warning);
			break;
		case ApaceRunner::Phase::Stopped: status = "Stopped"; break;
		case ApaceRunner::Phase::Failed: status = "Could not start"; tone = Token::Error; break;
		default: break;
		}
		TextColoredWrapped(ToVec4(theme.Get(tone)), "Status: %s", status.c_str());
		std::string refusal;
		{
			std::scoped_lock lock(apaceNotice->mutex);
			refusal = apaceNotice->text;
		}
		if (now.phase == ApaceRunner::Phase::Failed && !now.message.empty())
			refusal = now.message;
		if (!refusal.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", refusal.c_str());

		// The log: the last lines of its output.
		ImGui::Spacing();
		ImGui::TextUnformatted("Output");
		if (ImGui::BeginChild("##apaceLog", ImVec2(0.0f, theme.metrics.Scaled(220.0f)), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar))
		{
			if (apaceShown.tail.empty())
				ImGui::TextDisabled("%s", active ? "No output yet." : "Nothing has run.");
			for (const std::string& line : apaceShown.tail)
				ImGui::TextUnformatted(line.c_str());
			if (changed && apaceStickToEnd)
				ImGui::SetScrollHereY(1.0f);
			apaceStickToEnd = (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 2.0f);
		}
		ImGui::EndChild();
#ifdef REDSQUIRREL_WITH_APACE_LINK
		GUI_RedSquirrelApaceLink::Instance().DrawPage(theme);   // connection, axes, processes and nodes, command log
#endif

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		bool allowScripts = (RedSquirrelCapabilities::Setting("allow_scripts") == "yes");
		if (SwitchRow(theme, "##allowScripts", "Allow scripts",
			"Off (the default): the playbook step Run script refuses and is greyed, and nothing starts PowerShell, cmd or a shell script. On: it runs after a person approves it in the playbook.", &allowScripts))
			RedSquirrelCapabilities::SetSetting("allow_scripts", allowScripts ? "yes" : "no");
	}

	void GUI_RedSquirrelSettings::DrawModels(const RedSquirrelTheme& theme)
	{
		// Work asks for a size of model, not a vendor: which model plays each part.
LeadIcon(theme, icons::Tip, Token::TextMuted);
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
			if (MotionSelectable("nothing (rules only)", small.empty()))
				bridge.SetQuickModel("");
			for (const ProviderRow& provider : providers)
				if (MotionSelectable(provider.name.c_str(), provider.name == small))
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
				if (MotionSelectable(edits[index].name.data(), index == 0) && index > 0)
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
			if (MotionSelectable("same as Standard", strong.empty()))
				bridge.SetStrongModel("");
			for (const ProviderRow& provider : providers)
				if (MotionSelectable(provider.name.c_str(), provider.name == strong))
					bridge.SetStrongModel(provider.name);
			ImGui::EndCombo();
		}
		ImGui::SameLine();
		TextDisabledWrapped("the Build playbook plans with it");
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Scaled(10.0f)));
		ImGui::Separator();
		ImGui::Spacing();

LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"The models the chat can use; the first is the default. Claude (Messages API), or any server that speaks "
			"chat completions (Copilot-style endpoints, a local llama.cpp server). Keys go in Connections and keys.");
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
		if (MotionButton(ICON_FA_PLUS "  Add model"))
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
		if (MotionButton(ICON_FA_FLOPPY_DISK "  Save"))
			SaveModels();
		ImGui::SameLine();
		if (MotionButton("Undo changes"))
		{
			editsChanged = false;
			bridge.GetProviders();   // reloads the saved list into the table
		}
		ImGui::EndDisabled();

		// Connections: is each model reachable from here, at a glance.
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(3)));
		if (BeginSectionCard(theme, "##connections", "Connections", {}, icons::Connection))
		{
			const auto dotRow = [&](Token tone, const std::string& text, const char* button, const std::function<void()>& press)
			{
				ImGui::AlignTextToFramePadding();
				TextColoredWrapped(ToVec4(theme.Get(tone)), "%s", StatusIcon(tone));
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
			const LocalModelManager::Status local = bridge.LocalModelState();
			const bool localOn = (local == LocalModelManager::Status::Ready || local == LocalModelManager::Status::Starting);
			dotRow(local == LocalModelManager::Status::Ready ? Token::Success : local == LocalModelManager::Status::Failed ? Token::Error : Token::TextMuted,
				std::string("Local model (llama-server) · ") + LocalModelManager::StatusName(local),
				localOn ? "Stop" : "Start",
				[this, localOn] { if (localOn) bridge.StopLocalModel(); else bridge.StartLocalModel(); });
			dotRow(Token::Warning, "Copilot and other agents · Copy to agent: a brief to paste, nothing sent from here", nullptr, nullptr);
		}
		EndSectionCard();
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

	namespace
	{
		// A setting's value, or its declared default while RSCore is not running.
		std::string SettingOrDefault(const std::string& key)
		{
			const std::string value = RedSquirrelCapabilities::Setting(key);
			if (!value.empty())
				return value;
			const SettingDefinition* definition = FindSetting(key);
			return (definition != nullptr ? definition->defaultValue : std::string());
		}

		// A row like SwitchRow: the title and a muted line on the left, the control at the right edge of a form
		// column. Returns the x where the control goes; FinishControlRow puts the cursor under the taller side.
		struct ControlRow
		{
			float left = 0.0f;
			float top = 0.0f;
			float bottom = 0.0f;
		};

		ControlRow BeginControlRow(const RedSquirrelTheme& theme, const char* title, const std::string& detail, float controlWidth)
		{
			ControlRow row;
			row.left = ImGui::GetCursorPosX();
			const float right = row.left + (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(620.0f));
			row.top = ImGui::GetCursorPosY();
			ImGui::PushTextWrapPos(right - controlWidth - theme.metrics.Space(4));
			ImGui::TextUnformatted(title);
			if (!detail.empty())
			{
				ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextSecondary)));
				ImGui::TextWrapped("%s", detail.c_str());
				ImGui::PopStyleColor();
			}
			ImGui::PopTextWrapPos();
			row.bottom = ImGui::GetCursorPosY();
			ImGui::SetCursorPos(ImVec2(right - controlWidth, row.top + (std::max)(0.0f, (row.bottom - row.top - ImGui::GetFrameHeight()) * 0.5f)));
			ImGui::SetNextItemWidth(controlWidth);
			return row;
		}

		void FinishControlRow(const ControlRow& row)
		{
			const float below = (std::max)(row.bottom, ImGui::GetCursorPosY());
			ImGui::SetCursorPos(ImVec2(row.left, below));
			ImGui::Dummy(ImVec2(0.0f, 0.0f));
			ImGui::Spacing();
		}

		// A choice row bound to one app setting: values as stored, labels as shown.
		void SettingChoiceRow(const RedSquirrelTheme& theme, const char* id, const char* title, const std::string& detail, const char* key,
			const std::vector<std::string>& values, const std::vector<std::string>& labels)
		{
			ImGui::PushID(id);
			const ControlRow row = BeginControlRow(theme, title, detail, theme.metrics.Scaled(170.0f));
			const std::string current = SettingOrDefault(key);
			const auto found = std::find(values.begin(), values.end(), current);
			const std::size_t chosen = found == values.end() ? 0 : static_cast<std::size_t>(found - values.begin());
			if (ImGui::BeginCombo("##choice", labels[chosen].c_str()))
			{
				for (std::size_t index = 0; index < values.size(); ++index)
					if (MotionSelectable(labels[index].c_str(), index == chosen))
						RedSquirrelCapabilities::SetSetting(key, values[index]);
				ImGui::EndCombo();
			}
			FinishControlRow(row);
			ImGui::PopID();
		}

		void SettingSwitchRow(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, const char* key,
			const char* onValue, const char* offValue)
		{
			bool value = SettingOrDefault(key) == onValue;
			if (SwitchRow(theme, id, title, detail, &value))
				RedSquirrelCapabilities::SetSetting(key, value ? onValue : offValue);
			ImGui::Spacing();
		}

		// A text field bound to one app setting, saved when the field is left.
		void SettingTextRow(const RedSquirrelTheme& theme, const char* id, const char* title, const char* detail, const char* key, const char* hint)
		{
			ImGui::PushID(id);
			ImGui::TextUnformatted(title);
			if (detail != nullptr && detail[0] != '\0')
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", detail);
			char buffer[200];
			std::snprintf(buffer, sizeof(buffer), "%s", RedSquirrelCapabilities::Setting(key).c_str());
			ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(420.0f)));
			// Saved as typed: the buffer is filled from the setting each frame, so it must never lag behind.
			if (ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer)))
				RedSquirrelCapabilities::SetSetting(key, buffer);
			ImGui::Spacing();
			ImGui::PopID();
		}
	}

	std::string GUI_RedSquirrelSettings::McpCommandLine() const
	{
		const std::string folder = (repositoryFolder ? repositoryFolder() : std::string());
		return AgentMcpCommandLine(AgentMcpProgramPath(), folder.empty() ? std::filesystem::path("<your repository folder>") : FromUtf8(folder), DefaultDataFolder());
	}

	// Agents: the MCP server for an outside agent (rs mcp-agent over stdio). Off until the switch is on; the command line shows either way.
	void GUI_RedSquirrelSettings::DrawAgents(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		BeginSectionCard(theme, "##mcpServer", "MCP server", {}, icons::Connection);
		TextColoredWrapped(secondary, "An outside agent (Claude Code, Copilot, any MCP client) can ask RedSquirrel for a packet, start a job and hand in a result.");
		TextDisabledWrapped("Same sandbox and journal as your own jobs (executor mcp in Jobs). It never pushes, runs no shell and opens no network port: the client starts the program below.");
		ImGui::Spacing();
		// Not in this build (REDSQUIRREL_WITH_MCP_SERVER off): everything stays visible, greyed, with the reason.
		const std::string notInBuild = McpBuildRefusal(McpServerInThisBuild());
		if (!notInBuild.empty())
		{
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", notInBuild.c_str());
			ImGui::Spacing();
		}
		ImGui::BeginDisabled(!notInBuild.empty());
		SettingSwitchRow(theme, "##mcpEnabled", "Let outside agents use RedSquirrel (MCP)",
			"Off: the program answers initialize and then refuses every tool, saying why.", "mcp_enabled", "on", "off");
		const bool enabled = (SettingOrDefault("mcp_enabled") == "on");
		ImGui::TextUnformatted(enabled ? "On: the command below serves the agent pipeline." : "Off: nothing is served until you switch it on.");
		ImGui::Spacing();
		ImGui::TextUnformatted("Command line for the MCP client");
		const std::string commandLine = McpCommandLine();
		TextColoredWrapped(ToVec4(theme.Get(enabled ? Token::Text : Token::TextMuted)), "%s", commandLine.c_str());
		if (ChipButton(theme, ICON_FA_COPY "  Copy command line"))
			ImGui::SetClipboardText(commandLine.c_str());
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copy the command the MCP client starts.");
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_COPY "  Copy config block"))
		{
			const std::string folder = (repositoryFolder ? repositoryFolder() : std::string());
			ImGui::SetClipboardText(AgentMcpConfigBlock(AgentMcpProgramPath(), folder.empty() ? std::filesystem::path("<your repository folder>") : FromUtf8(folder), DefaultDataFolder()).c_str());
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("Copy the mcpServers entry for the client's configuration.");
		ImGui::Spacing();
		ImGui::EndDisabled();
		TextDisabledWrapped("The config block is the mcpServers entry that goes into the client's MCP configuration (for Claude Code: .mcp.json).");
		EndSectionCard();
	}

	void GUI_RedSquirrelSettings::DrawData(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		UserDataStore& data = UserDataStore::Instance();
		const std::filesystem::path folder = data.IsOpen() ? data.Folder() : UserDataFolder();
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(secondary, "What you set and made is kept as JSON in this folder, so a crash, a log off or a new database loses none of it. "
			"Saved every 30 seconds and when RedSquirrel closes. Keys and tokens are never written: they stay in the SecretStore.");
		ImGui::Spacing();
		LeadIcon(theme, icons::Folder, Token::TextMuted);
		FittedText(ToUtf8(folder), ImGui::GetContentRegionAvail().x);   // a long path is cut with the whole path as its tooltip
		TextDisabledWrapped("%s", data.LastSaved().c_str());
		if (ChipButton(theme, ICON_FA_FOLDER_OPEN "  Open the folder"))
		{
			std::string failure;
			OpenWithSystem(folder, failure);
		}
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_FLOPPY_DISK "  Save now"))
		{
			dataNotice = "Saving ...";
			UiBackground::Instance().Post([this, &data]   // the files are flushed to the disk off the UI thread
			{
				const bool written = data.SaveAll();
				UiBackground::Instance().ToUi([this, written] { dataNotice = written ? "Saved." : "Could not write every file; the next autosave tries again."; });
			});
		}
		ImGui::Spacing();
		if (ImGui::BeginTable("##userDataFiles", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
		{
			for (const UserDataArea& area : UserDataAreas())
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(area.file.c_str());
				ImGui::TableNextColumn();
				TextDisabledWrapped("%s", area.description.c_str());
			}
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			ImGui::TextUnformatted("schema/");
			ImGui::TableNextColumn();
			TextDisabledWrapped("The schema of every file (index.json lists them); rs schema list and rs schema get <kind> print them.");
			ImGui::EndTable();
		}
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		ImGui::TextUnformatted("Export and import settings");
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(secondary, "Every setting with its value, as a settings JSON (rs schema get settings), for another PC or a fresh start. "
			"Export also copies, next to it, your playbook preset ratings and notes and the PR review checklist when you have them: "
			"send that folder with your feedback. No key or token goes into any file, and none is taken from one.");
		if (settingsFile[0] == '\0')
			std::snprintf(settingsFile.data(), settingsFile.size(), "%s", ToUtf8(DefaultDataFolder() / "Exports" / "settings.json").c_str());
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##settingsFile", "the full path of a settings JSON", settingsFile.data(), settingsFile.size());
		const std::filesystem::path file = FromUtf8(settingsFile.data());
		if (ChipButton(theme, ICON_FA_FILE_EXPORT "  Export settings"))
			ExportSettings(file);
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_FILE_IMPORT "  Import settings"))
			ImportSettings(file);
		if (!dataNotice.empty())
			TextColoredWrapped(ToVec4(theme.Get(dataNoticeWarns ? Token::Warning : Token::Success)), "%s", dataNotice.c_str());
		DrawPack(theme);
	}

	void GUI_RedSquirrelSettings::DrawPack(const RedSquirrelTheme& theme)
	{
		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		ImGui::TextUnformatted("Index pack for the team");
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "The open repository's index and Atlas texts in one file, with the "
			"commit it was built at. Importing checks it is the same repository, adds the Atlas texts you have none for and parses "
			"only the files that differ. No key, token, chat, memory or setting goes into it.");
		RedSquirrelCoreSession& open = bridge.Session();
		const std::string repositoryId = open.IsOpen() ? open.RepositoryId() : std::string();
		const bool repositoryOpen = !repositoryId.empty();
		if (!repositoryOpen)
			TextDisabledWrapped("Open a repository first. The file and the buttons below work as soon as it is open.");   // shown, not hidden: the section stays whole while the repository is still opening
		if (repositoryOpen && packFor != repositoryId)
		{
			packFor = repositoryId;
			const std::string name = ToUtf8(open.Root().filename());
			std::snprintf(packFile.data(), packFile.size(), "%s",
				ToUtf8(DefaultDataFolder() / "Exports" / ((name.empty() ? std::string("repository") : name) + ".rspack")).c_str());
		}
		ImGui::BeginDisabled(!repositoryOpen);
		ImGui::SetNextItemWidth(-1.0f);
		ImGui::InputTextWithHint("##packFile", "the full path of an .rspack file", packFile.data(), packFile.size());
		ImGui::EndDisabled();
		bool busy = false;
		std::string text;
		bool warns = false;
		std::string confirmText;
		{
			std::lock_guard<std::mutex> lock(packNotice->mutex);
			busy = packNotice->busy;
			text = packNotice->text;
			warns = packNotice->warns;
			confirmText = packNotice->confirmFile.empty() ? std::string() : packNotice->confirmText;
		}
		ImGui::BeginDisabled(busy || !repositoryOpen);   // visible while it waits; a click works once the repository is open and no pack job runs
		if (ChipButton(theme, ICON_FA_BOX_ARCHIVE "  Export pack"))
			ExportPack(FromUtf8(packFile.data()));
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_BOX_OPEN "  Import pack"))
			ImportPack(FromUtf8(packFile.data()));
		ImGui::EndDisabled();
		static int confirmFrames = 0;
		if (!confirmText.empty())
		{
			// A pack is trusted input: the person sees where it is from before anything of it is taken.
			if (BeginSectionCard(theme, "##packConfirm", "Import this pack?", {}, icons::Warning))
			{
				TextColoredWrapped(ToVec4(theme.Get(Token::Text)), "%s", confirmText.c_str());
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Packs are trusted input: import only packs from colleagues.");
				if (ChipButton(theme, ICON_FA_CHECK "  Import it"))
					ConfirmImportPack();
				ImGui::SameLine();
				if (ChipButton(theme, "Cancel##pack"))
				{
					std::lock_guard<std::mutex> lock(packNotice->mutex);
					packNotice->confirmFile.clear();
					packNotice->text = "Not imported.";
					packNotice->warns = false;
				}
			}
			EndSectionCard();
			// The card opens below the buttons, maybe below the fold: bring it into view once.
			if (confirmFrames < 6)
			{
				ImGui::SetScrollHereY(1.0f);
				++confirmFrames;
			}
		}
		else
		{
			confirmFrames = 0;
			if (!text.empty())
				TextColoredWrapped(ToVec4(theme.Get(warns ? Token::Warning : busy ? Token::TextSecondary : Token::Success)), "%s", text.c_str());
		}
	}

	std::string GUI_RedSquirrelSettings::ExportPack(const std::filesystem::path& file)
	{
		RedSquirrelCoreSession& open = bridge.Session();
		if (!RSCore::Instance().IsRunning() || !open.IsOpen())
			return "Open a repository first";
		const std::string repositoryId = open.RepositoryId();
		const std::shared_ptr<PackNotice> notice = packNotice;
		{
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = true;
			notice->warns = false;
			notice->text = "Writing the pack...";
		}
		// On the TaskHub: a big index takes a while to copy, and the page must stay quick meanwhile.
		TaskHub::Instance().Submit("Export index pack", TaskKind::Export, [repositoryId, file, notice](TaskContext& context)
		{
			std::string text;
			bool warns = true;
			RSCore& core = RSCore::Instance();
			const CoreUse hold = core.Use();   // the app's stop waits for this job, and ends it early
			const std::optional<RepositoryRecord> repository = hold ? core.Repositories().Get(repositoryId) : std::nullopt;
			if (!repository)
				text = hold ? "The repository is no longer known" : "Stopped";
			else
			{
				const IndexPackExport written = ExportIndexPack(core.GetDatabase(), *repository, AtlasWrittenFile(repositoryId), file, hold.StopFlag());
				warns = !written.ok;
				text = written.ok ? "Wrote " + ToUtf8(file) + ": " + DescribeIndexPack(written.info) : written.error;
				if (!written.ok)
					context.Fail(written.error);
			}
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = false;
			notice->warns = warns;
			notice->text = text;
		},
		SubmitOptions{ TaskLane::Normal, std::string(), 0.0 });
		return "Exporting the pack to " + ToUtf8(file);
	}

	std::string GUI_RedSquirrelSettings::ImportPack(const std::filesystem::path& file)
	{
		RedSquirrelCoreSession& open = bridge.Session();
		if (!RSCore::Instance().IsRunning() || !open.IsOpen())
			return "Open a repository first";
		const std::filesystem::path root = open.Root();
		const std::shared_ptr<PackNotice> notice = packNotice;
		{
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = true;
			notice->warns = false;
			notice->confirmFile.clear();
			notice->text = "Checking the pack...";
		}
		// First only its description, repository and hash (no facts read); the import waits for the person's yes.
		TaskHub::Instance().Submit("Check index pack", TaskKind::Export, [root, file, notice](TaskContext& context)
		{
			const IndexPackContents contents = ReadIndexPack(file, false);
			std::string problem = contents.error.empty() ? CheckIndexPack(contents.info, root) : contents.error;
			if (!problem.empty())
				context.Fail(problem);
			const IndexPackInfo& info = contents.info;
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = false;
			notice->warns = !problem.empty();
			notice->text = problem;
			if (problem.empty())
			{
				notice->confirmFile = ToUtf8(file);
				notice->confirmText = "Import " + ToUtf8(file.filename()) + " from " + (info.remote.empty() ? std::string("an unnamed remote") : info.remote)
					+ "? " + DescribeIndexPack(info) + ". SHA-256 " + info.sha256 + ".";
			}
		},
		SubmitOptions{ TaskLane::Normal, std::string(), 0.0 });
		return "Checking the pack " + ToUtf8(file);
	}

	std::string GUI_RedSquirrelSettings::ConfirmImportPack()
	{
		RedSquirrelCoreSession& open = bridge.Session();
		std::string file;
		{
			std::lock_guard<std::mutex> lock(packNotice->mutex);
			file = std::exchange(packNotice->confirmFile, std::string());
		}
		if (file.empty())
			return "Nothing to import";
		if (!RSCore::Instance().IsRunning() || !open.IsOpen())
			return "Open a repository first";
		const std::string repositoryId = open.RepositoryId();
		const std::filesystem::path root = open.Root();
		const std::filesystem::path packPath = FromUtf8(file);
		const std::shared_ptr<PackNotice> notice = packNotice;
		{
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = true;
			notice->warns = false;
			notice->text = "Importing the pack...";
		}
		TaskHub::Instance().Submit("Import index pack", TaskKind::Export, [repositoryId, root, packPath, notice](TaskContext& context)
		{
			RSCore& core = RSCore::Instance();
			const CoreUse hold = core.Use();
			std::string text;
			bool ok = false;
			if (!hold)
				text = "Stopped";
			else
			{
				const IndexPackImport prepared = PrepareIndexPackImport(packPath, root, AtlasWrittenFile(repositoryId));
				if (!prepared.ok)
					text = prepared.error;
				else if (!core.Indexing().StartFrom(repositoryId, prepared.seed))
					text = "The pack fits, but an index run of this repository is already going; import again when it is done";
				else
				{
					ok = true;
					RecordImportedPack(core.GetDatabase(), repositoryId, prepared.info);
					text = "Pack " + DescribeIndexPack(prepared.info) + ". " + std::to_string(prepared.atlasTextsAdded)
						+ " Atlas texts added; the index now takes the pack's files and parses the ones that differ (see Activity).";
				}
			}
			if (!ok)
				context.Fail(text);
			std::lock_guard<std::mutex> lock(notice->mutex);
			notice->busy = false;
			notice->warns = !ok;
			notice->text = text;
		},
		SubmitOptions{ TaskLane::Normal, std::string(), 0.0 });
		return "Importing the pack from " + file;
	}

	// The Your data page's two buttons and the settings.export / settings.import actions. No key or token is in the file.
	std::string GUI_RedSquirrelSettings::ExportSettings(const std::filesystem::path& file)
	{
		if (!RSCore::Instance().IsRunning())
			return "The core is not running";
		const std::time_t now = std::time(nullptr);
		std::tm local{};
#ifdef _WIN32
		localtime_s(&local, &now);
#else
		localtime_r(&now, &local);
#endif
		char stamp[32];
		std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M", &local);
		// The settings, and beside them the files a tester sends back with feedback (preset ratings and notes, the PR
		// checklist) when they exist. Never a key or token. The document is made here (settings are in memory); the files are
		// written on the background queue, and the notice says how it went.
		const std::filesystem::path userData = UserDataStore::Instance().IsOpen() ? UserDataStore::Instance().Folder() : UserDataFolder();
		UiBackground::Instance().Post([this, document = ExportSettingsDocument(RSCore::Instance().AppConfig(), stamp), userData, file]
		{
			std::string error;
			std::vector<std::string> skipped;
			const std::vector<std::string> written = ExportUserDataBundle(document, userData, file, skipped, error);
			std::string notice;
			if (written.empty())
				notice = error.empty() ? "The settings could not be written to " + ToUtf8(file) + ". Check that the folder exists and can be written to." : error;
			else
			{
				std::string names;
				for (const std::string& name : written)
					names += (names.empty() ? "" : ", ") + name;
				notice = "Exported the settings to " + ToUtf8(file) + (written.size() > 1 ? " (with " + names.substr(names.find(", ") + 2) + ")" : std::string())
					+ (skipped.empty() ? std::string() : "; left out: " + skipped.front());
			}
			const bool warns = written.empty() || !skipped.empty();
			UiBackground::Instance().ToUi([this, notice, warns]
			{
				dataNotice = notice;
				dataNoticeWarns = warns;
			});
		});
		dataNotice = "Exporting the settings to " + ToUtf8(file) + "...";
		dataNoticeWarns = false;
		return dataNotice;
	}

	std::string GUI_RedSquirrelSettings::ImportSettings(const std::filesystem::path& file)
	{
		if (!RSCore::Instance().IsRunning())
			return "The core is not running";
		// Read and applied on the background queue (the settings store takes a change from any thread); the page follows on the UI thread.
		UiBackground::Instance().Post([this, file]
		{
			std::error_code fileError;
			const bool fileThere = std::filesystem::is_regular_file(file, fileError);
			const std::optional<Json> document = fileThere ? ReadJsonWithBackup(file) : std::optional<Json>();
			std::string notice;
			bool warns = false;
			bool applySettings = false;
			if (!fileThere)
			{
				notice = "There is no file at " + ToUtf8(file) + ". Export the settings first, or type the path of a settings file.";
				warns = true;
			}
			else if (!document)
			{
				notice = "Cannot read " + ToUtf8(file) + " as JSON. Pick a settings file exported from RedSquirrel.";
				warns = true;
			}
			else
			{
				int applied = 0;
				const std::vector<std::string> problems = ImportSettingsDocument(RSCore::Instance().AppConfig(), *document, applied);
				applySettings = true;
				notice = "Imported " + std::to_string(applied) + " settings from " + ToUtf8(file.filename()) + (problems.empty() ? "." : "; not taken: " + problems.front()
					+ (problems.size() > 1 ? " (and " + std::to_string(problems.size() - 1) + " more)" : ""));
				warns = !problems.empty();
			}
			UiBackground::Instance().ToUi([this, notice, warns, applySettings]
			{
				if (applySettings)
				{
					RedSquirrelCapabilities::Load();
					bridge.ApplyModelMode();
				}
				dataNotice = notice;
				dataNoticeWarns = warns;
			});
		});
		dataNotice = "Importing the settings from " + ToUtf8(file.filename()) + "...";
		dataNoticeWarns = false;
		return dataNotice;
	}

	std::filesystem::path GUI_RedSquirrelSettings::DefaultSettingsFile()
	{
		return (DefaultDataFolder() / "Exports" / "settings.json");
	}

	void GUI_RedSquirrelSettings::DrawPerformance(const RedSquirrelTheme& theme)
	{
LeadIcon(theme, icons::Speed, Token::TextMuted);
		TextDisabledWrapped("Reading the index and the views stay quick either way.");
		const int cores = static_cast<int>((std::max)(1u, std::thread::hardware_concurrency()));
		const int automatic = std::clamp(cores / 2, 1, 8);

		BeginSectionCard(theme, "##perfThreads", "Threads", {}, icons::Compiler);
		std::vector<std::string> threadValues = { "auto" };
		std::vector<std::string> threadLabels = { "Auto (" + std::to_string(automatic) + ")" };
		for (int count = 1; count <= 8; ++count)
		{
			threadValues.push_back(std::to_string(count));
			threadLabels.push_back(std::to_string(count) + (count == 1 ? " thread" : " threads"));
		}
		SettingChoiceRow(theme, "##indexThreads", "Index threads",
			"Files parsed at once while indexing. Auto is half of this PC's " + std::to_string(cores) + " cores. Applies from the next start.",
			"index_threads", threadValues, threadLabels);
		SettingChoiceRow(theme, "##backgroundThreads", "Background threads for checks and Atlas",
			"The shared pool for static checks, PR checks and other background jobs. Applies to jobs that start next.",
			"background_threads", { "1", "2", "3", "4" }, { "1 thread", "2 threads", "3 threads", "4 threads" });
		EndSectionCard();

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##perfPriority", "Priority", {}, icons::Speed);
		SettingSwitchRow(theme, "##belowNormal", "Run background work at below-normal priority",
			"The background pool and the index's parse threads use it for work that starts next.",
			"background_priority", "below_normal", "normal");
		SettingSwitchRow(theme, "##pauseForApace", "Pause background work while APACE is busy",
			"Inside APACE the host pauses the pool while APACE is busy. Standalone, Pause in the Activity drawer does it by hand.",
			"pause_when_apace_busy", "on", "off");
		EndSectionCard();

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##perfAtlas", "Atlas refresh", {}, icons::Sync);
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"When the index, and the Atlas built from it, pick up changed files. By hand: only Reindex. Applies from the next start.");
		static const char* const kRefreshLabels[] = { "On file change", "Every N minutes", "By hand" };
		static const char* const kRefreshValues[] = { "on_change", "every", "manual" };
		const std::string refresh = SettingOrDefault("atlas_refresh");
		int refreshIndex = refresh == "every" ? 1 : refresh == "manual" ? 2 : 0;
		if (SegmentedControl(theme, "##atlasRefresh", kRefreshLabels, 3, &refreshIndex))
			RedSquirrelCapabilities::SetSetting("atlas_refresh", kRefreshValues[refreshIndex]);
		ImGui::Spacing();
		if (refreshIndex == 1)
			SettingChoiceRow(theme, "##refreshMinutes", "Every", "", "atlas_refresh_minutes",
				{ "5", "15", "30", "60" }, { "5 minutes", "15 minutes", "30 minutes", "60 minutes" });
		EndSectionCard();

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##perfActivity", "Activity", {}, icons::History);
		SettingChoiceRow(theme, "##activityHistory", "Activity history", "Finished jobs the Activity drawer keeps in its history.",
			"activity_history", { "10", "25", "50", "100" }, { "10 items", "25 items", "50 items", "100 items" });
		EndSectionCard();

		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(2)));
		BeginSectionCard(theme, "##perfSaved", "Saved data", {}, icons::History);
		std::error_code sizeError;
		std::uintmax_t bytes = 0;
		for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(UserDataFolder(), sizeError))
			if (entry.is_regular_file(sizeError))
				bytes += entry.file_size(sizeError);
		KeyValue(theme, "UserData folder", std::to_string(bytes / 1024) + " KB");
		for (const std::string& name : FeedbackExportFiles())
		{
			ImGui::TextUnformatted(name.c_str());
			ImGui::SameLine();
			if (ImGui::SmallButton("Copy name"))
				ImGui::SetClipboardText(name.c_str());
		}
		EndSectionCard();
		ImGui::Spacing();
		TextDisabledWrapped("Saved at once.");
	}

	void GUI_RedSquirrelSettings::DrawSecretField(const RedSquirrelTheme& theme, const char* id, const std::string& name, const char* hint,
		char* typed, std::size_t size, const std::string& apiKeyEnv)
	{
		ImGui::PushID(id);
		const std::string stored = SecretStore::Hint(name);
		ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x * 0.6f, theme.metrics.Scaled(320.0f)));
		ImGui::InputTextWithHint(id, hint, typed, size, ImGuiInputTextFlags_Password);
		ImGui::SameLine();
		const bool anyTyped = typed[0] != '\0';
		ImGui::BeginDisabled(!anyTyped);
		if (ChipButton(theme, "Save"))
		{
			const std::string secret(typed);
			if (SecretStore::Save(name, secret))
			{
				if (!apiKeyEnv.empty())
					bridge.SetApiKey(apiKeyEnv, secret);
				lastMessage.clear();
			}
			else
				lastMessage = "Could not save it in Credential Manager. Check that it is available, then try again.";
			std::fill(typed, typed + size, '\0');
			if (!apiKeyEnv.empty())
				bridge.GetProviders();
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(stored.empty());
		if (ChipButton(theme, "Remove"))
		{
			SecretStore::Remove(name);
			if (!apiKeyEnv.empty())
			{
				bridge.SetApiKey(apiKeyEnv, "");
				bridge.GetProviders();
			}
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		TextColoredWrapped(ToVec4(theme.Get(stored.empty() ? Token::TextMuted : Token::Success)), "%s",
			stored.empty() ? "not set" : (std::string(icons::Locked) + " " + stored).c_str());
		ImGui::PopID();
	}

	void GUI_RedSquirrelSettings::DrawConnections(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		const bool offline = RedSquirrelCapabilities::Mode() == ModelMode::Offline;
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(secondary, offline ? "Where RedSquirrel reads from and how it signs in. Offline, none of these is contacted."
			: "Where RedSquirrel reads from and how it signs in.");
		ImGui::Spacing();

		const std::string organisation = RedSquirrelCapabilities::Setting("ado_organisation");
		const std::string project = RedSquirrelCapabilities::Setting("ado_project");
		const std::string github = RedSquirrelCapabilities::Setting("github_repository");
		std::vector<LibrarySource> libraries;
		if (RSCore::Instance().IsRunning())
			libraries = ReadLibraries(RSCore::Instance().AppConfig());

		struct Connection
		{
			std::string key;
			std::string source;
			std::string where;
			std::string signIn;
			std::string status;
			Token tone = Token::TextMuted;
		};
		std::vector<Connection> rows;
		const std::string adoToken = SecretStore::Hint("ado_pat");
		rows.push_back({ "ado", "Azure DevOps",
			organisation.empty() && project.empty() ? "from the git remote" : "dev.azure.com/" + (organisation.empty() ? "<org>" : organisation) + "/" + (project.empty() ? "<project>" : project),
			adoToken.empty() ? "Windows sign-in" : "Windows sign-in · token " + adoToken,
			offline ? "offline" : "not checked", offline ? Token::TextMuted : Token::Info });
		const std::string githubToken = SecretStore::Hint("github_token");
		rows.push_back({ "github", "GitHub", github.empty() ? "not set" : "github.com/" + github,
			githubToken.empty() ? "Token · not set" : "Token · " + githubToken, "not checked", Token::TextMuted });
		rows.push_back({ "onedrive", "OneDrive / SharePoint",
			libraries.empty() ? "no library" : ToUtf8(libraries.front().folder) + (libraries.size() > 1 ? " +" + std::to_string(libraries.size() - 1) : ""),
			"Windows sign-in (OneDrive app)", libraries.empty() ? "none" : std::to_string(libraries.size()) + (libraries.size() == 1 ? " library" : " libraries"),
			libraries.empty() ? Token::TextMuted : Token::Success });
		if (RedSquirrelCapabilities::Check(Feature::RemoteProviders).allowed)   // hidden while offline
			for (const ProviderRow& provider : providers)
			{
				if (provider.apiKeyEnv.empty())
					continue;   // local servers and Copilot need no key here
				const std::string hint = SecretStore::Hint(provider.apiKeyEnv);
				rows.push_back({ "model:" + provider.name, "Model · " + provider.name, provider.baseUrl,
					hint.empty() ? (provider.hasKey ? "API key · from " + provider.apiKeyEnv : "API key · not set") : "API key · " + hint,
					provider.hasKey ? "key set" : "no key", provider.hasKey ? Token::Success : Token::Warning });
			}

		const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX;
		if (ImGui::BeginTable("##connections", 5, flags))
		{
			ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch, 1.1f);
			ImGui::TableSetupColumn("Where", ImGuiTableColumnFlags_WidthStretch, 1.6f);
			ImGui::TableSetupColumn("Signs in with", ImGuiTableColumnFlags_WidthStretch, 1.3f);
			ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthStretch, 0.7f);
			ImGui::TableSetupColumn("##manage", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(84.0f));
			ImGui::TableHeadersRow();
			for (const Connection& row : rows)
			{
				ImGui::PushID(row.key.c_str());
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(row.source.c_str());
				ImGui::TableNextColumn();
				TextColoredWrapped(secondary, "%s", row.where.c_str());
				ImGui::TableNextColumn();
				TextColoredWrapped(secondary, "%s", row.signIn.c_str());
				ImGui::TableNextColumn();
				LeadIcon(theme, StatusIcon(row.tone), row.tone);
				TextColoredWrapped(ToVec4(theme.Get(row.tone)), "%s", row.status.c_str());
				ImGui::TableNextColumn();
				const bool open = connectionOpen == row.key;
				const std::string label = std::string(open ? "Close" : "Manage") + "##manage_" + row.key;
				if (ChipButton(theme, label.c_str()))
					connectionOpen = open ? std::string() : row.key;
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		ImGui::Spacing();
LeadIcon(theme, icons::Locked, Token::TextMuted);
		TextDisabledWrapped(SecretStore::Persistent()
			? "Keys and tokens are saved securely on Windows (Credential Manager) for this user on this PC, never in files or logs. A key is never shown again, only its last 2 characters."
			: "Saved securely on Windows (Credential Manager) — this build keeps it for this session only. Never in files or logs; a key is never shown again, only its last 2 characters.");
		ImGui::Spacing();
		DrawConnectionEditor(theme);

		ImGui::Spacing();
		ImGui::Separator();
		ImGui::Spacing();
		SectionTitle(theme, "LICENCE");
		ImGui::TextUnformatted("APACE licence · ai_assistant feature · not checked in standalone");
LeadIcon(theme, icons::Note, Token::TextMuted);
		TextColoredWrapped(secondary, "Inside APACE the licence gates connections and model features; offline features keep working without it.");
	}

	std::string GUI_RedSquirrelSettings::SetAdoReplayFolder(const std::string& folder)
	{
		if (!RSCore::Instance().IsRunning())
			return "The core is not running";
		std::error_code ignored;
		if (!folder.empty() && !std::filesystem::is_directory(FromUtf8(folder), ignored))
			return ("Not a folder: " + folder);
		const std::string problem = WriteSetting(RSCore::Instance().AppConfig(), "ado_replay_folder", folder);
		if (problem.empty() && adoReplayChanged)
			adoReplayChanged();   // the session reads the folder again now, no restart
		return problem;
	}

	// Recorded Azure DevOps replies stand in for the network (local files only). Choose and Clear run settings.set_ado_replay_folder.
	void GUI_RedSquirrelSettings::DrawAdoReplayFolderRow(const RedSquirrelTheme& theme)
	{
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		const std::string folder = RedSquirrelCapabilities::Setting("ado_replay_folder");
		ImGui::PushID("##adoReplayFolder");
		ImGui::TextUnformatted("Recorded Azure DevOps folder");
		TextColoredWrapped(secondary, "Recorded replies stand in for the network. Empty: the real sync.");
		const float buttonsWidth = theme.metrics.Scaled(170.0f);
		const float pathWidth = (std::max)(theme.metrics.Scaled(120.0f), (std::min)(ImGui::GetContentRegionAvail().x - buttonsWidth, theme.metrics.Scaled(420.0f)));
		const std::string shown = folder.empty() ? std::string("not set") : folder;
		FittedText(shown, pathWidth, folder.empty() ? &muted : nullptr);   // the full path in its tooltip
		// A folder that was moved, deleted or holds no replies leaves the Azure DevOps pages empty: say so here. Looked at twice a second at most.
		std::string folderNote;
		if (!folder.empty())
		{
			// UI thread only. The disk is asked on the UiBackground worker (a disconnected network folder can make it wait for long).
			static std::string lookedAt;
			static std::string answeredFor;
			static std::string lookedNote;
			static double lookedWhen = -10.0;
			static bool asking = false;
			if (!asking && (lookedAt != folder || ImGui::GetTime() - lookedWhen > 2.0))
			{
				asking = true;
				lookedAt = folder;
				lookedWhen = ImGui::GetTime();
				UiBackground::Instance().Post([folder]
				{
					std::string note;
					std::error_code folderError;
					const std::filesystem::path replayFolder = FromUtf8(folder);
					if (!std::filesystem::is_directory(replayFolder, folderError))
						note = "This folder is not there. Azure DevOps shows nothing until it is back or cleared.";
					else if (std::filesystem::directory_iterator(replayFolder, folderError) == std::filesystem::directory_iterator())
						note = "This folder holds no recorded replies. Azure DevOps shows nothing until it does or it is cleared.";
					UiBackground::Instance().ToUi([folder, note]
					{
						answeredFor = folder;
						lookedNote = note;
						asking = false;
					});
				});
			}
			folderNote = (answeredFor == folder ? lookedNote : std::string());
		}
		ImGui::SameLine();
		ImGui::BeginDisabled(!HasFolderPicker());
		if (ChipButton(theme, "Choose\xE2\x80\xA6##adoReplayChoose"))
			if (const std::optional<std::string> picked = PickFolder("Choose the recorded Azure DevOps folder"))
				ChooseVia(uiCall, "settings.set_ado_replay_folder", { { "path", *picked } }, [&] { lastMessage = SetAdoReplayFolder(*picked); });
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip(HasFolderPicker() ? "Pick the folder of recorded replies. Applies at once." : "No folder picker on this system.");
		ImGui::SameLine();
		ImGui::BeginDisabled(folder.empty());
		if (ChipButton(theme, "Clear##adoReplayClear"))
			ChooseVia(uiCall, "settings.set_ado_replay_folder", { { "path", "" } }, [&] { lastMessage = SetAdoReplayFolder(std::string()); });
		ImGui::EndDisabled();
		if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ImGui::SetTooltip(folder.empty() ? "Nothing to clear: the real sync is used." : "Back to the real Azure DevOps sync.");
		if (!folderNote.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", folderNote.c_str());
		ImGui::Spacing();
		ImGui::PopID();
	}

	void GUI_RedSquirrelSettings::DrawConnectionEditor(const RedSquirrelTheme& theme)
	{
		if (connectionOpen.empty())
			return;
		const ImVec4 secondary = ToVec4(theme.Get(Token::TextSecondary));
		const float width = (std::min)(ImGui::GetContentRegionAvail().x, theme.metrics.Scaled(680.0f));
		if (!BeginFlatCard(theme, "##connectionEditor", width))
		{
			EndFlatCard();
			return;
		}
		if (connectionOpen == "ado")
		{
			ImGui::TextUnformatted("Azure DevOps");
LeadIcon(theme, icons::Tip, Token::TextMuted);
			TextColoredWrapped(secondary, "The PR panel signs in with Windows. Leave organisation and project empty to take them from the git remote.");
			ImGui::Spacing();
			SettingTextRow(theme, "##adoOrganisation", "Organisation", nullptr, "ado_organisation", "from the git remote");
			SettingTextRow(theme, "##adoProject", "Project", nullptr, "ado_project", "from the git remote");
			ImGui::TextUnformatted("Personal access token");
LeadIcon(theme, icons::Note, Token::TextMuted);
			TextColoredWrapped(secondary, "Optional, read only scopes are enough. Kept for tools that ask for one; the PR panel does not use it yet.");
			DrawSecretField(theme, "##adoToken", "ado_pat", "paste the token", secretInputs["ado_pat"].data(), secretInputs["ado_pat"].size());
			ImGui::Spacing();
			DrawAdoReplayFolderRow(theme);
		}
		else if (connectionOpen == "github")
		{
			ImGui::TextUnformatted("GitHub");
			ImGui::Spacing();
			SettingTextRow(theme, "##githubRepository", "Repository", nullptr, "github_repository", "owner/name");
			ImGui::TextUnformatted("Token");
LeadIcon(theme, icons::Note, Token::TextMuted);
			TextColoredWrapped(secondary, "A fine-grained token with read access to the repository. Nothing in this build calls GitHub yet.");
			DrawSecretField(theme, "##githubToken", "github_token", "paste the token", secretInputs["github_token"].data(), secretInputs["github_token"].size());
		}
		else if (connectionOpen == "onedrive")
		{
			ImGui::TextUnformatted("OneDrive / SharePoint");
LeadIcon(theme, icons::Note, Token::TextMuted);
			TextColoredWrapped(secondary, "A SharePoint library that the OneDrive app syncs, or any folder of documents. Read only; Windows signs in, "
				"so there is no key here. Files only in the cloud are listed, not downloaded.");
			ImGui::Spacing();
			std::vector<LibrarySource> libraries;
			const bool running = RSCore::Instance().IsRunning();
			if (running)
				libraries = ReadLibraries(RSCore::Instance().AppConfig());
			int removeAt = -1;
			for (std::size_t index = 0; index < libraries.size(); ++index)
			{
				ImGui::PushID(static_cast<int>(index));
				ImGui::Text("@%s", libraries[index].name.c_str());
				ImGui::SameLine();
				TextColoredWrapped(secondary, "%s", ToUtf8(libraries[index].folder).c_str());
				ImGui::SameLine();
				if (ChipButton(theme, "Remove"))
					removeAt = static_cast<int>(index);
				ImGui::PopID();
			}
			if (libraries.empty())
				EmptyState(theme, icons::Folder, "No library yet.");
			ImGui::Spacing();
			ImGui::SetNextItemWidth(theme.metrics.Scaled(140.0f));
			ImGui::InputTextWithHint("##libraryName", "name", libraryName.data(), libraryName.size());
			ImGui::SameLine();
			ImGui::SetNextItemWidth((std::min)(ImGui::GetContentRegionAvail().x - theme.metrics.Scaled(90.0f), theme.metrics.Scaled(360.0f)));
			ImGui::InputTextWithHint("##libraryFolder", "folder", libraryFolder.data(), libraryFolder.size());
			ImGui::SameLine();
			ImGui::BeginDisabled(!running || libraryName[0] == '\0' || libraryFolder[0] == '\0');
			if (ChipButton(theme, "Add library"))
			{
				libraries.push_back({ libraryName.data(), FromUtf8(libraryFolder.data()) });
				removeAt = -2;
			}
			ImGui::EndDisabled();
			if (removeAt != -1)
			{
				if (removeAt >= 0)
					libraries.erase(libraries.begin() + removeAt);
				const std::string problem = WriteLibraries(RSCore::Instance().AppConfig(), libraries);
				lastMessage = problem;
				if (problem.empty() && removeAt == -2)
				{
					libraryName.fill('\0');
					libraryFolder.fill('\0');
				}
			}
		}
		else if (connectionOpen.rfind("model:", 0) == 0)
		{
			const std::string name = connectionOpen.substr(6);
			for (ProviderRow& provider : providers)
			{
				if (provider.name != name || provider.apiKeyEnv.empty())
					continue;
				ImGui::Text("Model endpoint · %s", provider.name.c_str());
				TextColoredWrapped(secondary, "%s · the key replaces the %s environment variable for this app.", provider.baseUrl.c_str(), provider.apiKeyEnv.c_str());
				ImGui::Spacing();
				ImGui::TextUnformatted("API key");
				DrawSecretField(theme, "##modelKey", provider.apiKeyEnv, "paste the key", provider.keyInput.data(), provider.keyInput.size(), provider.apiKeyEnv);
			}
		}
		EndFlatCard();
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
		if (const auto look = saved.values.find("look"); look != saved.values.end())
			appearance.crispLook = (look->second == "crisp");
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
			{ "look", appearance.crispLook ? "crisp" : "classic" },
			{ "place_colours", Flag(appearance.placeColours) },
			{ "light_theme", Flag(appearance.lightTheme) } });
		std::ofstream file(appearanceFile, std::ios::trunc);
		file << updated;
		if (!file)
			lastMessage = "Could not save " + appearanceFile.string() + ". Check that the folder can be written.";
	}

	// AnswerEval: a few questions scored against the facts a right answer names. The table has a row per question; the score line and the
	// comparison with the last run come under it.
	void GUI_RedSquirrelSettings::DrawAnswerEval(const RedSquirrelTheme& theme)
	{
		AnswerEvalService& eval = AnswerEvalService::Shared();
		ImGui::Separator();
		ImGui::TextUnformatted("AnswerEval");
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)),
			"Scores a few questions against the facts a right answer names (tests/eval/answers.json). The local model answers when it is Ready, else the rules; every row says which.");
		const AnswerEvalService::State evalState = eval.GetState();
		ImGui::BeginDisabled(evalState == AnswerEvalService::State::Running);
		if (MotionButton(ICON_FA_LIST_CHECK "  Run AnswerEval"))
		{
			const std::function<std::string(const std::string&)> rules = rulesAnswer;
			eval.Start([rules](const AnswerCase& question, const std::atomic<bool>* cancel)
			{
				AnswerGiven given;
				LocalModelManager& model = LocalModelManager::Shared();
				if (model.State() == LocalModelManager::Status::Ready)
				{
					const LocalAnswer answer = model.Ask(question.question, nullptr, cancel);
					given.source = "local";
					given.text = answer.text;
					given.seconds = answer.seconds;
					given.tokens = answer.tokens;
					given.error = answer.error;
				}
				else
				{
					given.source = "rules";
					if (rules)
						given.text = rules(question.question);
					else
						given.error = "The rule-based answer is not available";
				}
				return given;
			});
		}
		ImGui::EndDisabled();
		if (evalState == AnswerEvalService::State::Running)
		{
			ImGui::SameLine();
			TextDisabledWrapped("%s", eval.Message().c_str());
		}
		else if (evalState == AnswerEvalService::State::Problem)
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", eval.Message().c_str());
		const AnswerRun run = eval.Current();
		if (run.rows.empty())
			return;
		const float width = ImGui::GetContentRegionAvail().x;
		const float left = ImGui::GetCursorPosX();
		const float columns[] = { 0.0f, 0.44f, 0.56f, 0.68f, 0.80f, 0.92f };
		const auto cell = [&](int column, const std::string& text, const ImVec4* colour)
		{
			if (column > 0)
				ImGui::SameLine(left + width * columns[column]);
			if (column == 0)
				FittedText(text, width * 0.42f, colour);
			else if (colour != nullptr)
				ImGui::TextColored(*colour, "%s", text.c_str());
			else
				ImGui::TextUnformatted(text.c_str());
		};
		const ImVec4 muted = ToVec4(theme.Get(Token::TextMuted));
		const ImVec4 warning = ToVec4(theme.Get(Token::Warning));
		cell(0, "Question", &muted);
		cell(1, "Answered by", &muted);
		cell(2, "facts", &muted);
		cell(3, "made up", &muted);
		cell(4, "seconds", &muted);
		cell(5, "tokens", &muted);
		char number[32] = {};
		for (const AnswerRow& row : run.rows)
		{
			cell(0, row.question, nullptr);
			cell(1, row.source.empty() ? "-" : row.source, nullptr);
			cell(2, std::to_string(row.hits) + " of " + std::to_string(row.expected), nullptr);
			cell(3, std::to_string(row.madeUp), row.madeUp > 0 ? &warning : nullptr);
			std::snprintf(number, sizeof(number), "%.1f", row.seconds);
			cell(4, number, nullptr);
			cell(5, std::to_string(row.tokens), nullptr);
			if (!row.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", row.error.c_str());
		}
		ImGui::Spacing();
		ImGui::TextUnformatted(run.Score().c_str());
		if (evalState == AnswerEvalService::State::Done)
		{
			ImGui::SameLine();
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "  %s", eval.Comparison().c_str());
		}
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
			localModel.host = saved.value("host", "127.0.0.1");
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
				{ "sha256", std::string(localModel.sha256.data()) }, { "host", localModel.host } });

		ImGui::Spacing();
		LocalModelManager& manager = LocalModelManager::Shared();
		const LocalModelManager::Status state = bridge.LocalModelState();
		ImGui::Text("Status: %s", LocalModelManager::StatusName(state));
		ImGui::SameLine();
		// One model at a time. While it loads the button stops the load.
		const bool running = (state == LocalModelManager::Status::Starting || state == LocalModelManager::Status::Ready);
		if (running ? MotionButton(ICON_FA_STOP "  Stop") : MotionButton(ICON_FA_PLAY "  Start"))
		{
			localModelMessage.clear();
			if (running)
				bridge.StopLocalModel();
			else
				bridge.StartLocalModel();
		}
		if (const std::string loaded = manager.ModelName(); !loaded.empty())
			ImGui::Text("Model: %s", loaded.c_str());
		if (state == LocalModelManager::Status::Ready)
		{
			if (MotionButton(ICON_FA_PLUS "  Add to models"))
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
		// Under Status: loading, the restart note, or the reason in plain words.
		if (const std::string line = manager.Message(); !line.empty())
			TextColoredWrapped(ToVec4(theme.Get(state == LocalModelManager::Status::Failed ? Token::Error : Token::TextMuted)), "%s", line.c_str());
		if (!localModelMessage.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), "%s", localModelMessage.c_str());
		TextDisabledWrapped("Only 127.0.0.1 is used: the model never leaves this PC.");
		bool answerLocal = (RedSquirrelCapabilities::Setting("model_slot") == "local");
		if (ImGui::Checkbox("Answer questions in Ask with the local model", &answerLocal))
			RedSquirrelCapabilities::SetSetting("model_slot", answerLocal ? "local" : "");
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("When the model is off, the index answers instead and the answer says so.");
		DrawAnswerEval(theme);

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
		if (!usageRead || MotionButton(ICON_FA_ARROWS_ROTATE "  Read again"))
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
		ImGui::Text("%s in · %s out · %s read from the cache · %d %s", thousands(input).c_str(), thousands(output).c_str(),
			thousands(cached).c_str(), runs, runs == 1 ? "run" : "runs");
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
			TextColoredWrapped(muted, "%s · %d %s", thousands(day.input + day.output).c_str(), day.runs, day.runs == 1 ? "run" : "runs");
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
		LeadIcon(theme, icons::Folder, Token::TextMuted);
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
		LeadIcon(theme, icons::Note, Token::TextMuted);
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
		changed |= SwitchRow(theme, "##placeColours", "A colour for each place", "Atlas teal, PR violet, Memory amber, Playbooks teal; Home and the chat keep "
			"the squirrel's copper. Off: copper everywhere.", &appearance.placeColours, !appearance.crispLook);   // the crisp look has one accent: nothing to switch
		changed |= SwitchRow(theme, "##look", "Crisp look", "One accent in every place, flat cards and a hover that fades in. Off is the classic look.", &appearance.crispLook);
		if (changed)
			SaveAppearance();
	}
}
