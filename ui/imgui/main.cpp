// The standalone RedSquirrel application. --embed draws only the windows, as inside a host.
// --tour <folder> opens each place in turn, saves a screenshot of it (01-home.png, ...) and quits.

#include <chrono>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#include "imgui.h"

#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelMainWindow.h"
#include "RedSquirrelAppWindow.h"
#include "RedSquirrelVersion.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"

int main(int argc, char** argv)
{
	bool embedded = false;
	std::filesystem::path tourFolder;
	for (int index = 1; index < argc; ++index)
	{
		embedded = embedded || std::string(argv[index]) == "--embed";
		if (std::string(argv[index]) == "--tour" && index + 1 < argc)
			tourFolder = argv[++index];
	}

	redsquirrel::RedSquirrelAppWindow window;
	std::string error;
	const std::string title = std::string("RedSquirrel ") + redsquirrel::kRedSquirrelVersion;
	if (!window.Open(title.c_str(), 1600, 1000, error))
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
	app.SetCanCapture(true);   // this window draws its own frames, so it can read them back
	app.Start();
	app.SetCodeFont(fonts.mono);
	// The tour: a few seconds for the repository to open, then each scene gets time to load before its picture.
	const auto tourScenes = redsquirrel::GUI_RedSquirrelMainWindow::TourScenes();
	std::size_t tourScene = 0;
	double sceneStarted = -1.0;
	const double tourStarted = ImGui::GetTime();
	bool captureAsked = false;
	while (!app.WantQuit() && window.BeginFrame())
	{
		if (embedded)
			app.DrawWindows();
		else
			app.Frame();
		if (!tourFolder.empty())
		{
			const double now = ImGui::GetTime();
			if (tourScene >= tourScenes.size())
			{
				app.EndTour();
				std::printf("RedSquirrel tour: %zu screenshots in %s\n", tourScenes.size(), tourFolder.string().c_str());
				window.RequestClose();
			}
			else if (sceneStarted < 0.0 && now - tourStarted > 4.0)
			{
				app.ShowTourScene(tourScenes[tourScene]);
				sceneStarted = now;
				captureAsked = false;
			}
			else if (sceneStarted >= 0.0 && !captureAsked && now - sceneStarted > 2.5)
			{
				char name[64];
				std::snprintf(name, sizeof(name), "%02zu-%s.png", tourScene + 1, tourScenes[tourScene].c_str());
				window.CaptureNextFrame(tourFolder / name);
				captureAsked = true;
			}
			else if (captureAsked)
			{
				++tourScene;   // the picture was taken at the end of the last frame
				sceneStarted = -1.0;
				if (tourScene < tourScenes.size())
				{
					app.ShowTourScene(tourScenes[tourScene]);
					sceneStarted = now;
					captureAsked = false;
				}
			}
		}
		// A screenshot asked this frame (the camera, an agent, a timer): this frame, cropped to its panel.
		if (const auto shot = app.TakeScreenshot())
			window.CaptureNextFrame(shot->file, static_cast<int>(shot->crop.x), static_cast<int>(shot->crop.y), static_cast<int>(shot->crop.z),
				static_cast<int>(shot->crop.w));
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
