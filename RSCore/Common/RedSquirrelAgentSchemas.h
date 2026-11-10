#pragma once

#include <string>

namespace redsquirrel
{
	// Schemas for an agent that writes flows and test suites for RedSquirrel (rs schema get <kind>, MCP tool schema):
	//   flow-nodes       every node type of the flow editor: its menu path, summary, description, settings and outputs, made from the
	//                    registry itself, so it is never out of date
	//   flow-conditions  the condition syntax of Compare, And, Or, Not and While: "<value> <operator> <text>"
	//   test-steps       every step kind of a TestBench suite and its fields; app_start, app_stop and apace_process run only inside
	//                    an approved suite and are never commands
	std::string FlowNodesSchema();
	std::string FlowConditionsSchema();
	std::string TestStepsSchema();
}
