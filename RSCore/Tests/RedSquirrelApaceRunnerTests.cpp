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
