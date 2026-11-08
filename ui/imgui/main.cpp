// The standalone RedSquirrel application. --embed draws only the windows, as inside a host.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "imgui.h"

#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelMainWindow.h"
#include "RedSquirrelAppWindow.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

int main(int argc, char** argv)
{
	bool embedded = false;
	for (int index = 1; index < argc; ++index)
		embedded = embedded || std::string(argv[index]) == "--embed";

	redsquirrel::RedSquirrelAppWindow window;
	std::string error;
	if (!window.Open("RedSquirrel", 1600, 1000, error))
	{
		std::fprintf(stderr, "RedSquirrel: %s\n", error.c_str());
		return 1;
	}
	ImGuiIO& io = ImGui::GetIO();
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
	io.IniFilename = "redsquirrel_layout.ini";
	const redsquirrel::RedSquirrelFonts fonts = redsquirrel::LoadRedSquirrelFonts(io, 16.0f, 15.0f);
	ImGui::StyleColorsDark();

	redsquirrel::LogToFile(redsquirrel::DefaultDataFolder() / "redsquirrel.log");   // a windowed app has no console
	redsquirrel::RedSquirrelBridge bridge;
	redsquirrel::GUI_RedSquirrelMainWindow app(bridge);
	app.Start();
	app.SetCodeFont(fonts.mono);
	while (!app.WantQuit() && window.BeginFrame())
	{
		if (embedded)
			app.DrawWindows();
		else
			app.Frame();
		const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		window.EndFrame(background.x, background.y, background.z);
	}
	// Closing: the window goes at once. Background work (an index run, a watcher's walk, a bridge request) gets a few
	// seconds to stop; whatever still hangs is named in the log and the process ends anyway.
	window.Hide();
	redsquirrel::Log(redsquirrel::LogLevel::Info, "Closing");
	std::thread([]
	{
		std::this_thread::sleep_for(std::chrono::seconds(4));
		redsquirrel::Log(redsquirrel::LogLevel::Warning, "Closing took over 4 s; ending the process");
		std::_Exit(0);
	}).detach();
	return 0;
}
