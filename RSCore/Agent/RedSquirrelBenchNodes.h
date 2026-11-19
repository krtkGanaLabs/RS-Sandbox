#pragma once

// Nodes that reach TestBench (beta/TestBench), so a flow can test and drive the machine's software:
//   Test/RunSuite   an approved rs-testsuite through TestBench (a draft is refused)
//   Test/Assert     a value against an expected one, like Logic/Compare, for a test report
//   Test/Readback   one read-only line to the hook, its reply into a value
//   APACE/AppStart, APACE/AppStop   a program bench.json names (a flow never names an .exe)
//   APACE/Process   an existing APACE process, run to its end by TestBench's apace_process
//   APACE/HookLine  one hook line, classified by RS Guard; lines that move or change things need an Approval earlier in the run
//   APACE/Probe     asks the bench's own probe whether this is the simulation or the declared test bench
// Every one calls TestBench's code (RunSuite, RunSingleStep, ApaceLink): there is no second path around RS Guard.
// The machine nodes refuse an AI caller and a caller below the Approve tier; they work from AgentServices::testData
// and, for the repository, AgentServices::root. Built only with REDSQUIRREL_WITH_TESTBENCH.

#include <string_view>
#include <vector>

#include "RedSquirrelFlowRegistry.h"

namespace redsquirrel
{
	void RegisterBenchNodes(FlowRegistry& registry);

	// Built in every configuration: the reason shown for what needs TestBench in a build without it, and whether a node type
	// is one of the TestBench nodes below (so a preset that uses one can say why it is unavailable).
	constexpr const char* kTestBenchNotInBuild = "TestBench is not in this build";
	bool IsTestBenchNodeType(const std::string& type);

	class NodeRunSuite : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs an approved test suite through the test bench and writes its status (passed, failed, aborted), report and "
			"folder to values. A suite a person has not approved, or that changed since, is refused. Follows Passed or Failed.";
		static constexpr std::string_view typeSummary = "Runs an approved test suite";
		NodeRunSuite();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Passed" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeAssert : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Checks a value against an expected one (equal, less, greater, contains, matches, ...; numbers within a tolerance) "
			"and says so in the run log. Follows Passed or Failed.";
		static constexpr std::string_view typeSummary = "Asserts a value against an expected one";
		NodeAssert();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Passed" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeReadback : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Sends one read-only line to APACE's hook (e.g. get \"Axis X/Position\") and writes its reply to a value. Lines that "
			"are not reads are refused. Follows Done, or Failed when the hook did not answer.";
		static constexpr std::string_view typeSummary = "Reads a value from the machine's software";
		NodeReadback();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeAppStart : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Starts a program that the bench settings (bench.json) name, e.g. apace, and waits until it is ready. A person's "
			"approval earlier in the run is needed. Follows Done or Failed.";
		static constexpr std::string_view typeSummary = "Starts a bench program";
		NodeAppStart();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeAppStop : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Closes a program this run started with AppStart (asks it to close, then ends it). A program the run did not start "
			"is left alone. Follows Done or Failed.";
		static constexpr std::string_view typeSummary = "Stops a bench program this run started";
		NodeAppStop();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeProcess : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Runs an existing APACE process from its start to its end, as a test suite's apace_process step does (simulation or "
			"the declared test bench only), and writes the outcome, log and trace to values. A person's approval earlier in the "
			"run is needed. Follows Done, or Failed on an error or a time-out.";
		static constexpr std::string_view typeSummary = "Runs an existing APACE process to its end";
		NodeProcess();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeHookLine : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Sends one line to APACE's hook after RS Guard classified it. Reads and stops go through; a line that moves, edits a "
			"process or changes the configuration needs a person's approval earlier in the run, and runs only as written (no {{name}}). "
			"Refused for an AI caller. Follows Done or Failed.";
		static constexpr std::string_view typeSummary = "Sends one line to the machine's software";
		NodeHookLine();
		NodeResult Execute(FlowContext& context) override;
		std::optional<NodeResult> Simulate(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Done" }, { kPin2, "Failed" } }; }
		std::vector<std::string> Problems() const override;
	};

	class NodeProbe : public FlowNode
	{
	public:
		static constexpr std::string_view typeDescription =
			"Asks the bench's own probe where APACE runs now: the simulation, or the declared test bench. Writes the answer to a "
			"value. Follows Confirmed when it is what was expected, otherwise Not confirmed.";
		static constexpr std::string_view typeSummary = "Checks that APACE runs in simulation or on the bench";
		NodeProbe();
		NodeResult Execute(FlowContext& context) override;
		std::vector<PinInfo> OutputPins() const override { return { { kPin1, "Confirmed" }, { kPin2, "Not confirmed" } }; }
	};
}
