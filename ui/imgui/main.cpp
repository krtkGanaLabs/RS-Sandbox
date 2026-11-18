// The standalone RedSquirrel application. --embed draws only the windows, as inside a host.
// --tour <folder> opens each place in turn, saves a screenshot of it (01-home.png, ...) and quits.
// --script <file.rsui> [--shots <folder>] clicks through the app as the script says, checks what appears, writes
// report.md, report.json and the screenshots into the folder and quits; the exit code is the number of failed steps.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelMainWindow.h"
#include <cstring>
#include "RedSquirrelAppWindow.h"
#include "RedSquirrelVersion.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelFolderPicker.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelPendingWork.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelSlowScope.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelUiScript.h"
#include "RedSquirrelActionLog.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelTaskHub.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

int main(int argc, char** argv)
{
	redsquirrel::MarkUiThread();   // this thread draws; the thread checks (RedSquirrelThreads.h) judge IO against it
	bool embedded = false;
	std::filesystem::path tourFolder;
	std::filesystem::path scriptFile;
	std::filesystem::path shotsFolder = "ui-shots";
	std::filesystem::path repositoryFolder;   // --repo: open this repository at start (the Nightly check gives each click script its fixture)
	for (int index = 1; index < argc; ++index)
	{
		const std::string argument = argv[index];
		embedded = embedded || argument == "--embed";
		if (argument == "--tour" && index + 1 < argc)
			tourFolder = argv[++index];
		else if (argument == "--script" && index + 1 < argc)
			scriptFile = argv[++index];
		else if (argument == "--shots" && index + 1 < argc)
			shotsFolder = argv[++index];
		else if (argument == "--repo" && index + 1 < argc)
			repositoryFolder = argv[++index];
	}
	redsquirrel::RedSquirrelUiScript script;
	if (!scriptFile.empty())
	{
		std::string problem;
		if (!script.Load(scriptFile, problem))
		{
			std::fprintf(stderr, "RedSquirrel script: %s\n", problem.c_str());
			// The runner reads report.md: a script that does not load fails there with its line, not silently.
			std::error_code ignored;
			std::filesystem::create_directories(shotsFolder, ignored);
			std::ofstream(shotsFolder / "report.md") << "# " << scriptFile.filename().string() << ": 0 passed, 1 failed\n\n"
				<< "| 0 | load | **FAIL** | " << problem << " |\n";
			return 2;
		}
		script.SetShotsFolder(shotsFolder);
		std::error_code ignored;
		std::filesystem::create_directories(shotsFolder, ignored);
		redsquirrel::AllowFolderPicker(false);   // a modal system dialog would stop the frames
		redsquirrel::AllowStartSetup(false);     // so would the start setup popup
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
	// The window layout lives with the rest of the person's data, not in whatever folder the app was started from.
	// A layout left there by an older version is taken over once. ImGui keeps the pointer, so the string stays alive.
	static const std::string layoutFile = [] {
		const std::filesystem::path folder = redsquirrel::UserDataFolder();
		const std::filesystem::path layout = folder / "layout.ini";
		std::error_code ignored;
		std::filesystem::create_directories(folder, ignored);
		if (!std::filesystem::exists(layout, ignored) && std::filesystem::exists("redsquirrel_layout.ini", ignored))
			std::filesystem::copy_file("redsquirrel_layout.ini", layout, ignored);
		return redsquirrel::ToUtf8(layout);
	}();
	io.IniFilename = layoutFile.c_str();
	const redsquirrel::RedSquirrelFonts fonts = redsquirrel::LoadRedSquirrelFonts(io, 16.0f, 15.0f);
	ImGui::StyleColorsDark();

	redsquirrel::LogToFile(redsquirrel::DefaultDataFolder() / "redsquirrel.log");   // a windowed app has no console
	redsquirrel::ActionLogConfigure({});   // the action log: <data folder>/actions, one JSON line file per day
	// The core (migrations, the first reads of the database) starts on a thread of its own, so the window is up and
	// answers at once; frames show a splash until it is ready. Everything after this block is as it was.
	redsquirrel::RedSquirrelBridge bridge(redsquirrel::CoreSettings{}, redsquirrel::RedSquirrelBridge::StartMode::Background);
	while (!bridge.CoreReady())
	{
		if (!window.BeginFrame())
			return 0;   // closed while starting: the bridge waits for the core start to end, then stops it
		const ImGuiViewport* viewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		if (ImGui::Begin("##starting", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings
			| ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking))
		{
			ImGui::TextUnformatted("Starting RedSquirrel...");
			ImGui::TextDisabled("Preparing the database and your settings");
		}
		ImGui::End();
		const ImVec4 splashBackground = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		window.EndFrame(splashBackground.x, splashBackground.y, splashBackground.z);
	}
	std::optional<redsquirrel::GUI_RedSquirrelMainWindow> appStorage;
	appStorage.emplace(bridge);
	redsquirrel::GUI_RedSquirrelMainWindow& app = *appStorage;
	app.SetCanCapture(true);   // this window draws its own frames, so it can read them back
	app.Start();
	if (!repositoryFolder.empty())
		bridge.OpenRepository(redsquirrel::ToUtf8(repositoryFolder), "");
	app.SetCodeFont(fonts.mono);
	if (!scriptFile.empty())
	{
		redsquirrel::RedSquirrelUiScript::Install();
		script.SetActions({ [&app](const std::string& place) { app.ShowScriptPlace(place); },
			[&app](const std::string& scene) { app.ShowTourScene(scene); },
			[&app](const std::string& id, const std::vector<std::pair<std::string, std::string>>& arguments, bool person) { return app.RunScriptAction(id, arguments, person); },
			[&app] { return app.UiStateText(); },
			[] { return redsquirrel::PendingWork::Busy(); } });
	}
	const double scriptStarted = ImGui::GetTime();
	// The tour: a few seconds for the repository to open, then each scene gets time to load before its picture.
	const auto tourScenes = redsquirrel::GUI_RedSquirrelMainWindow::TourScenes();
	std::size_t tourScene = 0;
	double sceneStarted = -1.0;
	const double tourStarted = ImGui::GetTime();
	bool captureAsked = false;
	while (!app.WantQuit() && window.BeginFrame())
	{
		// The last guard: an error thrown while drawing (the database busy during an index run, say) is logged and
		// the frame's open windows are closed again, so the app keeps running instead of ending.
		ImGuiErrorRecoveryState recovery;
		ImGui::ErrorRecoveryStoreState(&recovery);
		redsquirrel::SlowFrames::Begin();   // names what a slow frame spent its time on
		try
		{
			if (embedded)
				app.DrawWindows();
			else
				app.Frame();
		}
		catch (const std::exception& problem)
		{
			redsquirrel::Log(redsquirrel::LogLevel::Error, std::string("A frame stopped: ") + problem.what());
			ImGuiIO& recoveryIo = ImGui::GetIO();
			const bool assertBefore = recoveryIo.ConfigErrorRecoveryEnableAssert;
			recoveryIo.ConfigErrorRecoveryEnableAssert = false;   // closing what the frame left open is expected here
			ImGui::ErrorRecoveryTryToRecoverState(&recovery);
			recoveryIo.ConfigErrorRecoveryEnableAssert = assertBefore;
		}
		if (app.GearRecording())
		{
			// GEAR Record: the items drawn this frame say what was pressed; a click's picture is written on a worker thread.
			redsquirrel::RedSquirrelUiScript::Install();   // the item hooks, once (a script put them in already)
			if (const auto clickShot = app.GearAfterFrame(redsquirrel::RedSquirrelUiScript::DrawnItems()))
				window.CaptureNextFrameInBackground(*clickShot);
		}
		if (!tourFolder.empty())
		{
			const double now = ImGui::GetTime();
			if (tourScene >= tourScenes.size())
			{
				app.EndTour();
				std::printf("RedSquirrel tour: %zu screenshots in %s\n", tourScenes.size(), tourFolder.string().c_str());
				window.RequestClose();
			}
			else if (sceneStarted < 0.0 && (now - tourStarted < 4.0 || (!app.TourReady(std::filesystem::current_path().string()) && now - tourStarted < 900.0)))
			{
				// the repository opens and, the first time, is indexed (up to 15 minutes) before the first picture
			}
			else if (sceneStarted < 0.0)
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
		if (!scriptFile.empty() && ImGui::GetTime() - scriptStarted > 3.0)   // the repository and its index open first
		{
			if (const auto shot = script.AfterFrame(ImGui::GetTime()))
			{
				// The picture is read in this frame (a driver stall in present); the PNG is encoded on a Background task.
				window.CaptureNextFrameInBackground(*shot, false);
				script.NoteCapture();
			}
			if (script.Done())
			{
				window.WaitForPictures();
				script.CompareScreenshots();   // the golden pictures, now that every PNG is written
				const std::filesystem::path report = script.WriteReport();
				std::printf("RedSquirrel script: %d passed, %d failed, report in %s\n", script.Passed(), script.Failed(), report.string().c_str());
				window.RequestClose();
			}
		}
		// A screenshot asked this frame (the camera, an agent, a timer): this frame, cropped to its panel.
		if (const auto shot = app.TakeScreenshot())
			window.CaptureNextFrame(shot->file, static_cast<int>(shot->crop.x), static_cast<int>(shot->crop.y), static_cast<int>(shot->crop.z),
				static_cast<int>(shot->crop.w));
		const ImVec4 background = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
		{
			// The title bar and border follow the theme: once after the window opens, then whenever the colours change (light/dark).
			const ImVec4 caption = ImGui::GetStyle().Colors[ImGuiCol_MenuBarBg];
			const ImVec4 border = ImGui::GetStyle().Colors[ImGuiCol_Border];
			const ImVec4 text = ImGui::GetStyle().Colors[ImGuiCol_Text];
			const bool darkFrame = ((background.x + background.y + background.z) / 3.0f) < 0.5f;
			static bool frameThemeApplied = false;
			static bool lastDarkFrame = true;
			static ImVec4 lastCaption, lastText, lastBorder;
			if (!frameThemeApplied || darkFrame != lastDarkFrame || std::memcmp(&caption, &lastCaption, sizeof(ImVec4)) != 0
				|| std::memcmp(&text, &lastText, sizeof(ImVec4)) != 0 || std::memcmp(&border, &lastBorder, sizeof(ImVec4)) != 0)
			{
				window.ApplyFrameTheme(darkFrame, caption, text, border);
				frameThemeApplied = true;
				lastDarkFrame = darkFrame; lastCaption = caption; lastText = text; lastBorder = border;
			}
		}
		{
			const redsquirrel::SlowScope present("present");
			window.EndFrame(background.x, background.y, background.z);
		}
		// A frame over 100 ms is one Warning line with the slowest scopes (panel draws, database calls on this thread).
		std::vector<redsquirrel::SlowFrames::Entry> slowest;
		const double frameMilliseconds = redsquirrel::SlowFrames::End(slowest);
		if (!scriptFile.empty())
		{
			// The freeze watch of the click script reads the frame's own measurement, not the log line.
			const redsquirrel::SlowFrames::Entry waited = redsquirrel::SlowFrames::LastWait();
			std::string where = "frame";
			for (const auto& entry : slowest)
				if (entry.name.rfind("draw ", 0) == 0)
				{
					where = entry.name.substr(5);
					break;
				}
			script.NoteFrame(ImGui::GetTime(), frameMilliseconds, waited.name, waited.milliseconds, where);
		}
		if (frameMilliseconds > 100.0)
		{
			std::string place = "frame";
			std::string detail;
			for (const auto& entry : slowest)
			{
				if (detail.empty() && entry.name.rfind("draw ", 0) == 0)
					place = entry.name.substr(5);
				detail += "; " + entry.name + " " + std::to_string(static_cast<int>(entry.milliseconds + 0.5)) + " ms x" + std::to_string(entry.calls);
			}
			redsquirrel::Log(redsquirrel::LogLevel::Warning, "Slow frame " + std::to_string(static_cast<int>(frameMilliseconds + 0.5)) + " ms in " + place + detail);
		}
	}
	// Closing: the window goes at once. Background work (an index run, a watcher's walk, a bridge request) gets a few
	// seconds to stop; whatever still hangs is named in the log and the process ends anyway.
	window.Hide();
	redsquirrel::Log(redsquirrel::LogLevel::Info, "Closing");
	// Everything the person changed since the last autosave, before anything else can hang.
	app.SaveUserData();
	ImGui::SaveIniSettingsToDisk(io.IniFilename);
	const int exitCode = scriptFile.empty() ? 0 : (std::min)(script.Failed(), 100);
	std::thread([exitCode]
	{
		std::this_thread::sleep_for(std::chrono::seconds(4));
		// Name what still runs, so the next slow close can be fixed where it hangs.
		std::string still;
		for (const redsquirrel::TaskInfo& task : redsquirrel::TaskHub::Instance().Snapshot().active)
			still += (still.empty() ? "" : "; ") + task.title + " (" + redsquirrel::TaskStateName(task.state) + ", " + redsquirrel::TaskLaneName(task.lane) + ")";
		redsquirrel::Log(redsquirrel::LogLevel::Warning, "Closing took over 4 s; ending the process" + (still.empty() ? std::string() : "; still active: " + still));
		redsquirrel::LogFlush();   // the process ends below without running exit hooks
#ifdef _WIN32
		// _Exit runs DLL detach code, which can wait forever on a lock a stopped thread held; this cannot.
		TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exitCode));
#endif
		std::_Exit(exitCode);
	}).detach();
	return exitCode;
}
