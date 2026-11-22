#include "GUI_RedSquirrelApaceLink.h"

#ifdef REDSQUIRREL_WITH_APACE_LINK

#include <algorithm>
#include <filesystem>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <ctime>

#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelSquirrel.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelActionLog.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"
#include "imgui_internal.h"   // ClearActiveID

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	namespace
	{
		std::filesystem::path OwnFolder()
		{
#ifdef _WIN32
			wchar_t buffer[MAX_PATH] = {};
			const DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
			return (length > 0 && length < MAX_PATH) ? std::filesystem::path(buffer).parent_path() : std::filesystem::path();
#else
			std::error_code error;
			return std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
#endif
		}

		std::string Variable(const char* name)
		{
#ifdef _MSC_VER
#pragma warning(suppress : 4996)   // getenv: read only
#endif
			const char* value = std::getenv(name);
			return std::string(value != nullptr ? value : "");
		}

		Token StateTone(const std::string& state)
		{
			return (state == "State_Done") ? Token::Success : (state == "State_Error") ? Token::Error : (state == "State_Running") ? Token::Warning : Token::TextMuted;
		}

		void Chip(const RedSquirrelTheme& theme, const std::string& label, Token tone)
		{
			PillStyle style = TintedPill(theme, tone, 0.16f);
			style.hoverLift = 0.0f;
			DrawPill(theme, label.c_str(), style);
			ImGui::SameLine();
		}

		bool SameName(const std::string& left, const std::string& right)
		{
			return (left.size() == right.size() && std::equal(left.begin(), left.end(), right.begin(), [](unsigned char one, unsigned char other)
			{
				return (std::tolower(one) == std::tolower(other));
			}));
		}

		std::string ClockText(double secondsSince1970)
		{
			const std::time_t moment = static_cast<std::time_t>(secondsSince1970);
			std::tm parts{};
#ifdef _WIN32
			localtime_s(&parts, &moment);
#else
			localtime_r(&moment, &parts);
#endif
			char text[16] = {};
			std::strftime(text, sizeof(text), "%H:%M:%S", &parts);
			return text;
		}
	}

	namespace
	{
		// What the status chip says: 0 not connected, 1 simulator, 2 simulation, 3 not in simulation.
		int StatusOf(const ApaceLinkSnapshot& snapshot)
		{
			if (!snapshot.reachable)
				return 0;
			if (snapshot.app.user == "simulator")
				return 1;
			return (snapshot.app.known && snapshot.app.simulation && snapshot.app.resourcesOnHardware == 0) ? 2 : 3;
		}
	}

	GUI_RedSquirrelApaceLink& GUI_RedSquirrelApaceLink::Instance()
	{
		static GUI_RedSquirrelApaceLink instance;
		return instance;
	}

	GUI_RedSquirrelApaceLink::GUI_RedSquirrelApaceLink()
	{
		linkPort = ApacePortFromEnvironment();
		service = std::make_unique<ApaceLinkService>(TaskHub::Instance(), *runner, MakeApaceTcpTransport(linkPort.load()));
		// A change in the task: one empty action on the UI thread, so the next frame is drawn with the new snapshot.
		service->SetOnChanged([token = redraw.Capture()] { UiBackground::Instance().ToUi(token, [] {}); });
		ConfigureInBackground();
	}

	std::string GUI_RedSquirrelApaceLink::TargetText() const
	{
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		std::string workspace;
		{
			const std::lock_guard<std::mutex> lock(targetMutex);
			workspace = targetWorkspace;
		}
		return (std::string(catalog && catalog->simulator ? "SIMULATOR" : "APACE") + ", port " + std::to_string(linkPort.load()) + ", workspace "
			+ (workspace.empty() ? std::string("the program's own folder") : workspace));
	}

	void GUI_RedSquirrelApaceLink::StopFromCard(const std::string& process, bool abort, const ApaceLinkSnapshot& snapshot)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		service->RequestCommand("process.pause " + process);
		for (const std::string& axis : snapshot.app.axisNames)
			service->RequestCommand("axes.cmd " + axis + " " + (abort ? std::string(kApaceAbortShown) : std::string("Stop")));
		lastCardStop = abort ? "abort" : "stop";
		ActionRecordAt(ActionKind::Apace, std::string(abort ? "Abort " : "Stop ") + process, "asked", started,
			"from the run card: the process paused, " + std::to_string(snapshot.app.axisNames.size()) + (abort ? " axes aborted" : " axes stopped"));
	}

	void GUI_RedSquirrelApaceLink::StopService()
	{
		redraw.Bump();
		service->Shutdown();
		service->WaitUntilIdle(std::chrono::seconds(5));
	}

	void GUI_RedSquirrelApaceLink::Shutdown()
	{
		// The app ends without destroying its statics, so the runner's destructor never runs: the program it started is
		// ended here, as closing RedSquirrel always ended it. Otherwise it would stay behind, holding its port. The stop
		// is asked first (main also asks at the very start of closing) and waited for before anything else.
		runner->Stop();
		runner->WaitUntilDone(std::chrono::seconds(3));
		StopService();
	}

	void GUI_RedSquirrelApaceLink::UsePort(int port)
	{
		StopService();   // only the connection changes; a running program is left alone
		redraw = UiTokenSource();
		service = std::make_unique<ApaceLinkService>(TaskHub::Instance(), *runner, MakeApaceTcpTransport(port));
		service->SetOnChanged([token = redraw.Capture()] { UiBackground::Instance().ToUi(token, [] {}); });
		linkPort = port;
		ConfigureInBackground();
	}

	void GUI_RedSquirrelApaceLink::ConfigureInBackground()
	{
		// The service needs the port, the workspace and where the process lists are kept before the first question is
		// asked, so the kept list of this workspace and port can be offered. The settings are a file: read off the UI thread.
		ApaceLinkService::Options options;
		options.port = linkPort.load();
		UiBackground::Instance().Post([this, options]() mutable
		{
			options.workspace = RedSquirrelCapabilities::Setting("apace_workspace");
			{
				const std::lock_guard<std::mutex> lock(targetMutex);
				targetWorkspace = options.workspace;
			}
			options.catalogFile = UserDataFolder() / "apace-processes.json";
			service->Configure(options);
		});
	}

	std::string GUI_RedSquirrelApaceLink::CatalogLabel(const ApaceProcessCatalog& catalog) const
	{
		if (!catalog.Known())
			return "no process list yet";
		const std::time_t moment = static_cast<std::time_t>(catalog.fetchedAt);
		std::tm parts{};
#ifdef _WIN32
		localtime_s(&parts, &moment);
#else
		localtime_r(&moment, &parts);
#endif
		char when[32] = {};
		std::strftime(when, sizeof(when), "%d.%m. %H:%M", &parts);
		const std::string count = std::to_string(catalog.names.size()) + (catalog.names.size() == 1 ? " process" : " processes");
		return (count + (catalog.simulator ? ", simulator" : "") + (catalog.fromCache ? std::string(", from last connect, ") + when : std::string(", fetched ") + when));
	}

	namespace
	{
		// "run <name>", "start the process <name>", "simulate <name>": where the name starts, or npos when the text is not
		// such a phrase. Case is ignored for the words, never for the name.
		std::size_t RunPhraseNameStart(const std::string& text)
		{
			std::string lower = text;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			std::size_t at = std::string::npos;
			for (const char* verb : { "run ", "start ", "simulate " })
				if (lower.rfind(verb, 0) == 0)
					at = std::string(verb).size();
			if (at == std::string::npos)
				return at;
			for (const char* filler : { "the process ", "process " })
				if (lower.compare(at, std::string(filler).size(), filler) == 0)
				{
					at += std::string(filler).size();
					break;
				}
			return at;
		}
	}

	bool GUI_RedSquirrelApaceLink::DrawRunSuggestions(const RedSquirrelTheme& theme, char* input, std::size_t size, bool inputActive, bool submitted)
	{
		const std::string text = input;
		const std::size_t nameStart = RunPhraseNameStart(text);
		if (nameStart == std::string::npos || text.find('\n') != std::string::npos || (!inputActive && !suggestHovered && !submitted))
		{
			suggestHovered = false;
			suggestShown = 0;
			return false;
		}
		service->Show();   // loads the kept list, and fetches the names when APACE answers
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		const std::string typed = text.substr(nameStart);
		const std::vector<std::string> matches = SuggestApaceProcesses(typed, catalog->names, 8);
		if (submitted)
		{
			// Enter: a part of a name becomes the first match, with its exact spelling; a full name is left as typed.
			if (!typed.empty() && !matches.empty() && !catalog->Has(typed))
				std::snprintf(input, size, "%s%s", text.substr(0, nameStart).c_str(), matches.front().c_str());
			suggestHovered = false;
			suggestShown = 0;
			return false;
		}
		suggestShown = static_cast<int>(matches.size());
		if (matches.empty())
		{
			suggestHovered = false;
			return false;
		}
		bool picked = false;
		const ImVec2 inputTop = ImGui::GetItemRectMin();
		ImGui::SetNextWindowPos(ImVec2(inputTop.x, inputTop.y - theme.metrics.Scaled(8.0f)), ImGuiCond_Always, ImVec2(0.0f, 1.0f));
		ImGui::SetNextWindowSize(ImVec2(theme.metrics.Scaled(420.0f), 0.0f));
		if (ImGui::Begin("##apaceSuggestions", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNav))
		{
			ImGui::TextDisabled("APACE: %s", CatalogLabel(*catalog).c_str());
			for (const std::string& name : matches)
				if (MotionSelectable((name + "##apaceSuggest").c_str()))
				{
					std::snprintf(input, size, "%s%s", text.substr(0, nameStart).c_str(), name.c_str());
					picked = true;
				}
			suggestHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
		}
		ImGui::End();
		if (picked)
		{
			ImGui::ClearActiveID();   // the input lets go of its own copy of the text
			suggestHovered = false;
			suggestShown = 0;
		}
		return picked;
	}

	void GUI_RedSquirrelApaceLink::DrawProcessProperty(const RedSquirrelTheme& theme, std::string& value)
	{
		service->Show();
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		lastProcessProperty = value;
		ImGui::TextUnformatted("Process");
		// The dropdown: a button that opens the list of names (a plain list, so a click script can use it too).
		if (MotionButton(((value.empty() ? std::string("pick a process") : value) + "  " ICON_FA_CARET_DOWN "##apaceProcessCombo").c_str()))
			ImGui::OpenPopup("##apaceProcessList");
		if (ImGui::BeginPopup("##apaceProcessList"))
		{
			if (catalog->names.empty())
				ImGui::TextDisabled("%s", CatalogLabel(*catalog).c_str());
			for (const std::string& name : catalog->names)
				if (MotionSelectable((name + "##apaceProcessPick").c_str(), name == value))
				{
					value = name;
					ImGui::CloseCurrentPopup();
				}
			ImGui::EndPopup();
		}
		// Free text stays possible: a process APACE does not list yet, or one of another workspace.
		char typed[256] = {};
		std::snprintf(typed, sizeof(typed), "%s", value.c_str());
		ImGui::SameLine();
		ImGui::SetNextItemWidth(theme.metrics.Scaled(180.0f));
		if (ImGui::InputTextWithHint("##apaceProcessText", "or type a name", typed, sizeof(typed)))
			value = typed;
		// One reserved line: the warning, or where the names come from.
		if (catalog->Known() && !value.empty() && !catalog->Has(value))
			Chip(theme, "not in APACE's list##apaceProcessUnknown", Token::Warning);
		else
			ImGui::TextDisabled("%s", CatalogLabel(*catalog).c_str());
		ImGui::NewLine();
	}

	void GUI_RedSquirrelApaceLink::Ask(std::function<void(ApaceLinkService&)> request)
	{
		ApaceLinkService::Options options;
		options.port = linkPort.load();
		UiBackground::Instance().Post([this, options, request = std::move(request), chosenNow = chosen, guard = chosenMutex, token = redraw.Capture()]() mutable
		{
			// The settings are a file: read here, not on the UI thread.
			const int savedPort = std::atoi(RedSquirrelCapabilities::Setting("apace_port").c_str());
			if (savedPort >= 1 && savedPort <= 65535 && savedPort != linkPort.load())
			{
				// Settings > APACE link port differs from the port in use: switch on the UI thread, then ask again.
				UiBackground::Instance().ToUi(token, [this, savedPort, again = std::move(request)]() mutable
				{
					UsePort(savedPort);
					Ask(std::move(again));
				});
				return;
			}
			options.workspace = RedSquirrelCapabilities::Setting("apace_workspace");
			{
				const std::lock_guard<std::mutex> lock(targetMutex);
				targetWorkspace = options.workspace;
			}
			const std::string settingsProgram = RedSquirrelCapabilities::Setting("apace_program");
			const ApaceRunner::ProgramChoice choice = ApaceRunner::FindProgram(settingsProgram, Variable("APACE_DIR"), OwnFolder());   // reads the disk
			{
				std::scoped_lock lock(*guard);
				*chosenNow = choice;
			}
			options.program = choice.program;
			options.catalogFile = UserDataFolder() / "apace-processes.json";
			service->Configure(options);
			request(*service);
		});
	}

	void GUI_RedSquirrelApaceLink::MarkRunCard(std::size_t index)
	{
		runCard = index;
		hasRunCard = true;
		liveCard = index;
		hasLiveCard = true;
		CardState& card = cards[index];
		card.awaitingEnd = true;
		card.finished = false;
		card.hasReport = false;   // the report of an earlier run of this card is not this run's
		card.reportBefore = service->RunReport();
	}

	void GUI_RedSquirrelApaceLink::RunProcess(const std::string& process)
	{
		for (auto card = cards.rbegin(); card != cards.rend(); ++card)
			if (SameName(card->second.wanted, process))
			{
				MarkRunCard(card->first);
				break;
			}
		service->Watch(process);
		Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
	}

	Json GUI_RedSquirrelApaceLink::StateJson() const
	{
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const std::shared_ptr<const ApaceRunReport> report = service->RunReport();
		std::string nodeError;
		for (const ApaceNodeRow& node : snapshot->watched.nodes)
			if (!node.error.empty())
				nodeError = node.error;
		Json state = { { "apace_link_ready", snapshot->reachable ? "yes" : "no" }, { "apace_link_simulation", snapshot->app.simulation ? "on" : "off" },
			{ "apace_link_on_hardware", std::to_string(snapshot->app.resourcesOnHardware) },
			{ "apace_link_run", report->started ? "started" : report->failure.empty() ? "none" : "failed" }, { "apace_link_node_error", nodeError.empty() ? "none" : "yes" },
			{ "apace_link_last_result", snapshot->log.empty() ? std::string("none") : ApaceCommandOutcomeName(snapshot->log.back().outcome) },
			{ "apace_link_connect", connectPhase == ConnectPhase::Hidden ? "hidden" : connectPhase == ConnectPhase::Ask ? "ask" : connectPhase == ConnectPhase::Connecting ? "connecting"
				: connectPhase == ConnectPhase::Connected ? "connected" : "failed" } };
		for (const ApaceProcessRow& row : snapshot->processes)
			state["apace_process_" + row.name] = ApaceStateLabel(row.state);   // apace_process_DemoRun=Done
		// The run cards of the chat: how many, and what the first one shows (its rows must not change while a later card runs).
		std::string stillActive;
		for (const std::string& name : snapshot->stillActive)
			stillActive += (stillActive.empty() ? "" : ",") + name;
		state["apace_link_stalled"] = snapshot->stalled ? "yes" : "no";
		state["apace_link_still_active"] = stillActive.empty() ? std::string("none") : stillActive;
		state["apace_link_auto_reset"] = lastAutoReset.empty() ? std::string("none") : lastAutoReset;
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		state["apace_catalog"] = !catalog->Known() ? std::string("none") : catalog->fromCache ? "kept" : catalog->simulator ? "simulator" : "live";
		state["apace_catalog_count"] = std::to_string(catalog->names.size());
		state["apace_suggestions"] = std::to_string(suggestShown);
		state["apace_did_you_mean"] = lastDidYouMean.empty() ? std::string("none") : lastDidYouMean;
		state["apace_card_last_stop"] = lastCardStop.empty() ? std::string("none") : lastCardStop;
		state["apace_link_revealed"] = lastRevealedStep.empty() ? std::string("none") : lastRevealedStep;
		state["apace_property_process"] = lastProcessProperty.empty() ? std::string("none") : lastProcessProperty;
		static const char* const kStatusNames[] = { "not_connected", "simulator", "simulation", "not_in_simulation" };
		state["apace_status_chip"] = kStatusNames[StatusOf(*snapshot)];
		state["apace_card_count"] = std::to_string(cards.size());
		std::string firstNodes;
		if (!cards.empty())
			for (const ApaceNodeRow& node : cards.begin()->second.nodes.nodes)
				firstNodes += (firstNodes.empty() ? "" : ",") + ApaceStateLabel(node.state);
		state["apace_card_first_nodes"] = firstNodes.empty() ? std::string("none") : firstNodes;
		state["apace_card_first_live"] = (!cards.empty() && hasLiveCard && liveCard == cards.begin()->first) ? "yes" : "no";
		return state;
	}

	bool GUI_RedSquirrelApaceLink::DrawProcessList(const RedSquirrelTheme& theme, const std::vector<ApaceProcessRow>& processes, std::string& selected, float height)
	{
		bool picked = false;
		if (ImGui::BeginChild("##apaceProcesses", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
		{
			if (processes.empty())
				ImGui::TextDisabled("No process listed.");
			if (!processes.empty() && ImGui::BeginTable("##apaceProcessTable", 2, ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Process", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(110.0f));
				for (const ApaceProcessRow& row : processes)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					if (MotionSelectable((row.name + "##apaceProcess").c_str(), selected == row.name, ImGuiSelectableFlags_SpanAllColumns))
					{
						selected = row.name;
						picked = true;
					}
					ImGui::TableNextColumn();
					const std::string label = ApaceStateLabel(row.state) + (row.active && row.paused ? " (paused)" : "");
					ImGui::TextColored(ToVec4(theme.Get(StateTone(row.state))), "%s", label.c_str());
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
		return picked;
	}

	void GUI_RedSquirrelApaceLink::DrawNodeList(const RedSquirrelTheme& theme, const ApaceProcessDetail& detail, float height)
	{
		if (ImGui::BeginChild("##apaceNodes", ImVec2(0.0f, height), ImGuiChildFlags_Borders))
		{
			if (!detail.known)
				ImGui::TextDisabled("No node states yet.");
			if (detail.known && ImGui::BeginTable("##apaceNodeTable", 3, ImGuiTableFlags_RowBg))
			{
				ImGui::TableSetupColumn("Node", ImGuiTableColumnFlags_WidthStretch);
				ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(120.0f));
				ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(90.0f));
				for (const ApaceNodeRow& node : detail.nodes)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(node.name.c_str());
					if (!node.error.empty())
						TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", node.error.c_str());
					ImGui::TableNextColumn();
					ImGui::TextDisabled("%s", node.type.c_str());
					ImGui::TableNextColumn();
					ImGui::TextColored(ToVec4(theme.Get(StateTone(node.state))), "%s", ApaceStateLabel(node.state).c_str());
				}
				ImGui::EndTable();
			}
		}
		ImGui::EndChild();
	}

	bool GUI_RedSquirrelApaceLink::DrawStatusChip(const RedSquirrelTheme& theme)
	{
		// A glance every few seconds keeps the chip right while no card or page keeps the state polled.
		const double now = ImGui::GetTime();
		if (now - lastGlance > 5.0)
		{
			lastGlance = now;
			service->RequestPoll();
		}
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const int status = StatusOf(*snapshot);
		static const char* const kLabels[] = { "not connected##apaceStatusChip", "SIMULATOR##apaceStatusChip", "APACE \xC2\xB7 simulation##apaceStatusChip",
			"APACE \xC2\xB7 not in simulation##apaceStatusChip" };
		static const Token kTones[] = { Token::TextMuted, Token::Warning, Token::Success, Token::Warning };
		PillStyle style = TintedPill(theme, kTones[status], 0.16f);
		const bool clicked = DrawPill(theme, kLabels[status], style);
		if (status == 1)
		{
			// Striped: the stand-in must never be taken for APACE.
			const ImVec2 from = ImGui::GetItemRectMin();
			const ImVec2 to = ImGui::GetItemRectMax();
			ImVec4 stripe = ToVec4(theme.Get(Token::Warning));
			stripe.w = 0.28f;
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->PushClipRect(from, to, true);
			const float height = to.y - from.y;
			for (float x = from.x - height; x < to.x; x += theme.metrics.Scaled(9.0f))
				drawList->AddLine(ImVec2(x, to.y), ImVec2(x + height, from.y), ImGui::GetColorU32(stripe), theme.metrics.Scaled(2.0f));
			drawList->PopClipRect();
		}
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", status == 0 ? "APACE does not answer on this PC. Click for the APACE section." : status == 1 ? "The stand-in answers, not APACE."
				: status == 2 ? "APACE is in global simulation with nothing on hardware: runs are allowed." : "APACE is not fully in simulation: runs are refused.");
		if (clicked && openSection)
			openSection();
		return clicked;
	}

	void GUI_RedSquirrelApaceLink::DrawStateChips(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot) const
	{
		const ApaceAppState& app = snapshot.app;
		const_cast<GUI_RedSquirrelApaceLink*>(this)->DrawStatusChip(theme);
		ImGui::SameLine();
		if (snapshot.reachable && app.known)
		{
			if (app.resourcesOnHardware > 0)
				Chip(theme, std::to_string(app.resourcesOnHardware) + " on hardware##apaceChipSim", Token::Warning);
			Chip(theme, "licence " + (app.licence.empty() ? std::string("unknown") : app.licence) + "##apaceChipLicence", app.licenceValid ? Token::Success : Token::Error);
			Chip(theme, (app.loggedIn ? "logged in" : "no login") + std::string("##apaceChipLogin"), app.loggedIn ? Token::Success : Token::Warning);
		}
		else if (snapshot.reachable)
		{
			Chip(theme, std::string(kApaceUnsupportedText) + "##apaceChipOld", Token::Warning);
		}
		ImGui::NewLine();
	}

	void GUI_RedSquirrelApaceLink::DrawRunCard(const RedSquirrelTheme& theme, const std::string& asked, std::size_t index)
	{
		service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		CardState& card = cards[index];
		std::string& picked = card.picked;
		const std::string wanted = picked.empty() ? asked : picked;
		card.wanted = wanted;
		if (!card.seen)
		{
			// A card that appears becomes the live one; every other card keeps what it last showed.
			card.seen = true;
			liveCard = index;
			hasLiveCard = true;
			if (!wanted.empty())
				service->Watch(wanted);
		}
		const bool live = hasLiveCard && liveCard == index;
		// The chain's report belongs to the card whose Run asked for it; that card keeps its own copy.
		const std::shared_ptr<const ApaceRunReport> shared = service->RunReport();
		if (hasRunCard && runCard == index && shared != card.reportBefore && !shared->asked.empty() && SameName(shared->asked, wanted))
		{
			card.report = *shared;
			card.hasReport = true;
		}
		const ApaceRunReport* report = &card.report;
		const bool mine = card.hasReport;
		const std::string process = (mine && !report->process.empty()) ? report->process : wanted;
		// New node states only for the live card, and only a complete snapshot of its own process: the rows stay
		// until then, they are never cleared first.
		if (live && !card.finished && snapshot->watched.known && SameName(snapshot->watched.name, process))
			card.nodes = snapshot->watched;
		// This card's own run: when its process is over and the card shows that end, the states are frozen. If APACE
		// still holds the execution (it blocks closing APACE and editing graphs), the link resets it, as it started it.
		if (card.awaitingEnd && mine && !report->started && !report->failure.empty())
			card.awaitingEnd = false;   // the chain stopped before the start
		if (card.awaitingEnd && mine && report->started)
			for (const ApaceProcessRow& row : snapshot->processes)
				if (row.name == process && ApaceStateIsOver(row.state) && card.nodes.state == row.state)
				{
					card.awaitingEnd = false;
					card.finished = true;
					if (std::find(snapshot->stillActive.begin(), snapshot->stillActive.end(), process) != snapshot->stillActive.end())
					{
						service->RequestCommand("process.reset " + process);
						lastAutoReset = process;
					}
				}

		ImGui::PushID(static_cast<int>(index));
		BeginCard(theme);
		ImGui::Text(ICON_FA_PLAY "  Run %s in APACE", process.empty() ? "a process" : process.c_str());
		DrawStateChips(theme, *snapshot);

		// The five steps, always five rows.
		static const char* const kSteps[] = { "APACE is running", "Find the process", "Check APACE's state", "Simulation is on", "Start the process" };
		for (std::size_t step = 0; step < 5; ++step)
		{
			const ApaceRunStep::State state = (mine && step < report->steps.size()) ? report->steps[step].state : ApaceRunStep::State::Pending;
			const char* icon = (state == ApaceRunStep::State::Done) ? ICON_FA_CHECK : (state == ApaceRunStep::State::Failed) ? ICON_FA_XMARK : ICON_FA_MINUS;
			const Token tone = (state == ApaceRunStep::State::Done) ? Token::Success : (state == ApaceRunStep::State::Failed) ? Token::Error : Token::TextMuted;
			ImGui::TextColored(ToVec4(theme.Get(tone)), "%s  %s", icon, kSteps[step]);
			if (mine && step < report->steps.size() && !report->steps[step].detail.empty())
			{
				ImGui::SameLine();
				ImGui::TextDisabled("%s", report->steps[step].detail.c_str());
			}
		}

		// Several processes fit, or none was named: pick one. Otherwise the nodes of the process, live.
		const bool mustPick = process.empty() || (mine && !report->choices.empty() && report->process.empty());
		// A name APACE does not list, by the names fetched at connect: offer the closest ones instead of the whole list.
		const std::shared_ptr<const ApaceProcessCatalog> catalog = service->Catalog();
		std::vector<std::string> closest;
		if (!wanted.empty() && catalog->Known() && SuggestApaceProcesses(wanted, catalog->names, 1).empty())
			closest = ClosestApaceProcesses(wanted, catalog->names, 3);
		else if (!wanted.empty() && catalog->Known() && !catalog->Has(wanted) && mine && report->process.empty())
			closest = ClosestApaceProcesses(wanted, catalog->names, 3);
		const float listHeight = theme.metrics.Scaled(150.0f);
		BeginSteadyHeight("apaceCardBody");
		if (!closest.empty())
		{
			ImGui::Text("APACE has no process called %s. Did you mean ...?", wanted.c_str());
			lastDidYouMean.clear();
			for (const std::string& name : closest)
			{
				lastDidYouMean += (lastDidYouMean.empty() ? "" : ",") + name;
				if (MotionButton((name + "##apaceDidYouMean").c_str()))
				{
					picked = name;   // the card runs this one from now on
					card.hasReport = false;
					card.nodes = ApaceProcessDetail();
					liveCard = index;
					hasLiveCard = true;
					service->Watch(name);
				}
				ImGui::SameLine();
			}
			ImGui::NewLine();
			ImGui::Dummy(ImVec2(0.0f, listHeight - ImGui::GetFrameHeightWithSpacing() * 2.0f));
		}
		else if (mustPick)
		{
			ImGui::TextDisabled("Which process?");
			if (DrawProcessList(theme, snapshot->processes, picked, listHeight))
			{
				liveCard = index;
				hasLiveCard = true;
				card.nodes = ApaceProcessDetail();
				service->Watch(picked);
			}
		}
		else
		{
			DrawNodeList(theme, card.nodes, listHeight);
		}
		EndSteadyHeight(listHeight);

		const bool busy = service->Busy() && mine && !report->started && report->failure.empty();
		ImGui::BeginDisabled(process.empty() || busy);
		// While APACE's window is held the same button is the retry.
		if (MotionButton(snapshot->stalled ? ICON_FA_ROTATE "  Retry##apaceCardRun" : ICON_FA_PLAY "  Run##apaceCardRun"))
		{
			if (!snapshot->reachable)
				OpenConnect(ConnectPhase::Connecting);   // pressing Run was the question: show APACE being reached
			MarkRunCard(index);
			service->Watch(process);
			Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
		}
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(process.empty() || !snapshot->reachable);
		if (MotionButton(ICON_FA_PAUSE "  Pause##apaceCardPause"))
			service->RequestCommand("process.pause " + process);
		if (card.awaitingEnd)
		{
			// Only on the card whose process runs. Stop goes at once; Abort asks first, inside the card.
			ImGui::SameLine();
			if (MotionButton(ICON_FA_STOP "  Stop##apaceCardStop"))
			{
				card.confirmAbort = false;
				StopFromCard(process, false, *snapshot);
			}
			ImGui::SameLine();
			if (MotionButton("Abort##apaceCardAbort"))
				card.confirmAbort = true;
		}
		else
		{
			card.confirmAbort = false;
		}
		ImGui::SameLine();
		if (MotionButton(ICON_FA_ROTATE_LEFT "  Reset all##apaceCardReset"))
			service->RequestCommand("process.resetall");
		ImGui::EndDisabled();
		ImGui::SameLine();
		if (card.confirmAbort)
		{
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "Abort every axis now?");
			ImGui::SameLine();
			if (MotionButton("Abort##apaceCardAbortYes"))
			{
				card.confirmAbort = false;
				StopFromCard(process, true, *snapshot);
			}
			ImGui::SameLine();
			if (MotionButton("Keep running##apaceCardAbortNo"))
				card.confirmAbort = false;
		}
		else if (!snapshot->stillActive.empty())
		{
			// APACE still holds an execution that is over: say which, and offer the reset that clears it.
			std::string names;
			for (const std::string& name : snapshot->stillActive)
				names += (names.empty() ? "" : ", ") + name;
			ImGui::TextColored(ToVec4(theme.Get(Token::Warning)), "APACE still has %s active", names.c_str());
			ImGui::SameLine();
			if (MotionButton("Reset##apaceCardResetActive"))
				for (const std::string& name : snapshot->stillActive)
					service->RequestCommand("process.reset " + name);
		}
		else
		{
			ImGui::TextDisabled(snapshot->reachable ? "state polled" : "waiting for APACE");
		}

		// One reserved line for why it stopped, so the card keeps its height.
		const std::string failure = snapshot->stalled ? std::string(kApaceStalledText) : mine ? report->failure : std::string();
		TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", failure.empty() ? " " : failure.c_str());
		EndCard(theme);
		ImGui::PopID();
		DrawConnectWindow(theme);
	}

	void GUI_RedSquirrelApaceLink::OpenConnect(ConnectPhase phase)
	{
		service->ClearStartProblem();
		connectPhase = phase;
		connectSince = ImGui::GetTime();
		connectFocus = true;
	}

	void GUI_RedSquirrelApaceLink::DrawConnectWindow(const RedSquirrelTheme& theme)
	{
		if (connectPhase == ConnectPhase::Hidden || connectDrawnFrame == ImGui::GetFrameCount())
			return;
		connectDrawnFrame = ImGui::GetFrameCount();
		service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		const double now = ImGui::GetTime();
		// The whole of it takes under two seconds when APACE answers at once: 0.6 s of reaching, 1.1 s of being glad.
		if (connectPhase == ConnectPhase::Connecting)
		{
			const std::string problem = service->LastStartProblem();
			if (snapshot->reachable && now - connectSince > 0.6)
			{
				connectPhase = ConnectPhase::Connected;
				connectSince = now;
			}
			else if (!snapshot->reachable && !problem.empty() && now - connectSince > 0.5)
			{
				connectPhase = ConnectPhase::Failed;
				connectSince = now;
			}
		}
		else if (connectPhase == ConnectPhase::Connected && now - connectSince > 1.1)
		{
			connectPhase = ConnectPhase::Hidden;
			return;
		}
		const float since = static_cast<float>(now - connectSince);

		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		const ImVec2 size(theme.metrics.Scaled(400.0f), theme.metrics.Scaled(236.0f));
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(size);
		if (connectFocus)
			ImGui::SetNextWindowFocus();
		connectFocus = false;
		if (ImGui::Begin("Connect to APACE##apaceConnect", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoScrollbar))
		{
			// The picture: the squirrel on the left, APACE on the right, and what travels between them.
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const ImVec2 origin = ImGui::GetCursorScreenPos();
			const float width = ImGui::GetContentRegionAvail().x;
			const float figure = theme.metrics.Scaled(76.0f);
			const float rowHeight = theme.metrics.Scaled(92.0f);
			const bool connected = connectPhase == ConnectPhase::Connected;
			const bool failed = connectPhase == ConnectPhase::Failed;
			const squirrel::State pose = connected ? squirrel::State::Done : failed ? squirrel::State::Failed
				: connectPhase == ConnectPhase::Connecting ? squirrel::State::Working : squirrel::State::Idle;
			DrawSquirrel(drawList, ImVec2(origin.x + theme.metrics.Scaled(6.0f), origin.y + (rowHeight - figure) * 0.5f), figure, pose, theme, now, since);

			// APACE's side: a plain badge that swells once when the connection is there.
			const float swell = connected ? 1.0f + 0.14f * std::sin(3.14159f * (std::min)(since / 0.45f, 1.0f)) : 1.0f;
			const ImVec2 badgeHalf(theme.metrics.Scaled(54.0f) * swell, theme.metrics.Scaled(24.0f) * swell);
			const ImVec2 badgeCentre(origin.x + width - theme.metrics.Scaled(64.0f), origin.y + rowHeight * 0.5f);
			const ImU32 tone = ImGui::GetColorU32(ToVec4(theme.Get(connected ? Token::Success : failed ? Token::Error : Token::Accent)));
			const ImU32 quiet = ImGui::GetColorU32(ToVec4(theme.Get(Token::TextMuted)));
			drawList->AddRectFilled(ImVec2(badgeCentre.x - badgeHalf.x, badgeCentre.y - badgeHalf.y), ImVec2(badgeCentre.x + badgeHalf.x, badgeCentre.y + badgeHalf.y),
				ImGui::GetColorU32(ToVec4(theme.Get(Token::Surface1))), theme.metrics.Scaled(10.0f));
			drawList->AddRect(ImVec2(badgeCentre.x - badgeHalf.x, badgeCentre.y - badgeHalf.y), ImVec2(badgeCentre.x + badgeHalf.x, badgeCentre.y + badgeHalf.y), tone,
				theme.metrics.Scaled(10.0f), 0, theme.metrics.Scaled(2.0f));
			const ImVec2 nameSize = ImGui::CalcTextSize("APACE");
			drawList->AddText(ImVec2(badgeCentre.x - nameSize.x * 0.5f, badgeCentre.y - nameSize.y * 0.5f), tone, "APACE");

			// Between them: dots on their way while connecting, one solid line once connected, a gap when it failed.
			const float from = origin.x + figure + theme.metrics.Scaled(18.0f);
			const float to = badgeCentre.x - badgeHalf.x - theme.metrics.Scaled(12.0f);
			const float lineY = origin.y + rowHeight * 0.5f;
			if (connected)
			{
				const float reach = (std::min)(since / 0.25f, 1.0f);
				drawList->AddLine(ImVec2(from, lineY), ImVec2(from + (to - from) * reach, lineY), tone, theme.metrics.Scaled(3.0f));
			}
			else
			{
				const int dots = 6;
				for (int dot = 0; dot < dots; ++dot)
				{
					float along = static_cast<float>(dot) / static_cast<float>(dots);
					if (connectPhase == ConnectPhase::Connecting)
						along = std::fmod(along + static_cast<float>(now - connectSince) / 0.9f, 1.0f);   // one crossing in 0.9 s
					if (failed && dot >= dots / 2)
						continue;   // the dots stop half way
					const float bright = connectPhase == ConnectPhase::Connecting ? 0.35f + 0.65f * along : 0.45f;
					ImVec4 colour = ToVec4(theme.Get(failed ? Token::Error : connectPhase == ConnectPhase::Connecting ? Token::Accent : Token::TextMuted));
					colour.w *= bright;
					drawList->AddCircleFilled(ImVec2(from + (to - from) * along, lineY), theme.metrics.Scaled(3.5f), ImGui::GetColorU32(colour));
				}
			}
			(void)quiet;
			ImGui::Dummy(ImVec2(width, rowHeight));

			// One line of text, always the same height, then the buttons.
			const std::string port = std::to_string(linkPort.load());
			const std::string problem = service->LastStartProblem();
			const std::string line = connectPhase == ConnectPhase::Ask ? "Start APACE with remote control on port " + port + " and connect?"
				: connectPhase == ConnectPhase::Connecting ? "Reaching APACE on port " + port + " ..."
				: connected ? std::string("Connected to APACE.") : (problem.empty() ? std::string("APACE could not be reached.") : problem);
			ImGui::BeginChild("##apaceConnectText", ImVec2(0.0f, theme.metrics.Scaled(54.0f)));
			TextColoredWrapped(ToVec4(theme.Get(connected ? Token::Success : failed ? Token::Error : Token::Text)), "%s", line.c_str());
			ImGui::EndChild();
			if (connectPhase == ConnectPhase::Ask)
			{
				if (MotionButton(ICON_FA_PLUG "  Connect##apaceConnectYes"))
				{
					OpenConnect(ConnectPhase::Connecting);
					Ask([](ApaceLinkService& link) { link.RequestStart(); });
				}
				ImGui::SameLine();
				if (MotionButton("Cancel##apaceConnectNo"))
					connectPhase = ConnectPhase::Hidden;
			}
			else if (!connected)
			{
				if (MotionButton(failed ? "Close##apaceConnectClose" : "Hide##apaceConnectClose"))
					connectPhase = ConnectPhase::Hidden;   // hiding does not stop the start; the page shows how it goes
			}
		}
		ImGui::End();
	}

	void GUI_RedSquirrelApaceLink::DrawPage(const RedSquirrelTheme& theme)
	{
		service->Show();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = service->Snapshot();
		ImGui::Spacing();
		ImGui::TextUnformatted("APACE link");
		DrawStateChips(theme, *snapshot);

		const float height = theme.metrics.Scaled(330.0f);
		const float third = ImGui::GetContentRegionAvail().x / 3.0f - theme.metrics.Scaled(6.0f);

		// Left: connection and axes.
		ImGui::BeginChild("##apaceLeft", ImVec2(third, height), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("Connection");
		ApaceRunner::ProgramChoice choice;
		{
			std::scoped_lock lock(*chosenMutex);
			choice = *chosen;
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Program: %s", choice.program.empty() ? "not looked up yet" : (choice.program + " (" + choice.from + ")").c_str());
		const std::string workspace = runner->State().workspace;
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "Workspace: %s", workspace.empty() ? "set when it starts" : workspace.c_str());
		ImGui::BeginDisabled(snapshot->reachable || (service->Busy() && runner->Active()));
		if (MotionButton(ICON_FA_PLAY "  Start##apaceStart"))
			OpenConnect(ConnectPhase::Ask);   // the small window asks, starts APACE and shows the connection
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!snapshot->reachable);
		if (MotionButton(ICON_FA_POWER_OFF "  Close##apaceClose"))
			service->RequestCommand("quit");
		ImGui::SameLine();
		if (MotionButton(ICON_FA_ROTATE "  Restart##apaceRestart"))
			ImGui::OpenPopup("Restart APACE?##apaceRestartAsk");
		ImGui::EndDisabled();
		if (ImGui::BeginPopupModal("Restart APACE?##apaceRestartAsk", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
		{
			if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsAnyItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape, false))
				ImGui::CloseCurrentPopup();   // Esc cancels, but never while a text input or drag is active
			ImGui::TextUnformatted("APACE is closed without saving and started again.\nWhat is not saved in APACE is lost.");
			if (MotionButton("Restart##apaceRestartYes"))
			{
				Ask([](ApaceLinkService& link) { link.RequestRestart(); });
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			ImGui::PushStyleColor(ImGuiCol_Button, ToVec4(theme.Get(Token::Accent)));   // the safe choice is the default: Enter cancels
			if (MotionButton("Cancel##apaceRestartNo"))
				ImGui::CloseCurrentPopup();
			ImGui::PopStyleColor();
			ImGui::SetItemDefaultFocus();
			ImGui::EndPopup();
		}
		TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Close does not save.");
		const std::string startProblem = service->LastStartProblem();
		if (!startProblem.empty())
			TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", startProblem.c_str());

		ImGui::Separator();
		ImGui::Text("Axes (%d)", snapshot->app.axes);
		for (const std::string& axis : snapshot->app.axisNames)
			ImGui::BulletText("%s", axis.c_str());
		ImGui::BeginDisabled(!snapshot->reachable || snapshot->app.axisNames.empty());
		if (MotionButton(ICON_FA_BOLT "  Power all on##apaceAxesOn"))
			for (const std::string& axis : snapshot->app.axisNames)
				service->RequestCommand("axes.cmd " + axis + " PwrOn");
		ImGui::SameLine();
		if (MotionButton(ICON_FA_STOP "  Stop all axes##apaceAxesStop"))
			for (const std::string& axis : snapshot->app.axisNames)
				service->RequestCommand("axes.cmd " + axis + " Stop");
		ImGui::EndDisabled();
		ImGui::EndChild();

		// Middle: processes and the nodes of the selected one.
		ImGui::SameLine();
		ImGui::BeginChild("##apaceMiddle", ImVec2(third, height), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("Processes");
		// The names are fetched when the link connects and on Refresh; without a connection the kept list is offered.
		ImGui::SameLine();
		if (ChipButton(theme, ICON_FA_ROTATE "  Refresh##apaceRefresh"))
			Ask([](ApaceLinkService& link) { link.RequestRefresh(); });
		ImGui::TextDisabled("%s", CatalogLabel(*service->Catalog()).c_str());
		if (DrawProcessList(theme, snapshot->processes, selectedOnPage, theme.metrics.Scaled(90.0f)))
		{
			service->Watch(selectedOnPage);
			hasLiveCard = false;   // the page looks at another process now: the cards keep what they showed
		}
		const std::string process = selectedOnPage;
		ImGui::BeginDisabled(process.empty());
		if (MotionButton("Run##apacePageRun"))
			Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
		ImGui::SameLine();
		if (MotionButton("Pause##apacePagePause"))
			service->RequestCommand("process.pause " + process);
		ImGui::SameLine();
		if (MotionButton("Continue##apacePageContinue"))
			service->RequestCommand("process.continue " + process);
		ImGui::SameLine();
		if (MotionButton("Step##apacePageStep"))
			service->RequestCommand("process.step " + process);
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(!snapshot->reachable);
		if (MotionButton("Reset all##apacePageReset"))
			service->RequestCommand("process.resetall");
		ImGui::EndDisabled();
		const std::shared_ptr<const ApaceRunReport> report = service->RunReport();
		TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", report->failure.empty() ? " " : report->failure.c_str());
		ImGui::Text("Nodes of %s", process.empty() ? "(pick a process)" : process.c_str());
		DrawNodeList(theme, snapshot->watched.name == process ? snapshot->watched : ApaceProcessDetail(), theme.metrics.Scaled(120.0f));
		ImGui::EndChild();

		// Right: what was sent and how it ended.
		ImGui::SameLine();
		ImGui::BeginChild("##apaceRight", ImVec2(0.0f, height), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("Command log");
		if (ImGui::BeginTable("##apaceLogTable", 3, ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthFixed, theme.metrics.Scaled(62.0f));
			ImGui::TableSetupColumn("Sent", ImGuiTableColumnFlags_WidthStretch);
			ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthStretch);
			for (auto record = snapshot->log.rbegin(); record != snapshot->log.rend(); ++record)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::TextDisabled("%s", ClockText(record->at).c_str());
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(record->sent.c_str());   // as asked; the wire word may differ
				ImGui::TableNextColumn();
				const Token tone = (record->outcome == ApaceCommandOutcome::Confirmed) ? Token::Success : (record->outcome == ApaceCommandOutcome::Refused) ? Token::Error : Token::Warning;
				TextColoredWrapped(ToVec4(theme.Get(tone)), "%s: %s", ApaceCommandOutcomeName(record->outcome), record->detail.c_str());
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
		DrawConnectWindow(theme);
	}
}

#endif
