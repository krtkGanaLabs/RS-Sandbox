// Run APACE: only the configured .exe starts, its output is kept, Stop ends it. The stand-in program is fake_apace, which the
// test build already makes; copied to <folder>/standin.exe so the path is an .exe on any machine.

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#include "RedSquirrelApaceRunner.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	fs::path FreshFolder(const char* name)
	{
		const fs::path folder = fs::temp_directory_path() / name;
		fs::remove_all(folder);
		fs::create_directories(folder);
		return folder;
	}

	void SetEnvironment(const char* name, const char* value)
	{
#ifdef _WIN32
		_putenv_s(name, value);
#else
		setenv(name, value, 1);
#endif
	}

	bool WaitForLine(const ApaceRunner& runner, const std::string& text, std::chrono::milliseconds timeout)
	{
		const auto until = std::chrono::steady_clock::now() + timeout;
		while (std::chrono::steady_clock::now() < until)
		{
			for (const std::string& line : runner.State().tail)
				if (line.find(text) != std::string::npos)
					return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
		return false;
	}
}

TEST(ApaceRunner, RefusesAnythingThatIsNotAnExistingExeFile)
{
	const fs::path folder = FreshFolder("redsquirrel_apace_refuse");
	std::ofstream(folder / "notes.txt") << "x";
	std::ofstream(folder / "tool.cmd") << "echo hi";
	std::ofstream(folder / "tool.ps1") << "exit 0";
	std::ofstream(folder / "powershell.exe") << "not really";
	fs::create_directories(folder / "folder.exe");

	ApaceRunner runner;
	std::string error;
	const auto refused = [&](const std::string& path, const char* why)
	{
		EXPECT_FALSE(runner.Run(path, error)) << path;
		EXPECT_FALSE(error.empty()) << path;
		EXPECT_NE(error.find(why), std::string::npos) << path << ": " << error;
		EXPECT_EQ(runner.State().phase, ApaceRunner::Phase::Idle) << path;
	};
	refused("", "No APACE program");
	refused("apace.exe", "full path");
	refused(ToUtf8(folder / "notes.txt"), "not an .exe");
	refused(ToUtf8(folder / "tool.cmd"), "not an .exe");
	refused(ToUtf8(folder / "tool.ps1"), "not an .exe");
	refused(ToUtf8(folder / "missing.exe"), "no program at");
	refused(ToUtf8(folder / "folder.exe"), "no program at");
	refused(ToUtf8(folder / "powershell.exe"), "script interpreter");
	refused(ToUtf8(folder / "a.exe") + "\n" + ToUtf8(folder / "b.exe"), "control character");
	EXPECT_TRUE(ApaceRunner::Check(ToUtf8(folder / "notes.txt")).find("not an .exe") != std::string::npos);
	fs::remove_all(folder);
}

#ifdef REDSQUIRREL_FAKE_APACE
TEST(ApaceRunner, TheWorkspaceFolderMustBeAnExistingFullPath)
{
	const fs::path folder = FreshFolder("redsquirrel_apace_workspace");
	EXPECT_TRUE(ApaceRunner::CheckWorkspace("").empty());
	EXPECT_TRUE(ApaceRunner::CheckWorkspace(ToUtf8(folder)).empty());
	EXPECT_FALSE(ApaceRunner::CheckWorkspace("Application").empty());
	EXPECT_FALSE(ApaceRunner::CheckWorkspace(ToUtf8(folder / "missing")).empty());
	EXPECT_FALSE(ApaceRunner::CheckWorkspace(ToUtf8(folder) + "\n").empty());
	ApaceRunner runner;
	std::string error;
	ApaceRunner::RunOptions options;
	options.workspace = ToUtf8(folder / "missing");
	EXPECT_FALSE(runner.Run(ToUtf8(folder / "any.exe"), options, error));
	EXPECT_FALSE(error.empty());
}

TEST(ApaceRunner, FindsTheProgramFromSettingsThenApaceDirThenBesideRedSquirrel)
{
	const fs::path root = FreshFolder("redsquirrel_apace_find");
	const fs::path ownFolder = root / "RedSquirrel";
	const auto makeExe = [](const fs::path& file)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file) << "x";
	};
	EXPECT_TRUE(ApaceRunner::FindProgram("", "", ownFolder).program.empty());

	makeExe(root / "APACE" / "_Debug" / "APACE.exe");
	ApaceRunner::ProgramChoice choice = ApaceRunner::FindProgram("", "", ownFolder);
	EXPECT_EQ(choice.from, "beside RedSquirrel");
	EXPECT_EQ(fs::path(FromUtf8(choice.program)).parent_path().filename().string(), "_Debug");

	makeExe(root / "APACE" / "_Release" / "APACE.exe");
	choice = ApaceRunner::FindProgram("", "", ownFolder);
	EXPECT_EQ(fs::path(FromUtf8(choice.program)).parent_path().filename().string(), "_Release") << "Release before Debug";

	makeExe(root / "APACE" / "_DebugRemote" / "APACE.exe");
	choice = ApaceRunner::FindProgram("", "", ownFolder);
	EXPECT_EQ(fs::path(FromUtf8(choice.program)).parent_path().filename().string(), "_DebugRemote") << "a build with remote control before one without";

	makeExe(root / "elsewhere" / "APACE" / "_Debug" / "APACE.exe");
	choice = ApaceRunner::FindProgram("", ToUtf8(root / "elsewhere"), ownFolder);
	EXPECT_EQ(choice.from, "APACE_DIR");

	choice = ApaceRunner::FindProgram("C:\\set\\by\\hand.exe", ToUtf8(root / "elsewhere"), ownFolder);
	EXPECT_EQ(choice.from, "Settings");
	EXPECT_EQ(choice.program, "C:\\set\\by\\hand.exe");

	fs::create_directories(root / "APACE" / "Application");
	// Without a workspace it runs in its own folder, as before; the Application folder beside it is only a suggestion.
	const std::string release = ToUtf8(root / "APACE" / "_Release" / "APACE.exe");
	EXPECT_EQ(fs::path(FromUtf8(ApaceRunner::DefaultWorkspace(release))).filename().string(), "_Release");
	EXPECT_EQ(fs::path(FromUtf8(ApaceRunner::SuggestedWorkspace(release))).filename().string(), "Application");
	EXPECT_TRUE(ApaceRunner::SuggestedWorkspace(ToUtf8(root / "elsewhere" / "APACE" / "_Debug" / "APACE.exe")).empty());
	EXPECT_TRUE(ApaceRunner::SuggestedWorkspace("").empty());
}

#ifdef REDSQUIRREL_APACE_SIMULATOR
TEST(ApaceRunner, RunsTheProgramInItsWorkspaceAndAsksForRemoteControlOnlyWhenTold)
{
	const fs::path folder = FreshFolder("redsquirrel_apace_options");
	const fs::path program = folder / "bin" / "simulator.exe";
	fs::create_directories(folder / "bin");
	fs::create_directories(folder / "workspace_here");
	fs::copy_file(REDSQUIRREL_APACE_SIMULATOR, program);
	SetEnvironment("APACE_SIMULATOR_HEADLESS", "1");
	SetEnvironment("APACE_REMOTE_CONTROL_PORT", "0");   // any free port
	SetEnvironment("APACE_REMOTE_CONTROL", "");
	{
		ApaceRunner runner;
		std::string error;
		ApaceRunner::RunOptions options;
		options.workspace = ToUtf8(folder / "workspace_here");
		options.remoteControl = true;
		options.remoteControlPort = 18817;   // goes into the program's environment and wins over the test's own variable
		ASSERT_TRUE(runner.Run(ToUtf8(program), options, error)) << error;
		EXPECT_TRUE(WaitForLine(runner, "workspace workspace_here", std::chrono::seconds(15)));
		EXPECT_TRUE(WaitForLine(runner, "listening 18817", std::chrono::seconds(5)));
		EXPECT_TRUE(WaitForLine(runner, "remote-control 1", std::chrono::seconds(5)));
		EXPECT_EQ(runner.State().workspace, ToUtf8(folder / "workspace_here"));
		runner.Stop();
		EXPECT_TRUE(runner.WaitUntilDone(std::chrono::seconds(10)));
	}
	{
		ApaceRunner runner;
		std::string error;
		ASSERT_TRUE(runner.Run(ToUtf8(program), error)) << error;
		EXPECT_TRUE(WaitForLine(runner, "workspace bin", std::chrono::seconds(15))) << "its own folder when no workspace is set";
		EXPECT_TRUE(WaitForLine(runner, "remote-control", std::chrono::seconds(5)));
		for (const std::string& line : runner.State().tail)
		{
			EXPECT_EQ(line.find("remote-control 1"), std::string::npos) << "not asked for, so not set";
			EXPECT_EQ(line.find("listening"), std::string::npos) << "without the variable the simulator does not listen, like APACE";
		}
		runner.Stop();
		EXPECT_TRUE(runner.WaitUntilDone(std::chrono::seconds(10)));
	}
	SetEnvironment("APACE_SIMULATOR_HEADLESS", "");
	SetEnvironment("APACE_REMOTE_CONTROL_PORT", "");
}
#endif

TEST(ApaceRunner, StartsTheStandInShowsItsOutputAndStopEndsIt)
{
	const fs::path folder = FreshFolder("redsquirrel_apace_run");
	const fs::path program = folder / "standin.exe";
	fs::copy_file(REDSQUIRREL_FAKE_APACE, program);
	ASSERT_TRUE(ApaceRunner::Check(ToUtf8(program)).empty());

	ApaceRunner runner;
	std::string error;
	ASSERT_TRUE(runner.Run(ToUtf8(program), error)) << error;
	EXPECT_TRUE(WaitForLine(runner, "fake_apace listening", std::chrono::seconds(15))) << "its stdout is captured";
	const ApaceRunner::Snapshot running = runner.State();
	EXPECT_EQ(running.phase, ApaceRunner::Phase::Running);
	EXPECT_EQ(running.program, ToUtf8(program));
	EXPECT_TRUE(runner.Active());

	std::string second;
	EXPECT_FALSE(runner.Run(ToUtf8(program), second)) << "one APACE at a time";
	EXPECT_NE(second.find("already running"), std::string::npos);

	runner.Stop();
	ASSERT_TRUE(runner.WaitUntilDone(std::chrono::seconds(15)));
	const ApaceRunner::Snapshot stopped = runner.State();
	EXPECT_EQ(stopped.phase, ApaceRunner::Phase::Stopped);
	EXPECT_FALSE(runner.Active());
	EXPECT_FALSE(stopped.tail.empty()) << "the log stays after Stop";

	// After it ended the runner starts again, with a fresh log.
	ASSERT_TRUE(runner.Run(ToUtf8(program), error)) << error;
	EXPECT_TRUE(WaitForLine(runner, "fake_apace listening", std::chrono::seconds(15)));
	runner.Stop();
	ASSERT_TRUE(runner.WaitUntilDone(std::chrono::seconds(15)));
	EXPECT_EQ(runner.State().phase, ApaceRunner::Phase::Stopped);
	fs::remove_all(folder);
}

TEST(ApaceRunner, ReportsTheExitCodeAndWhatItWroteOnStderr)
{
	const fs::path folder = FreshFolder("redsquirrel_apace_exit");
	const fs::path program = folder / "standin.exe";
	fs::copy_file(REDSQUIRREL_FAKE_APACE, program);

	// The stand-in ends at once with the exit code in FAKE_APACE_EXIT and says so on stderr. It listens on no port here, so this
	// test never meets the one above when the test shards run side by side.
	SetEnvironment("FAKE_APACE_EXIT", "3");
	ApaceRunner runner;
	std::string error;
	const bool started = runner.Run(ToUtf8(program), error);
	ASSERT_TRUE(started) << error;
	ASSERT_TRUE(runner.WaitUntilDone(std::chrono::seconds(15)));
	SetEnvironment("FAKE_APACE_EXIT", "");
	const ApaceRunner::Snapshot ended = runner.State();
	EXPECT_EQ(ended.phase, ApaceRunner::Phase::Exited);
	EXPECT_EQ(ended.exitCode, 3);
	EXPECT_NE(ended.message.find("code 3"), std::string::npos);
	EXPECT_TRUE(WaitForLine(runner, "exiting with code 3", std::chrono::milliseconds(100))) << "stderr is in the log too";
	fs::remove_all(folder);
}
#endif
