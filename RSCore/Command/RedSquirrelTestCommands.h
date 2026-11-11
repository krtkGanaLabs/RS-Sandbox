#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "RedSquirrelCommandRegistry.h"

namespace redsquirrel
{
	namespace testbench { struct TestSuite; }

	// TestBench's suites, runs and statistics as commands (area "test"). Built when RSCore is built with
	// REDSQUIRREL_WITH_TESTBENCH (beta/TestBench present).
	//   Navigate: test_list, test_history, test_stats    Change: test_import (always a draft)
	//   Approve (a person only): test_approve, test_run
	//   App only: test_schema (the format, for an agent writing a suite), test_samples (the shared sample suites,
	//   for every repository), test_from_flow (a suite's flow, edited in the flow editor, back to a draft suite)
	// forHosts (rs mcp): only test_list, test_stats and test_import, so an outside agent can read and draft
	// but never approve, run, or reach APACE.
	struct TestSources
	{
		std::filesystem::path root;       // the repository: team suites in .redsquirrel/tests
		std::filesystem::path testData;   // <data>/TestBench: suites/, approvals.json, bench.json, runs/, history.jsonl
		std::filesystem::path flows;      // <data>/Flows: each suite's flow ("Test · <suite>") goes here, for the flow editor
	};
	// A suite by name, the team's or yours (the Test/RunSuite flow node finds its suite this way); null if none.
	std::shared_ptr<testbench::TestSuite> FindTestSuite(const TestSources& sources, const std::string& name);
	void AddTestCommands(CommandRegistry& registry, const TestSources& sources, bool forHosts);
	std::filesystem::path TestDataFolder(const std::filesystem::path& dataFolder);   // <data>/TestBench

	// The latest run of a suite for a commit (short or full hash, either way round), as rs-testrun/1; null if none.
	Json LatestTestRun(const std::filesystem::path& testData, const std::string& suite, const std::string& commit);
}
