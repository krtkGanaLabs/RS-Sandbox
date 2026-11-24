#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelIntegrationSet.h"
#include "RedSquirrelIntegrationVerified.h"

namespace redsquirrel
{
	// "Show as playbook": a test set built from the existing nodes, and read back. Editing either view changes the same set.
	//
	//   Start -> Value "Test set model" -> APACE/AppStart -> Flow/Subflow "Setup"
	//     -> per test: Loop/ForEach "T1 rows" -> [APACE/HookLine "T1 input 1" ...] -> APACE/Process "T1 run"
	//                    -> [Test/Readback "T1 read 1" -> Test/Assert "T1 check 1"] ... -> back to the ForEach
	//     -> Flow/Subflow "Teardown" -> APACE/AppStop -> End
	//
	// Setup and Teardown are two playbooks of their own (the Subflows run them), one step of the plan per node or few nodes.
	// What the nodes can say they say: the process, the budget (as the Process node's seconds), the rows (one JSON object per
	// ForEach item, read as {{item.<column>}}), the inputs (param.set lines), the expected value, operator and tolerance of every
	// check. The Value node "Test set model" holds the whole set as JSON for what the nodes cannot say (an allow list of log
	// lines, a step name, the setup axes ...), and ReadPlaybook takes the edited nodes over it: a check or input whose node was
	// deleted is removed from the set, a changed setting changes the set. A node that is not part of the set is left out with a
	// note.

	struct TestSetPlaybook
	{
		std::unique_ptr<FlowGraph> main;
		std::unique_ptr<FlowGraph> setup;
		std::unique_ptr<FlowGraph> teardown;
		std::vector<std::string> notes;   // what could not be made, or has no node form (it stays in the model)
	};

	// The node types the playbook needs and the registry lacks (a build without TestBench has none of the APACE and Test nodes).
	std::vector<std::string> MissingPlaybookNodeTypes(const FlowRegistry& registry);

	// main is empty (and notes says why) when node types are missing.
	TestSetPlaybook BuildPlaybook(const FlowRegistry& registry, const TestSetSpec& set);

	// The set the playbook says. Without the Value node "Test set model" the playbook was not made from a test set: an empty
	// set and a note. setup and teardown may be null: the plans of the model stay.
	TestSetSpec ReadPlaybook(const FlowGraph& main, const FlowGraph* setup, const FlowGraph* teardown, std::vector<std::string>* notes = nullptr);

	// The playbooks' names for a set: the set's name, and the two subflows.
	std::string PlaybookName(const TestSetSpec& set);
	std::string SetupPlaybookName(const TestSetSpec& set);
	std::string TeardownPlaybookName(const TestSetSpec& set);

	// ---- A test step that runs a playbook -------------------------------------------------------------------------------
	// The reasons the tests of a set may not use their playbooks: one line per test whose target is a playbook that is not
	// Verified in its current version. versionOf gives the current version of a playbook by name ("" when it does not exist).
	std::vector<std::string> PlaybookTargetProblems(const TestSetSpec& set, const VerifiedPlaybooks& verified, const std::function<std::string(const std::string&)>& versionOf);
}
