// apace_simulator: a stand-in for APACE's remote control, "SIMULATOR, not APACE". For tests and demos of the APACE link.
//   apace_simulator [--headless] [--port <n>] [--node-ms <n>]
// It prints "listening <port>" once it answers, then the folder it runs in and whether remote control was asked for.
// --headless (or APACE_SIMULATOR_HEADLESS=1, for a launcher that passes no arguments) runs without a window until "quit".

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceTransport.h"
#include "RedSquirrelAppWindow.h"
#include "imgui.h"

namespace
{
	void DrawSimulator(redsquirrel::ApaceSimulator& simulator, int port, std::string& selected, redsquirrel::RedSquirrelAppWindow& window)
	{
		using redsquirrel::ApaceSimulator;
		const ApaceSimulator::View view = simulator.Look();
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(viewport->WorkPos);
		ImGui::SetNextWindowSize(viewport->WorkSize);
		ImGui::Begin("##simulator", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
		ImGui::TextColored(ImVec4(0.94f, 0.54f, 0.29f, 1.0f), "%s", ApaceSimulator::kTitle);
		ImGui::SameLine();
		ImGui::TextDisabled("listening on 127.0.0.1:%d", port);
		ImGui::Separator();

		ImGui::BeginChild("##reports", ImVec2(260.0f, 0.0f), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("What it reports");
		ApaceSimulator::Switches switches = view.switches;
		bool changed = ImGui::Checkbox("Global simulation", &switches.simulation);
		changed |= ImGui::Checkbox("Logged in", &switches.loggedIn);
		changed |= ImGui::Checkbox("Licence valid", &switches.licenceValid);
		changed |= ImGui::Checkbox("One resource on hardware", &switches.resourceOnHardware);
		changed |= ImGui::Checkbox("New verbs available", &switches.newVerbs);
		changed |= ImGui::Checkbox("Answer slowly", &switches.answerSlowly);
		if (changed)
			simulator.SetSwitches(switches);
		ImGui::Spacing();
		ImGui::TextUnformatted("Selected process");
		ImGui::BeginDisabled(selected.empty());
		if (ImGui::Button("Advance one node", ImVec2(-1.0f, 0.0f)))
			simulator.AdvanceOneNode(selected);
		if (ImGui::Button("Fail current node", ImVec2(-1.0f, 0.0f)))
			simulator.FailCurrentNode(selected);
		ImGui::EndDisabled();
		ImGui::Spacing();
		if (ImGui::Button("Exit now", ImVec2(-1.0f, 0.0f)))
			window.RequestClose();
		ImGui::EndChild();

		ImGui::SameLine();
		ImGui::BeginChild("##state", ImVec2(ImGui::GetContentRegionAvail().x * 0.55f, 0.0f), ImGuiChildFlags_Borders);
		ImGui::TextUnformatted("Processes");
		if (ImGui::BeginTable("##processes", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
		{
			for (const ApaceSimulator::SimulatedProcess& process : view.processes)
			{
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				if (ImGui::Selectable(process.name.c_str(), selected == process.name, ImGuiSelectableFlags_SpanAllColumns))
					selected = process.name;
				ImGui::TableNextColumn();
				ImGui::TextUnformatted(process.state.c_str());
			}
			ImGui::EndTable();
		}
		ImGui::Spacing();
		ImGui::Text("Nodes of %s", selected.empty() ? "(none selected)" : selected.c_str());
		if (ImGui::BeginTable("##nodes", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
		{
			for (const ApaceSimulator::SimulatedProcess& process : view.processes)
			{
				if (process.name != selected)
					continue;
				for (const ApaceSimulator::SimulatedNode& node : process.nodes)
				{
					ImGui::TableNextRow();
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(node.name.c_str());
					ImGui::TableNextColumn();
					ImGui::TextDisabled("%s", node.type.c_str());
					ImGui::TableNextColumn();
					ImGui::TextUnformatted(node.state.c_str());
					ImGui::TableNextColumn();
					ImGui::TextWrapped("%s", node.error.c_str());
				}
			}
			ImGui::EndTable();
		}
		ImGui::EndChild();

		ImGui::SameLine();
		ImGui::BeginChild("##requests", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
		ImGui::Text("Requests received (%d)", static_cast<int>(view.requests.size()));
		for (auto request = view.requests.rbegin(); request != view.requests.rend(); ++request)
			ImGui::TextUnformatted(request->c_str());
		ImGui::EndChild();
		ImGui::End();
	}
}

int main(int argumentCount, char** arguments)
{
	const auto variable = [](const char* name)
	{
#ifdef _MSC_VER
#pragma warning(suppress : 4996)   // getenv: read at start only
#endif
		const char* value = std::getenv(name);
		return std::string(value != nullptr ? value : "");
	};
	bool headless = (variable("APACE_SIMULATOR_HEADLESS") == "1");
	int port = (variable("APACE_REMOTE_CONTROL_PORT") == "0") ? 0 : redsquirrel::ApacePortFromEnvironment();   // 0: any free port
	bool portGiven = false;
	int nodeMilliseconds = variable("APACE_SIMULATOR_NODE_MS").empty() ? 4000 : std::atoi(variable("APACE_SIMULATOR_NODE_MS").c_str());
	for (int index = 1; index < argumentCount; ++index)
	{
		const bool hasValue = (index + 1 < argumentCount);
		if (std::strcmp(arguments[index], "--headless") == 0)
			headless = true;
		else if (std::strcmp(arguments[index], "--port") == 0 && hasValue)
		{
			port = std::atoi(arguments[++index]);
			portGiven = true;
		}
		else if (std::strcmp(arguments[index], "--node-ms") == 0 && hasValue)
			nodeMilliseconds = std::atoi(arguments[++index]);
		else
		{
			std::fprintf(stderr, "apace_simulator [--headless] [--port <n>] [--node-ms <n>]\n");
			return 2;
		}
	}
	if (port < 0 || port > 65535 || nodeMilliseconds < 1)
	{
		std::fprintf(stderr, "apace_simulator: the port or the node time is out of range\n");
		return 2;
	}

	// Like APACE: remote control listens only when APACE_REMOTE_CONTROL=1 is in the environment (or a port was given
	// on the command line, for a run by hand).
	const bool listens = portGiven || (variable("APACE_REMOTE_CONTROL") == "1");
	redsquirrel::ApaceSimulator simulator{ std::chrono::milliseconds(nodeMilliseconds) };
	redsquirrel::ApaceSimulatorServer server(simulator);
	std::string error;
	if (listens && !server.Start(port, error))
	{
		std::fprintf(stderr, "apace_simulator: %s\n", error.c_str());
		return 1;
	}
	std::error_code folderError;
	const std::string folderName = std::filesystem::current_path(folderError).filename().string();
	if (listens)
		std::printf("listening %d\n", server.Port());
	else
		std::printf("remote control is off: APACE_REMOTE_CONTROL is not 1\n");
	std::printf("workspace %s\nremote-control %s\n", folderName.c_str(), variable("APACE_REMOTE_CONTROL").c_str());
	std::fflush(stdout);

	if (headless)
	{
		while (!simulator.ExitRequested())
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		return 0;
	}

	redsquirrel::RedSquirrelAppWindow window;
	if (!window.Open(redsquirrel::ApaceSimulator::kTitle, 1100, 620, error))
	{
		std::fprintf(stderr, "apace_simulator: %s\n", error.c_str());
		return 1;
	}
	ImGui::StyleColorsDark();
	std::string selected = "DemoRun";
	while (window.BeginFrame())
	{
		if (simulator.ExitRequested())
			window.RequestClose();
		DrawSimulator(simulator, server.Port(), selected, window);
		const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		window.EndFrame(background.x, background.y, background.z);
	}
	return 0;
}
