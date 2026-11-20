#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <thread>

#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	struct StopFixture : ::testing::Test
	{
		void SetUp() override { ResumeProcessesForTests(); }
		void TearDown() override { ResumeProcessesForTests(); }
	};

	double SecondsSince(std::chrono::steady_clock::time_point started)
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
	}

	// git runs the alias through its own shell: a command that takes 30 s unless it is killed.
	const std::vector<std::string> kSlowGit = { "-c", "alias.slowone=!sleep 30", "slowone" };
}

TEST_F(StopFixture, StoppingEndsARunningProcessAtOnce)
{
	const auto started = std::chrono::steady_clock::now();
	std::thread closer([] { std::this_thread::sleep_for(std::chrono::milliseconds(400)); StopAllProcesses(); });
	const ProcessResult result = RunProcess("git", kSlowGit, std::filesystem::temp_directory_path());
	closer.join();
	EXPECT_LT(SecondsSince(started), 5.0);
	EXPECT_FALSE(result.Succeeded());
}

TEST_F(StopFixture, AfterTheStopACallIsRefusedAtOnceWithTheReason)
{
	StopAllProcesses();
	const auto started = std::chrono::steady_clock::now();
	const ProcessResult result = RunProcess("git", { "--version" }, std::filesystem::temp_directory_path());
	EXPECT_LT(SecondsSince(started), 1.0);
	EXPECT_FALSE(result.Succeeded());
	EXPECT_EQ(result.exitCode, -1);
	EXPECT_NE(result.errors.find("closing"), std::string::npos);
	ResumeProcessesForTests();
	EXPECT_TRUE(RunProcess("git", { "--version" }, std::filesystem::temp_directory_path()).Succeeded());
}

TEST_F(StopFixture, ACallersOwnCancelStillWorksWithoutTheStop)
{
	std::atomic<bool> cancel{ false };
	std::thread canceller([&cancel] { std::this_thread::sleep_for(std::chrono::milliseconds(400)); cancel = true; });
	const auto started = std::chrono::steady_clock::now();
	const ProcessResult result = RunProcess("git", kSlowGit, std::filesystem::temp_directory_path(), {}, std::chrono::seconds(30), {}, &cancel);
	canceller.join();
	EXPECT_LT(SecondsSince(started), 5.0);
	EXPECT_FALSE(result.Succeeded());
}
