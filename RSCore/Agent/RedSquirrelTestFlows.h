#pragma once

// Test suites (rs-testsuite/1) as flows in the flow editor, and back. A suite becomes a flow in the
// "Tests" section: one node per test holding its steps (open it to read or edit them), a summary, a
// person's approval, then a test_run step and the report. Editing the test nodes and saving makes the
// suite again, as a draft. Also the sample suites every repository sees, some of them meant to be
// shared with other C++ repositories (APACE) through their variables.

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	constexpr const char* kTestFlowSection = "Tests";

	std::string TestFlowName(const std::string& suiteName);   // "Test · <suite>"

	// The flow for a suite; null when the text is not a suite (no name or no tests).
	std::unique_ptr<FlowGraph> SuiteToFlow(const FlowRegistry& registry, const Json& suite);

	// The suite back from its flow: the original's header (name, session, variables, setup, teardown) kept,
	// its tests taken from the flow's test nodes in their order. Empty with a problem when a node is not a test.
	Json FlowToSuite(const FlowGraph& flow, const Json& original, std::string& problem);

	// The sample suites, as (file name, rs-testsuite/1 text). Variables make the shared ones fit any repository.
	const std::vector<std::pair<std::string, std::string>>& SampleSuites();

	// What an agent needs to write a suite that test_import accepts: the format in a few lines and an example.
	std::string TestSuiteFormatGuide();
}
