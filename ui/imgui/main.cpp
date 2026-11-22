// The standalone RedSquirrel application. --embed draws only the windows, as inside a host.
// --tour <folder> opens each place in turn, saves a screenshot of it (01-home.png, ...) and quits.
// --script <file.rsui> [--shots <folder>] clicks through the app as the script says, checks what appears, writes
// report.md, report.json and the screenshots into the folder and quits; the exit code is the number of failed steps.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <csignal>
#include <cstdio>
#include <exception>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"

#include "GUI_RedSquirrelFonts.h"
#include "GUI_RedSquirrelApaceLink.h"
#include "GUI_RedSquirrelMainWindow.h"
#include <cstring>
#include "RedSquirrelAppWindow.h"
#include "RedSquirrelVersion.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelFolderPicker.h"
#include "RedSquirrelLog.h"
#include "RedSquirrelFocusHub.h"
#include "RedSquirrelPendingWork.h"
#include "RedSquirrelUiBackground.h"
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
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

namespace
{
	// A crash (an access violation, a stack overflow, an exception nothing caught, abort) writes what happened and the
	// stack, with names where the program's symbols are next to it, to the log before the process ends. The walk runs on a
	// thread of its own, so a stack that is used up does not stop it.
	struct CrashWalk
	{
		std::string headline;
		CONTEXT context = {};
		HANDLE crashedThread = nullptr;
	};

	DWORD WINAPI WalkCrashedStack(LPVOID argument)
	{
		CrashWalk& walk = *static_cast<CrashWalk*>(argument);
		const HANDLE process = GetCurrentProcess();
		SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
		SymInitialize(process, nullptr, TRUE);
		char line[512];
		std::string text = "Crashed: " + walk.headline;
		CONTEXT& context = walk.context;
		STACKFRAME64 frame = {};
#if defined(_M_X64)
		const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
		frame.AddrPC.Offset = context.Rip;
		frame.AddrFrame.Offset = context.Rbp;
		frame.AddrStack.Offset = context.Rsp;
#else
		const DWORD machine = IMAGE_FILE_MACHINE_ARM64;
		frame.AddrPC.Offset = context.Pc;
		frame.AddrFrame.Offset = context.Fp;
		frame.AddrStack.Offset = context.Sp;
#endif
		frame.AddrPC.Mode = frame.AddrFrame.Mode = frame.AddrStack.Mode = AddrModeFlat;
		for (int depth = 0; depth < 40; ++depth)
		{
			if (!StackWalk64(machine, process, walk.crashedThread, &frame, &context, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr) || frame.AddrPC.Offset == 0)
				break;
			alignas(SYMBOL_INFO) char buffer[sizeof(SYMBOL_INFO) + 256] = {};
			SYMBOL_INFO* symbol = reinterpret_cast<SYMBOL_INFO*>(buffer);
			symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
			symbol->MaxNameLen = 255;
			DWORD64 displacement = 0;
			std::string name = "?";
			if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol))
				name = symbol->Name;
			IMAGEHLP_LINE64 where = {};
			where.SizeOfStruct = sizeof(where);
			DWORD lineDisplacement = 0;
			std::string place;
			if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &lineDisplacement, &where))
				place = std::string(" (") + where.FileName + ":" + std::to_string(where.LineNumber) + ")";
			std::snprintf(line, sizeof(line), "\n  #%d %p ", depth, reinterpret_cast<void*>(frame.AddrPC.Offset));
			text += line + name + place;
		}
		redsquirrel::Log(redsquirrel::LogLevel::Error, text);
		redsquirrel::LogFlush();
		return 0;
	}

	void WriteCrashLog(const std::string& headline, const CONTEXT& context)
	{
		static volatile LONG writing = 0;
		if (InterlockedExchange(&writing, 1) != 0)
			return;
		CrashWalk walk;
		walk.headline = headline;
		walk.context = context;
		DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &walk.crashedThread, 0, FALSE, DUPLICATE_SAME_ACCESS);
		if (const HANDLE helper = CreateThread(nullptr, 1 << 20, WalkCrashedStack, &walk, 0, nullptr))
		{
			WaitForSingleObject(helper, 8000);
			CloseHandle(helper);
		}
	}

	LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS* info)
	{
		char line[128];
		std::snprintf(line, sizeof(line), "exception 0x%08lX at %p", static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode), info->ExceptionRecord->ExceptionAddress);
		WriteCrashLog(line, *info->ContextRecord);
		return EXCEPTION_CONTINUE_SEARCH;   // the system ends the process as before
	}

	// std::terminate (an exception nothing caught, one thrown out of a noexcept function or a destructor) and abort()
	// do not reach the exception filter.
	void OnTerminate()
	{
		std::string what = "terminate";
		if (const std::exception_ptr pending = std::current_exception())
		{
			try { std::rethrow_exception(pending); }
			catch (const std::exception& problem) { what += std::string(" after an uncaught exception: ") + problem.what(); }
			catch (...) { what += " after an uncaught exception that is not a std::exception"; }
		}
		CONTEXT context = {};
		RtlCaptureContext(&context);
		WriteCrashLog(what, context);
		std::_Exit(3);
	}

	void OnAbort(int)
	{
		CONTEXT context = {};
		RtlCaptureContext(&context);
		WriteCrashLog("abort()", context);
		std::_Exit(3);
	}
}
#endif

// Test only (click scripts): a run started beside the demo repository (--repo .../focus-demo, or fx/focus-demo under the working folder) reads
// Azure DevOps from the recorded replies next to the scripts (tests/ui/fixtures/demo_ado), the same way the queue sets
// ado_replay_folder for a world run (the golden repository: its golden_ado). A setting that is already there stays; a script with the line
// "# fixture: no recorded ado" keeps the repository without Azure DevOps.
static void UseDemoAdoReplayForScript(const std::filesystem::path& scriptFile, const std::filesystem::path& repositoryFolder)
{
	std::error_code ignored;
	std::filesystem::path replayFolder = std::filesystem::absolute(scriptFile, ignored).parent_path() / "fixtures" / "demo_ado";
	const bool besideDemo = repositoryFolder.filename() == "focus-demo" || std::filesystem::is_directory(std::filesystem::current_path(ignored) / "fx" / "focus-demo", ignored);
	// The golden repository ("# fixture: golden") brings its own replies, golden_ado beside focus-demo.
	const std::filesystem::path goldenReplay = repositoryFolder.filename() == "focus-demo" ? repositoryFolder.parent_path() / "golden_ado" : std::filesystem::current_path(ignored) / "fx" / "golden_ado";
	if (std::filesystem::is_directory(goldenReplay, ignored))
		replayFolder = goldenReplay;
	if (!besideDemo || !std::filesystem::is_directory(replayFolder, ignored))
		return;
	std::ifstream scriptText(scriptFile);
	for (std::string line; std::getline(scriptText, line);)
		if (line.rfind("# fixture: no recorded ado", 0) == 0)
			return;
	const std::filesystem::path settingsFile = redsquirrel::UserDataFolder() / "settings.json";
	nlohmann::json document = redsquirrel::ReadJsonWithBackup(settingsFile).value_or(nlohmann::json::object());
	if (!document.is_object())
		return;
	if (!document.contains("settings") || !document["settings"].is_object())
		document["settings"] = nlohmann::json::object();
	if (document["settings"].contains("ado_replay_folder"))
		return;
	if (!document.contains("version"))
		document["version"] = 1;
	document["settings"]["ado_replay_folder"] = replayFolder.generic_string();
	std::filesystem::create_directories(settingsFile.parent_path(), ignored);
	std::ofstream(settingsFile, std::ios::binary | std::ios::trunc) << document.dump(1, '\t');
}

// A last guard for the way out: when the process has not ended `seconds` after this call (a destructor or a join that waits on a
// thread that never answers), it is ended from this thread. The log is flushed first, and on Windows the process is ended without
// the DLL detach code, which can wait forever on a lock a stopped thread held.
static void EndProcessAfter(int seconds, int exitCode)
{
	std::thread([seconds, exitCode]
	{
		std::this_thread::sleep_for(std::chrono::seconds(seconds));
		// The log may be what is stuck: it gets half a second on a thread of its own, then the process ends either way.
		std::thread([seconds]
		{
			redsquirrel::Log(redsquirrel::LogLevel::Warning, "Closing did not end in " + std::to_string(seconds) + " s; ending the process");
			redsquirrel::LogFlush();
		}).detach();
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
#ifdef _WIN32
		TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exitCode));
#endif
		std::_Exit(exitCode);
	}).detach();
}

int main(int argc, char** argv)
{
#ifdef _WIN32
	ULONG stackGuarantee = 256 * 1024;   // room for the crash handler to run after a stack overflow
	SetThreadStackGuarantee(&stackGuarantee);
	SetUnhandledExceptionFilter(OnUnhandledException);
	std::set_terminate(OnTerminate);
	std::signal(SIGABRT, OnAbort);
#endif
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
	if (!scriptFile.empty())
		UseDemoAdoReplayForScript(scriptFile, repositoryFolder);   // reads and writes settings.json: before the UI thread is marked, no frame is drawn yet
	redsquirrel::MarkUiThread();   // this thread draws; the thread checks (RedSquirrelThreads.h) judge IO against it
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
		script.WriteStartedStub();   // a run that dies before its report still leaves "started, not finished" behind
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
	{
		// The UI scale, once at start: the monitor's own (its DPI / 96), or `scale` from ui.toml when it is set.
		// The fonts follow FontScaleDpi (the atlas draws its glyphs at that size, so the text stays sharp), ImGui's
		// own style sizes are scaled here, and the theme's metrics take the same factor when the theme is resolved.
		// At a scale of 1 nothing is touched: the frame is the one it was before. Later moves of the window to a
		// monitor with another scale are not followed.
		redsquirrel::Overrides startOverrides;
		if (std::ifstream file(redsquirrel::UserDataFolder() / "ui.toml"); file)
		{
			std::stringstream text;
			text << file.rdbuf();
			startOverrides = redsquirrel::Overrides::Parse(text.str());
		}
		const float uiScale = redsquirrel::StartScale(startOverrides, window.ContentScale());
		if (uiScale != 1.0f)
		{
			ImGui::GetStyle().ScaleAllSizes(uiScale);
			ImGui::GetStyle().FontScaleDpi = uiScale;
		}
	}

	redsquirrel::LogToFile(redsquirrel::DefaultDataFolder() / "redsquirrel.log");   // a windowed app has no console
	redsquirrel::ActionLogConfigure({});   // the action log: <data folder>/actions, one JSON line file per day
	// The core (migrations, the first reads of the database) starts on a thread of its own, so the window is up and
	// answers at once; frames show a splash until it is ready. Everything after this block is as it was.
	// In an optional so that the closing can end it before the background workers are stopped (see the end of main).
	std::optional<redsquirrel::RedSquirrelBridge> bridgeStorage;
	bridgeStorage.emplace(redsquirrel::CoreSettings{}, redsquirrel::RedSquirrelBridge::StartMode::Background);
	redsquirrel::RedSquirrelBridge& bridge = *bridgeStorage;
	while (!bridge.CoreReady())
	{
		if (!window.BeginFrame())
		{
			// Closed while starting: the bridge waits for the core start to end, then stops it. A start that hangs (a locked
			// database, say) must not keep the closed window's process alive, so the way out has a limit.
			EndProcessAfter(20, 0);
			return 0;
		}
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
		app.SetScriptRunning(true);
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
		const auto recoverFrame = [&recovery]
		{
			ImGuiIO& recoveryIo = ImGui::GetIO();
			const bool assertBefore = recoveryIo.ConfigErrorRecoveryEnableAssert;
			recoveryIo.ConfigErrorRecoveryEnableAssert = false;   // closing what the frame left open is expected here
			ImGui::ErrorRecoveryTryToRecoverState(&recovery);
			recoveryIo.ConfigErrorRecoveryEnableAssert = assertBefore;
		};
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
			if (app.MarkPageFailed(problem.what()))
				redsquirrel::Log(redsquirrel::LogLevel::Error, std::string("A frame stopped: ") + problem.what());
			recoverFrame();
		}
		catch (...)
		{
			if (app.MarkPageFailed("unknown error"))
				redsquirrel::Log(redsquirrel::LogLevel::Error, "A frame stopped: unknown error");
			recoverFrame();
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
	const int exitCode = scriptFile.empty() ? 0 : (std::min)(script.Failed(), 100);
	// The outer guard: stopping the processes, the link and the save come before the 4 s watchdog below exists, and any of them can wait
	// on something that never answers. It is long enough for a big save; the watchdog below is the one that normally ends a slow close.
	EndProcessAfter(20, exitCode);
	// A git request that is still running must not hold the close: running processes are killed, later ones refused.
	redsquirrel::StopAllProcesses();
#ifdef REDSQUIRREL_WITH_APACE_LINK
	// The program the link started is told to end first of all, so it is gone before the close watchdog can end
	// RedSquirrel: a program left behind would keep its port and answer the next start.
	redsquirrel::GUI_RedSquirrelApaceLink::Instance().Runner()->Stop();
#endif
	// Everything the person changed since the last autosave, before anything else can hang.
	app.SaveUserData();
	ImGui::SaveIniSettingsToDisk(io.IniFilename);
	// The watchdog is told only what it needs now, before anything is torn down. It reads the task hub only while main
	// is still in its closing code (the lock below); once statics start to go it names nothing and just ends the process.
	struct ClosingState
	{
		std::mutex mutex;
		bool staticsStarting = false;
	};
	const auto closing = std::make_shared<ClosingState>();
	std::thread([exitCode, closing]
	{
		std::this_thread::sleep_for(std::chrono::seconds(4));
		{
			std::lock_guard<std::mutex> lock(closing->mutex);
			if (!closing->staticsStarting)
			{
				// Name what still runs, so the next slow close can be fixed where it hangs.
				std::string still;
				for (const redsquirrel::TaskInfo& task : redsquirrel::TaskHub::Instance().Snapshot().active)
					still += (still.empty() ? "" : "; ") + task.title + " (" + redsquirrel::TaskStateName(task.state) + ", " + redsquirrel::TaskLaneName(task.lane) + ")";
				redsquirrel::Log(redsquirrel::LogLevel::Warning, "Closing took over 4 s; ending the process" + (still.empty() ? std::string() : "; still active: " + still));
				redsquirrel::LogFlush();   // the process ends below without running exit hooks
			}
		}
#ifdef _WIN32
		// _Exit runs DLL detach code, which can wait forever on a lock a stopped thread held; this cannot.
		TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exitCode));
#endif
		std::_Exit(exitCode);
	}).detach();
	// Workers stop and are joined here, in the order of their dependencies, while every static is still alive: the
	// window and screens first, then the UI background jobs (they may use the core), then the core, then the task hub
	// and the focus worker. After this nothing runs on another thread when the statics are destroyed.
	appStorage.reset();
	redsquirrel::UiBackground::Instance().Shutdown();
	bridgeStorage.reset();
#ifdef REDSQUIRREL_WITH_APACE_LINK
	redsquirrel::GUI_RedSquirrelApaceLink::Instance().Shutdown();   // its one task ends before the hub cancels the rest
#endif
	// The save has run (UiBackground::Shutdown) and the core, with its database writer, is closed (bridgeStorage). What is left
	// are stragglers: tasks get the cancel and at most 500 ms to end, then the process ends at once instead of joining them.
	redsquirrel::TaskHub::Instance().CancelAll();
	const auto graceEnd = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
	while (!redsquirrel::TaskHub::Instance().Snapshot().active.empty() && std::chrono::steady_clock::now() < graceEnd)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	for (const redsquirrel::TaskInfo& straggler : redsquirrel::TaskHub::Instance().Snapshot().active)
		redsquirrel::Log(redsquirrel::LogLevel::Warning, "Closing: still running, not waiting: " + straggler.title + " (" + redsquirrel::TaskStateName(straggler.state) + ", " + redsquirrel::TaskLaneName(straggler.lane) + ")");
	redsquirrel::Log(redsquirrel::LogLevel::Info, "Closing: saved and closed, ending the process");
	redsquirrel::ActionLogFlush();   // the IT action log keeps its last entries
	redsquirrel::LogFlush();   // the process ends below without running exit hooks
#ifdef _WIN32
	TerminateProcess(GetCurrentProcess(), static_cast<UINT>(exitCode));   // as the watchdog: no DLL detach code that can wait on a stopped thread's lock
#endif
	std::_Exit(exitCode);
	{
		std::lock_guard<std::mutex> lock(closing->mutex);
		closing->staticsStarting = true;
	}
	return exitCode;
}
