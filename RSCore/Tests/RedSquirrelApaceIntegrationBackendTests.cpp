#include <gtest/gtest.h>

#include <algorithm>
#include <thread>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceIntegrationBackend.h"
#include "RedSquirrelIntegrationRunner.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	// The stand-in APACE behind a client, in memory. Every read of the process list lets a second of simulated time pass, so a
	// process finishes after a few polls.
	struct ItLinkMachine
	{
		ApaceSimulator simulator{ 1s };
		bool slow = false;   // every read of the process list takes real time, so a short timeout runs out
		ApaceLinkClient client{ std::make_unique<ScriptedApaceTransport>([this](const std::string& line)
		{
			ApaceReply reply;
			reply.arrived = true;
			reply.text = simulator.Answer(line);
			if (line == "process.list")
			{
				simulator.Advance(1s);
				if (slow)
					std::this_thread::sleep_for(3ms);
			}
			return reply;
		}), ApaceLinkClient::Timing{ 1000ms, 3, 0ms } };
		ApaceIntegrationBackend backend{ client, ItLinkOptions() };

		static ApaceIntegrationBackend::Options ItLinkOptions()
		{
			ApaceIntegrationBackend::Options options;
			options.pollInterval = 0ms;
			return options;
		}

		bool WasSent(const std::string& line) const
		{
			const std::vector<std::string> requests = simulator.Look().requests;
			return (std::find(requests.begin(), requests.end(), line) != requests.end());
		}

		bool AnySentStartingWith(const std::string& start) const
		{
			const std::vector<std::string> requests = simulator.Look().requests;
			return std::any_of(requests.begin(), requests.end(), [&start](const std::string& line) { return (line.rfind(start, 0) == 0); });
		}
	};
}

TEST(IntegrationApaceBackend, EveryNewMessageIsNotAvailableYetThroughOneCapabilityCheck)
{
	ItLinkMachine machine;
	for (const BackendFeature feature : AllBackendFeatures())
		EXPECT_FALSE(machine.backend.Available(feature)) << BackendFeatureMessage(feature);
	std::string text;
	bool on = false;
	std::map<std::string, AxisReading> axes;
	std::vector<std::string> items;
	for (const BackendReply& reply : { machine.backend.ReadSimulation(on), machine.backend.SetSimulation(false), machine.backend.ReadAxes(axes),
		machine.backend.ReadParam("Motion", "Speed", text), machine.backend.WriteParam("Motion", "Speed", "5"), machine.backend.ReadDirty(items) })
	{
		EXPECT_FALSE(reply.ok);
		EXPECT_TRUE(reply.unavailable);
		EXPECT_NE(reply.detail.find("is not available yet"), std::string::npos);
	}
	// Nothing of it went over the line.
	for (const char* verb : { "sim.state", "sim.off", "axes.state", "param.get", "param.set", "app.dirty", "data.get", "process.trace", "log.tail" })
		EXPECT_FALSE(machine.AnySentStartingWith(verb)) << verb;
	// Switched on without its parser, a message says so instead of pretending.
	machine.backend.Capabilities().Enable(BackendFeature::ParamGet);
	EXPECT_TRUE(machine.backend.Available(BackendFeature::ParamGet));
	const BackendReply notWired = machine.backend.ReadParam("Motion", "Speed", text);
	EXPECT_FALSE(notWired.ok);
	EXPECT_FALSE(notWired.unavailable);
	EXPECT_NE(notWired.detail.find("not parsed yet"), std::string::npos);
}

TEST(IntegrationApaceBackend, SimulationIsSwitchedOnOnlyWhenItIsOffAndNeverOff)
{
	ItLinkMachine machine;
	EXPECT_TRUE(machine.backend.SetSimulation(true).ok);
	EXPECT_FALSE(machine.WasSent("sim.on"));   // already on: sim.on again would invalidate the homing
	ApaceSimulator::Switches switches = machine.simulator.Look().switches;
	switches.simulation = false;
	machine.simulator.SetSwitches(switches);
	EXPECT_TRUE(machine.backend.SetSimulation(true).ok);
	EXPECT_TRUE(machine.WasSent("sim.on"));
	EXPECT_FALSE(machine.backend.SetSimulation(false).ok);
	EXPECT_FALSE(machine.WasSent("sim.off"));
}

TEST(IntegrationApaceBackend, AProcessRunsThroughTheLinkAndItsEndIsObserved)
{
	ItLinkMachine machine;
	TestObservation observation;
	const BackendReply reply = machine.backend.RunProcess("SuitePassA", 60000, nullptr, observation);
	EXPECT_TRUE(reply.ok) << reply.detail;
	EXPECT_TRUE(observation.ran);
	EXPECT_EQ(observation.endState, "Done");
	// What APACE cannot answer yet is named, so those expectations are skipped.
	for (const char* message : { "axes.state", "data.get", "process.trace", "log.tail" })
		EXPECT_EQ(observation.unavailable.count(message), 1u) << message;
	EXPECT_TRUE(machine.backend.ResetAll().ok);
	EXPECT_TRUE(machine.WasSent("process.resetall"));

	TestObservation failing;
	EXPECT_TRUE(machine.backend.RunProcess("DemoFail", 60000, nullptr, failing).ok);   // it ran; it ended in an error
	EXPECT_TRUE(failing.ran);
	EXPECT_EQ(failing.endState, "Error");
	TestCaseSpec test;   // a test that wants Done is failed by it
	EXPECT_EQ(EvaluateCase(test, failing).overall, CheckVerdict::Fail);

	TestObservation unknown;
	const BackendReply missing = machine.backend.RunProcess("NoSuchProcess", 1000, nullptr, unknown);
	EXPECT_FALSE(missing.ok);
	EXPECT_FALSE(unknown.ran);
}

TEST(IntegrationApaceBackend, ATimeoutPausesTheProcessAndEndsInAnError)
{
	ItLinkMachine machine;
	machine.slow = true;
	TestObservation observation;
	const BackendReply reply = machine.backend.RunProcess("DemoRun", 1, nullptr, observation);   // 1 ms: far too little
	EXPECT_TRUE(reply.ok);
	EXPECT_EQ(observation.endState, "Error");
	EXPECT_NE(observation.endDetail.find("timeout"), std::string::npos);
	EXPECT_TRUE(machine.WasSent("process.pause DemoRun"));
}

TEST(IntegrationApaceBackend, ATestSetRunsThroughTheLinkWithTheMessagesThatExist)
{
	ItLinkMachine machine;
	TestSetSpec set;
	set.name = "Through the link";
	TestCaseSpec test;
	test.name = "Suite A ends Done";
	test.target = "SuitePassA";
	set.tests = { test };
	const SetRunResult run = RunTestSet(set, machine.backend);
	ASSERT_EQ(run.results.size(), 1u);
	const TestRunResult& result = run.results[0];
	EXPECT_EQ(result.state, RunState::Passed) << result.detail;
	EXPECT_EQ(result.backend, "APACE (simulation)");
	EXPECT_TRUE(result.dirtyUnverified);   // app.dirty does not exist yet: a clean state is not proved
	EXPECT_FALSE(run.blocked);
	const std::vector<std::string> requests = machine.simulator.Look().requests;
	const auto position = [&requests](const std::string& line) { return static_cast<std::size_t>(std::find(requests.begin(), requests.end(), line) - requests.begin()); };
	EXPECT_LT(position("process.resetall"), position("process.run SuitePassA"));
	EXPECT_EQ(std::count(requests.begin(), requests.end(), "process.resetall"), 2);   // Setup and Teardown
	for (const char* verb : { "param.", "app.dirty", "axes.state", "sim.state", "sim.off" })
		EXPECT_FALSE(machine.AnySentStartingWith(verb)) << verb;
	// A test with inputs cannot reach APACE yet and says which message it lacks.
	set.tests[0].inputs = { { "Motion", "Speed", "5" } };
	const SetRunResult withInputs = RunTestSet(set, machine.backend);
	ASSERT_EQ(withInputs.results.size(), 1u);
	EXPECT_EQ(withInputs.results[0].state, RunState::NotRunUnavailable);
	EXPECT_NE(withInputs.results[0].detail.find("param.set"), std::string::npos);
}
