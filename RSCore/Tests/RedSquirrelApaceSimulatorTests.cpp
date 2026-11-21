#include <gtest/gtest.h>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceTransport.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	std::string StateOf(const ApaceSimulator& simulator, const std::string& name)
	{
		for (const ApaceSimulator::SimulatedProcess& process : simulator.Look().processes)
			if (process.name == name)
				return process.state;
		return "missing";
	}
}

TEST(RedSquirrelApaceSimulator, DemoRunGoesFromIdleThroughRunningToDone)
{
	ApaceSimulator simulator(4s);
	EXPECT_EQ(simulator.Answer("ping"), "pong");
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Idle");
	EXPECT_EQ(simulator.Answer("process.run DemoRun"), "ok accepted");
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Running");
	simulator.Advance(9s);   // two nodes done, the third runs
	const ApaceSimulator::View view = simulator.Look();
	EXPECT_EQ(view.processes[0].nodes[1].state, "State_Done");
	EXPECT_EQ(view.processes[0].nodes[2].state, "State_Running");
	simulator.Advance(12s);
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Done");
	EXPECT_NE(simulator.Answer("process.list").find("DemoRun\tState_Done exec=- err=0"), std::string::npos);
}

TEST(RedSquirrelApaceSimulator, DemoFailStopsOnItsThirdNodeWithTheErrorText)
{
	ApaceSimulator simulator(1s);
	ASSERT_EQ(simulator.Answer("process.run DemoFail"), "ok accepted");
	simulator.Advance(10s);
	EXPECT_EQ(StateOf(simulator, "DemoFail"), "State_Error");
	const std::string state = simulator.Answer("process.state DemoFail");
	EXPECT_EQ(state.rfind("ok DemoFail\tState_Error\t", 0), 0u) << state;
	EXPECT_NE(state.find("\tnodes=5"), std::string::npos);
	EXPECT_NE(state.find("MoveToPlace\tNodeAxisMove\tState_Error\t0\ttarget 480.0 is outside the travel range 0 to 300"), std::string::npos) << state;
	EXPECT_NE(simulator.Answer("process.list").find("DemoFail\tState_Error exec=P err=1"), std::string::npos);
}

TEST(RedSquirrelApaceSimulator, ARunIsRefusedWithoutSimulationLoginLicenceOrWithHardware)
{
	ApaceSimulator simulator;
	ApaceSimulator::Switches switches;
	switches.simulation = false;
	simulator.SetSwitches(switches);
	EXPECT_EQ(simulator.Answer("process.run DemoRun").rfind("err ", 0), 0u);
	EXPECT_NE(simulator.Answer("app.state").find("\nsim=0"), std::string::npos);
	EXPECT_EQ(simulator.Answer("sim.on").rfind("ok", 0), 0u);
	EXPECT_NE(simulator.Answer("app.state").find("\nsim=1"), std::string::npos);

	switches = {};
	switches.resourceOnHardware = true;
	simulator.SetSwitches(switches);
	EXPECT_EQ(simulator.Answer("process.run DemoRun").rfind("err ", 0), 0u);
	EXPECT_NE(simulator.Answer("app.state").find("\nresourcesHw=1"), std::string::npos);

	switches = {};
	switches.loggedIn = false;
	simulator.SetSwitches(switches);
	EXPECT_EQ(simulator.Answer("process.run DemoRun").rfind("err ", 0), 0u);
	EXPECT_EQ(simulator.Answer("process.start DemoRun"), "ok started");   // the old verb says ok and starts nothing
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Idle");

	switches = {};
	switches.licenceValid = false;
	simulator.SetSwitches(switches);
	EXPECT_EQ(simulator.Answer("process.run DemoRun").rfind("err ", 0), 0u);
}

TEST(RedSquirrelApaceSimulator, ASecondRunWhileRunningIsRefusedAndResetAllMakesEverythingIdle)
{
	ApaceSimulator simulator(1s);
	ASSERT_EQ(simulator.Answer("process.run DemoRun"), "ok accepted");
	EXPECT_EQ(simulator.Answer("process.run DemoRun"), "err already running");
	simulator.Advance(10s);
	ASSERT_EQ(simulator.Answer("process.run DemoFail"), "ok accepted");
	simulator.Advance(10s);
	EXPECT_EQ(simulator.Answer("process.resetall").rfind("ok", 0), 0u);
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Idle");
	EXPECT_EQ(StateOf(simulator, "DemoFail"), "State_Idle");
}

TEST(RedSquirrelApaceSimulator, SteppingNeedsAStartedAndPausedProcess)
{
	ApaceSimulator simulator(1s);
	EXPECT_EQ(simulator.Answer("process.step DemoRun"), "err not started");
	ASSERT_EQ(simulator.Answer("process.run DemoRun"), "ok accepted");
	EXPECT_EQ(simulator.Answer("process.step DemoRun"), "err not paused");
	EXPECT_EQ(simulator.Answer("process.pause DemoRun"), "ok paused");
	simulator.Advance(10s);   // a paused process does not move
	EXPECT_EQ(simulator.Look().processes[0].nodes[0].state, "State_Running");
	EXPECT_EQ(simulator.Answer("process.step DemoRun"), "ok stepped");
	EXPECT_EQ(simulator.Look().processes[0].nodes[0].state, "State_Done");
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Paused");
	EXPECT_EQ(simulator.Answer("process.continue DemoRun"), "ok continued");
	simulator.Advance(10s);
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Done");
}

TEST(RedSquirrelApaceSimulator, AnOlderApaceDoesNotKnowTheNewVerbs)
{
	ApaceSimulator simulator;
	ApaceSimulator::Switches switches;
	switches.newVerbs = false;
	simulator.SetSwitches(switches);
	for (const char* verb : { "app.state", "process.state DemoRun", "sim.on", "process.run DemoRun", "process.step DemoRun", "process.resetall" })
		EXPECT_EQ(simulator.Answer(verb), "err unknown verb") << verb;
	EXPECT_EQ(simulator.Answer("process.list").rfind("ok", 0), 0u);
	EXPECT_EQ(simulator.Answer("teleport"), "err unknown verb");
}

TEST(RedSquirrelApaceSimulator, TheServerAnswersOverTcpAndMovesTimeItself)
{
	ApaceSimulator simulator(30ms);
	ApaceSimulatorServer server(simulator);
	std::string error;
	ASSERT_TRUE(server.Start(0, error)) << error;
	const std::unique_ptr<ApaceTransport> transport = MakeApaceTcpTransport(server.Port());
	EXPECT_EQ(transport->Exchange("ping", 2s).text, "pong");
	EXPECT_EQ(transport->Exchange("process.run DemoRun", 2s).text, "ok accepted");
	std::string list;
	for (int attempt = 0; attempt < 100 && list.find("DemoRun\tState_Done") == std::string::npos; ++attempt)
	{
		std::this_thread::sleep_for(20ms);
		list = transport->Exchange("process.list", 2s).text;
	}
	EXPECT_NE(list.find("DemoRun\tState_Done"), std::string::npos) << list;
	EXPECT_GE(simulator.Look().requests.size(), 3u);
}
