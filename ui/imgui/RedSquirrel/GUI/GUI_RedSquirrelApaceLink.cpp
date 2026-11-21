#include "GUI_RedSquirrelApaceLink.h"

#ifdef REDSQUIRREL_WITH_APACE_LINK

#include <algorithm>
#include <filesystem>
#include <cctype>
#include <cstdlib>
#include <ctime>

#include "GUI_RedSquirrelIcons.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelTaskHub.h"
#include "imgui.h"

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
	}

	void GUI_RedSquirrelApaceLink::StopService()
	{
		redraw.Bump();
		service->Shutdown();
		service->WaitUntilIdle(std::chrono::seconds(5));
	}

	void GUI_RedSquirrelApaceLink::Shutdown()
	{
		StopService();
		// The app ends without destroying its statics, so the runner's destructor never runs: the program it started is
		// ended here, as closing RedSquirrel always ended it. Otherwise it would stay behind, holding its port.
		runner->Stop();
		runner->WaitUntilDone(std::chrono::seconds(5));
	}

	void GUI_RedSquirrelApaceLink::UsePort(int port)
	{
		StopService();   // only the connection changes; a running program is left alone
		redraw = UiTokenSource();
		service = std::make_unique<ApaceLinkService>(TaskHub::Instance(), *runner, MakeApaceTcpTransport(port));
		service->SetOnChanged([token = redraw.Capture()] { UiBackground::Instance().ToUi(token, [] {}); });
		linkPort = port;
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
			const std::string settingsProgram = RedSquirrelCapabilities::Setting("apace_program");
			const ApaceRunner::ProgramChoice choice = ApaceRunner::FindProgram(settingsProgram, Variable("APACE_DIR"), OwnFolder());   // reads the disk
			{
				std::scoped_lock lock(*guard);
				*chosenNow = choice;
			}
			options.program = choice.program;
			service->Configure(options);
			request(*service);
		});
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
			{ "apace_link_last_result", snapshot->log.empty() ? std::string("none") : ApaceCommandOutcomeName(snapshot->log.back().outcome) } };
		for (const ApaceProcessRow& row : snapshot->processes)
			state["apace_process_" + row.name] = ApaceStateLabel(row.state);   // apace_process_DemoRun=Done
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

	void GUI_RedSquirrelApaceLink::DrawStateChips(const RedSquirrelTheme& theme, const ApaceLinkSnapshot& snapshot) const
	{
		const ApaceAppState& app = snapshot.app;
		Chip(theme, snapshot.reachable ? "ready##apaceChipReady" : "not running##apaceChipReady", snapshot.reachable ? Token::Success : Token::TextMuted);
		if (snapshot.reachable && app.user == "simulator")
			Chip(theme, "SIMULATOR, not APACE##apaceChipSimulator", Token::Warning);   // the stand-in says who it is
		if (snapshot.reachable && app.known)
		{
			const std::string simulation = app.simulation ? (app.resourcesOnHardware > 0 ? "simulation, " + std::to_string(app.resourcesOnHardware) + " on hardware" : "simulation")
				: "simulation off";
			Chip(theme, simulation + "##apaceChipSim", (app.simulation && app.resourcesOnHardware == 0) ? Token::Success : Token::Warning);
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
		const std::shared_ptr<const ApaceRunReport> report = service->RunReport();
		std::string& picked = pickedOnCard[index];
		const std::string wanted = picked.empty() ? asked : picked;
		const bool mine = !report->asked.empty() && SameName(report->asked, wanted);   // the last chain was this card's
		const std::string process = (mine && !report->process.empty()) ? report->process : wanted;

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
		const float listHeight = theme.metrics.Scaled(150.0f);
		if (mustPick)
		{
			ImGui::TextDisabled("Which process?");
			if (DrawProcessList(theme, snapshot->processes, picked, listHeight))
				service->Watch(picked);
		}
		else
		{
			if (snapshot->watched.name != process)
				service->Watch(process);
			DrawNodeList(theme, snapshot->watched.name == process ? snapshot->watched : ApaceProcessDetail(), listHeight);
		}

		const bool busy = service->Busy() && mine && !report->started && report->failure.empty();
		ImGui::BeginDisabled(process.empty() || busy);
		if (MotionButton(ICON_FA_PLAY "  Run##apaceCardRun"))
			Ask([process](ApaceLinkService& link) { link.RequestRun(process); });
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::BeginDisabled(process.empty() || !snapshot->reachable);
		if (MotionButton(ICON_FA_PAUSE "  Pause##apaceCardPause"))
			service->RequestCommand("process.pause " + process);
		ImGui::SameLine();
		if (MotionButton(ICON_FA_ROTATE_LEFT "  Reset all##apaceCardReset"))
			service->RequestCommand("process.resetall");
		ImGui::EndDisabled();
		ImGui::SameLine();
		ImGui::TextDisabled(snapshot->reachable ? "state polled" : "waiting for APACE");

		// One reserved line for why it stopped, so the card keeps its height.
		const std::string failure = mine ? report->failure : std::string();
		TextColoredWrapped(ToVec4(theme.Get(Token::Error)), "%s", failure.empty() ? " " : failure.c_str());
		EndCard(theme);
		ImGui::PopID();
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
			Ask([](ApaceLinkService& link) { link.RequestStart(); });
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
			ImGui::TextUnformatted("APACE is closed without saving and started again.\nWhat is not saved in APACE is lost.");
			if (MotionButton("Restart##apaceRestartYes"))
			{
				Ask([](ApaceLinkService& link) { link.RequestRestart(); });
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (MotionButton("Cancel##apaceRestartNo"))
				ImGui::CloseCurrentPopup();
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
		if (DrawProcessList(theme, snapshot->processes, selectedOnPage, theme.metrics.Scaled(90.0f)))
			service->Watch(selectedOnPage);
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
				ImGui::TextUnformatted(record->sent.c_str());
				ImGui::TableNextColumn();
				const Token tone = (record->outcome == ApaceCommandOutcome::Confirmed) ? Token::Success : (record->outcome == ApaceCommandOutcome::Refused) ? Token::Error : Token::Warning;
				TextColoredWrapped(ToVec4(theme.Get(tone)), "%s: %s", ApaceCommandOutcomeName(record->outcome), record->detail.c_str());
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();
	}
}

#endif
