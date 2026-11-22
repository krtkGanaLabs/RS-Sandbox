#include "RedSquirrelApaceRunner.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelThreads.h"

namespace redsquirrel
{
	namespace fs = std::filesystem;

	namespace
	{
		// Run APACE's entries in the action log (RedSquirrelActionLog.h): started, stop asked, and how the run ended. A click starts it,
		// so the source is the person even though the supervisor thread writes some of them.
		void RecordApace(const std::string& program, const std::string& result, std::chrono::steady_clock::time_point since)
		{
			ActionEntry entry;
			entry.source = ActionSource::Person;
			entry.kind = ActionKind::Apace;
			entry.target = program;
			entry.result = result;
			entry.durationMillis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - since).count();
			ActionRecord(std::move(entry));
		}
	}

	std::string ApaceRunner::Check(const std::string& program)
	{
		if (program.empty())
			return "No APACE program is set. Choose an .exe in Settings > Run APACE.";
		if (std::any_of(program.begin(), program.end(), [](unsigned char letter) { return (letter < 0x20 || letter == 0x7f); }))
			return "The APACE program path has a control character in it.";
		const fs::path path = FromUtf8(program);
		std::string extension = ToUtf8(path.extension());
		std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		if (extension != ".exe")
			return (program + " is not an .exe file.");
		if (!path.is_absolute())
			return "The APACE program needs its full path.";
		std::error_code error;
		if (!fs::is_regular_file(path, error))
			return ("There is no program at " + program);
		if (IsScriptProgram(program))
			return (program + " is a script interpreter, not a program Run APACE starts.");
		return {};
	}

	bool ApaceRunner::LinkBuiltIn()
	{
#ifdef REDSQUIRREL_WITH_APACE_LINK
		return true;
#else
		return false;
#endif
	}

	std::string ApaceRunner::CheckWorkspace(const std::string& workspace)
	{
		if (workspace.empty())
			return {};
		if (std::any_of(workspace.begin(), workspace.end(), [](unsigned char letter) { return (letter < 0x20 || letter == 0x7f); }))
			return "The APACE workspace folder has a control character in it.";
		const fs::path folder = FromUtf8(workspace);
		if (!folder.is_absolute())
			return "The APACE workspace folder needs its full path.";
		std::error_code error;
		if (!fs::is_directory(folder, error))
			return ("There is no folder at " + workspace);
		return {};
	}

	std::string ApaceRunner::DefaultWorkspace(const std::string& program)
	{
		return ToUtf8(FromUtf8(program).parent_path());
	}

	std::string ApaceRunner::SuggestedWorkspace(const std::string& program)
	{
		if (program.empty())
			return {};
		const fs::path application = FromUtf8(program).parent_path().parent_path() / "Application";
		std::error_code error;
		return (fs::is_directory(application, error) ? ToUtf8(application) : std::string());
	}

	ApaceRunner::ProgramChoice ApaceRunner::FindProgram(const std::string& settingsPath, const std::string& apaceDir, const fs::path& ownFolder)
	{
		if (!settingsPath.empty())
			return { settingsPath, "Settings" };   // what the person set is used as it is; Check says what is wrong with it
		std::vector<std::pair<fs::path, std::string>> candidates;
		if (!apaceDir.empty())
		{
			const fs::path base = FromUtf8(apaceDir);
			for (const fs::path& root : { base, base / "APACE" })
				for (const char* build : { "_ReleaseRemote", "_DebugRemote", "_Release", "_Debug" })   // a build with remote control first
					candidates.emplace_back(root / build / "APACE.exe", "APACE_DIR");
		}
		if (!ownFolder.empty())
			for (const char* build : { "_ReleaseRemote", "_DebugRemote", "_Release", "_Debug" })   // a build with remote control first
				candidates.emplace_back(ownFolder.parent_path() / "APACE" / build / "APACE.exe", "beside RedSquirrel");
		for (const auto& [candidate, from] : candidates)
		{
			std::error_code error;
			if (fs::is_regular_file(candidate, error))
				return { ToUtf8(fs::weakly_canonical(candidate, error)), from };
		}
		return {};
	}

	bool ApaceRunner::Run(const std::string& program, std::string& error)
	{
		return Run(program, RunOptions(), error);
	}

	bool ApaceRunner::Run(const std::string& program, const RunOptions& options, std::string& error)
	{
		error = CheckWorkspace(options.workspace);
		if (!error.empty())
		{
			RecordApace(program, "refused: " + error, ActionClock());
			return false;
		}
		AssertNotUiThread("process");
		error = Check(program);
		if (!error.empty())
		{
			RecordApace(program, "refused: " + error, ActionClock());
			return false;
		}
		std::thread previousRun;
		{
			std::scoped_lock lock(mutex);
			if (snapshot.phase == Phase::Starting || snapshot.phase == Phase::Running)
			{
				error = "APACE is already running; stop it first.";
				RecordApace(program, "refused: " + error, ActionClock());
				return false;
			}
			previousRun = std::move(supervisor);   // the last run is over (its phase is not Starting or Running)
		}
		if (previousRun.joinable())
			previousRun.join();   // joined with no lock held: the thread's last lines may take the mutex
		std::scoped_lock lock(mutex);
		if (snapshot.phase == Phase::Starting || snapshot.phase == Phase::Running)
		{
			error = "APACE is already running; stop it first.";   // another Run started while this one joined
			RecordApace(program, "refused: " + error, ActionClock());
			return false;
		}
		stopRequested = false;
		snapshot = Snapshot{};
		snapshot.phase = Phase::Starting;
		snapshot.program = program;
		snapshot.workspace = options.workspace.empty() ? DefaultWorkspace(program) : options.workspace;
		snapshot.revision = 1;
		runStarted = ActionClock();
		RecordApace(program, "start", runStarted);
		RunOptions resolved = options;
		resolved.workspace = snapshot.workspace;
		supervisor = std::thread([this, program, resolved]
		{
			try
			{
				Supervise(program, resolved);
			}
			catch (...)
			{
				Finish(Phase::Failed, -1, "The run stopped by an error");   // else the phase stays Running and the thread ends the process
			}
		});
		return true;
	}

	void ApaceRunner::Stop()
	{
		if (Active())
		{
			std::string program;
			std::chrono::steady_clock::time_point since;
			{
				std::scoped_lock lock(mutex);
				program = snapshot.program;
				since = runStarted;
			}
			RecordApace(program, "stop requested", since);
		}
		stopRequested = true;
	}

	ApaceRunner::Snapshot ApaceRunner::State() const
	{
		std::scoped_lock lock(mutex);
		return snapshot;
	}

	unsigned long long ApaceRunner::Revision() const
	{
		std::scoped_lock lock(mutex);
		return snapshot.revision;
	}

	bool ApaceRunner::Active() const
	{
		std::scoped_lock lock(mutex);
		return (snapshot.phase == Phase::Starting || snapshot.phase == Phase::Running);
	}

	bool ApaceRunner::WaitUntilDone(std::chrono::milliseconds timeout) const
	{
		const auto until = std::chrono::steady_clock::now() + timeout;
		while (Active())
		{
			if (std::chrono::steady_clock::now() >= until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		return true;
	}

	ApaceRunner::~ApaceRunner()
	{
		stopRequested = true;
		if (supervisor.joinable())
			supervisor.join();
	}

	void ApaceRunner::Append(const std::string& line)
	{
		std::scoped_lock lock(mutex);
		snapshot.tail.push_back(line.size() > kLineBytes ? line.substr(0, kLineBytes) : line);
		if (snapshot.tail.size() > kTailLines)
			snapshot.tail.erase(snapshot.tail.begin(), snapshot.tail.begin() + static_cast<std::ptrdiff_t>(snapshot.tail.size() - kTailLines));
		++snapshot.revision;
	}

	void ApaceRunner::Finish(Phase phase, int exitCode, const std::string& message)
	{
		std::scoped_lock lock(mutex);
		snapshot.phase = phase;
		snapshot.exitCode = exitCode;
		snapshot.message = message;
		++snapshot.revision;
		// How the run ended: exit code, stopped, or why it never started (the duration is the whole run).
		const std::string ended = (phase == Phase::Exited ? ("exit " + std::to_string(exitCode)) : phase == Phase::Stopped ? std::string("stopped") : ("failed: " + message.substr(0, 160)));
		RecordApace(snapshot.program, ended, runStarted);
	}

	void ApaceRunner::Supervise(std::string program, RunOptions options)
	{
		SetThreadRoleName("apace runner");
		ChildProcess child;
		std::string error;
		// Started as it is: no arguments, no shell, in its workspace folder; stderr comes with stdout. The one variable the
		// runner may add is fixed text, never something a person typed.
		ProcessEnvironment environment;
		// Only this program's own environment block: nothing system-wide changes and no file is written.
		if (options.remoteControl)
		{
			environment.emplace_back("APACE_REMOTE_CONTROL", "1");
			if (options.remoteControlPort >= 1 && options.remoteControlPort <= 65535)
				environment.emplace_back("APACE_REMOTE_CONTROL_PORT", std::to_string(options.remoteControlPort));
		}
		if (!child.Start(program, {}, FromUtf8(options.workspace), error, true, environment))
		{
			Finish(Phase::Failed, -1, error);
			return;
		}
		{
			std::scoped_lock lock(mutex);
			snapshot.phase = Phase::Running;
			++snapshot.revision;
		}
		while (!stopRequested)
		{
			if (const std::optional<std::string> line = child.ReadLine(std::chrono::milliseconds(100)))
				Append(*line);
			else if (!child.Running())
				break;
		}
		const bool stopped = stopRequested.load();
		child.Stop();   // ends it if it still runs; for a program that ended by itself it only collects the exit code
		while (const std::optional<std::string> line = child.ReadLine(std::chrono::milliseconds(0)))
			Append(*line);
		if (stopped)
			Finish(Phase::Stopped, -1, "Stopped");
		else
			Finish(Phase::Exited, child.ExitCode(), "Exited with code " + std::to_string(child.ExitCode()));
	}
}
