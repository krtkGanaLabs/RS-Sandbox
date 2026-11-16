#pragma once

// The agent tools `build` and `tests.run` (Phase 3, step 6c): configure and build the job's own worktree, then run a gtest program of that build with a
// filter. They are read-class tools: the build folder is a sibling of the worktree inside the agent area (never the person's build folder), the
// person's repository is never the working folder, and no network is used (FetchContent is switched off at configure). The commands are found the
// way the Nightly check finds them: the build command of Settings > Nightly (nightly_build_command; a `cmake --build <dir> ...` line is configured and
// built in a folder of the job), the test programs by FindProgramFile. Both stop when the job is cancelled (the child and what it started are killed
// together) or after their time. Pure RSCore: no UI. Plan: docs/plans/bisect.md, docs/plans/agenttools.md.

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelAgentTools.h"
#include "RedSquirrelNightlyReal.h"

namespace redsquirrel
{
	struct AgentBuildSettings
	{
		std::string repositoryName;                         // for the refusal text
		std::string buildCommand;                           // nightly_build_command; empty: the repository has no build configured
		int buildTimeoutSeconds = 1500;                     // agent_build_timeout_seconds
		int testTimeoutSeconds = 600;                       // agent_test_timeout_seconds
		std::vector<std::string> testPrograms = { "RSCoreTests", "RedSquirrelTests", "RedSquirrelGearRecorderTests", "DreyTests" };
		std::filesystem::path buildFolder;                  // empty: <worktree>-build next to the worktree
		NightlyProcessRunner runner;                        // empty: RunNightlyProcess (tests put a fake in)
		// Polled while a child runs (and set by the job after the settings were made): true stops the child. Never null after AgentMakeBuildSettings.
		std::shared_ptr<std::function<bool()>> cancelled;
	};
	AgentBuildSettings AgentMakeBuildSettings(const std::string& repositoryName, const std::string& buildCommand, int buildTimeoutSeconds, int testTimeoutSeconds);

	// "" when the tools may run for this sandbox, else the refusal: "No build command for <repo>: set it in Settings > Nightly".
	std::string AgentBuildRefusal(const AgentBuildSettings& settings, const AgentSandbox& sandbox);
	// The build folder of a sandbox: the setting, else a sibling of the worktree named <worktree>-build.
	std::filesystem::path AgentBuildFolder(const AgentBuildSettings& settings, const AgentSandbox& sandbox);

	// One child program of the build.
	struct AgentBuildStep
	{
		std::string label;                      // "configure", "build"
		std::string program;
		std::vector<std::string> arguments;
		std::filesystem::path folder;
	};
	// The steps for the command: a `cmake --build <dir> ...` line becomes `cmake -S <worktree> -B <build folder>` (when the folder has no CMakeCache.txt
	// yet) and the same build line with the job's folder; any other line runs as it is in the worktree. target: appended as --target for a cmake build.
	std::vector<AgentBuildStep> AgentPlanBuild(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const std::string& target);

	// Lines that say why a build failed, at most maxLines: MSVC "error C2065", "error LNK", gcc and clang "error:", "fatal error", CMake "CMake Error",
	// then the last lines of the output when none of those is found. Repeated lines once.
	std::vector<std::string> AgentBuildErrorLines(const std::string& output, std::size_t maxLines = 12);

	// What gtest printed (the text output).
	struct AgentGtestSummary
	{
		int passed = 0;
		int failed = 0;
		int skipped = 0;
		bool sawRun = false;                         // "Running N tests" was printed
		int announced = 0;                           // N of that line
		std::vector<std::string> failedTests;        // Suite.Test, once each
		std::vector<std::string> failureLines;       // "file:line: Failure" and the lines under it, at most 30
	};
	AgentGtestSummary AgentParseGtestText(const std::string& output);

	// The tool bodies (also what the session calls). Both return the first line as the answer: build "ok ..." or "failed ..."; tests.run "passed ..." or "failed ...",
	// an error (isError) when nothing could be run: refused, timed out, stopped, no test program, no test matches.
	ToolResult AgentBuildTool(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const Json& arguments);
	ToolResult AgentTestsRunTool(const AgentBuildSettings& settings, const AgentSandbox& sandbox, const Json& arguments);
}
