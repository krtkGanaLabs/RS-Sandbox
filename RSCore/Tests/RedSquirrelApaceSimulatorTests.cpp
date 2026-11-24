#include <gtest/gtest.h>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceReplies.h"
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
	EXPECT_EQ(simulator.Answer("process.run DemoRun"), "ok accepted DemoRun\tState_Idle exec=- err=0");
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
	ASSERT_EQ(simulator.Answer("process.run DemoFail").rfind("ok accepted DemoFail", 0), 0u);
	simulator.Advance(10s);
	EXPECT_EQ(StateOf(simulator, "DemoFail"), "State_Error");
	const std::string state = simulator.Answer("process.state DemoFail");
	EXPECT_EQ(state.rfind("ok DemoFail\tState_Error exec=active err=1\t", 0), 0u) << state;
	EXPECT_NE(state.find("\tnodes=5"), std::string::npos);
	EXPECT_NE(state.find("MoveToPlace\tNodeAxisMove\tState_Error\t0\ttarget 480.0 is outside the travel range 0 to 300"), std::string::npos) << state;
	EXPECT_NE(simulator.Answer("process.list").find("DemoFail\tState_Error exec=active err=1"), std::string::npos);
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
	EXPECT_NE(simulator.Answer("app.state").find("\nresourcesHw=1\nhw=AxisZ\naxes=AxisX:sim,AxisY:sim,AxisZ:hw\nlicence=licensed\nexecActive=-\nrunning=-"), std::string::npos);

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
	ASSERT_EQ(simulator.Answer("process.run DemoRun").rfind("ok accepted DemoRun", 0), 0u);
	EXPECT_EQ(simulator.Answer("process.run DemoRun"), "err refused execution already active: DemoRun");
	simulator.Advance(10s);
	ASSERT_EQ(simulator.Answer("process.run DemoFail").rfind("ok accepted DemoFail", 0), 0u);
	simulator.Advance(10s);
	EXPECT_EQ(simulator.Answer("process.resetall").rfind("ok queued=2\tidle=7\trefused=0\nDemoRun\tqueued\nDemoFail\tqueued\nSuitePassA\tidle", 0), 0u);
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Idle");
	EXPECT_EQ(StateOf(simulator, "DemoFail"), "State_Idle");
}

TEST(RedSquirrelApaceSimulator, TheSuiteProcessesPassExceptTheOneThatFailsAtItsSecondNode)
{
	ApaceSimulator simulator(1s);
	for (const char* name : { "SuitePassA", "SuitePassB", "SuitePassC", "SuiteFailB" })
	{
		ASSERT_EQ(simulator.Answer(std::string("process.run ") + name).rfind("ok accepted", 0), 0u) << name;
		simulator.Advance(10s);
	}
	EXPECT_EQ(StateOf(simulator, "SuitePassA"), "State_Done");
	EXPECT_EQ(StateOf(simulator, "SuitePassC"), "State_Done");
	EXPECT_EQ(StateOf(simulator, "SuiteFailB"), "State_Error");
	EXPECT_NE(simulator.Answer("process.state SuiteFailB").find("WaitVacuum\tNodeWait\tState_Error\t0\tvacuum was not reached within 500 ms"), std::string::npos);
}

TEST(RedSquirrelApaceSimulator, SteppingNeedsAStartedAndPausedProcess)
{
	ApaceSimulator simulator(1s);
	EXPECT_EQ(simulator.Answer("process.step DemoRun"), "err refused not started: use process.run");
	ASSERT_EQ(simulator.Answer("process.run DemoRun").rfind("ok accepted DemoRun", 0), 0u);
	EXPECT_EQ(simulator.Answer("process.step DemoRun"), "err refused pause first");
	EXPECT_EQ(simulator.Answer("process.pause DemoRun"), "ok paused DemoRun: State_Ready exec=active,paused err=0");
	simulator.Advance(10s);   // a paused process does not move
	EXPECT_EQ(simulator.Look().processes[0].nodes[0].state, "State_Running");
	EXPECT_EQ(simulator.Answer("process.step DemoRun").rfind("ok stepped=1\tprocess=DemoRun\tmode=ready", 0), 0u);
	EXPECT_EQ(simulator.Look().processes[0].nodes[0].state, "State_Done");
	EXPECT_EQ(StateOf(simulator, "DemoRun"), "State_Paused");
	EXPECT_EQ(simulator.Answer("process.continue DemoRun").rfind("ok continued DemoRun", 0), 0u);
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
	EXPECT_EQ(simulator.Answer("process.list").rfind("DemoRun\tState_Idle exec=- err=0\t<open>", 0), 0u);   // rows only, no "ok" line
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
	EXPECT_EQ(transport->Exchange("process.run DemoRun", 2s).text.rfind("ok accepted", 0), 0u);
	std::string list;
	for (int attempt = 0; attempt < 100 && list.find("DemoRun\tState_Done") == std::string::npos; ++attempt)
	{
		std::this_thread::sleep_for(20ms);
		list = transport->Exchange("process.list", 2s).text;
	}
	EXPECT_NE(list.find("DemoRun\tState_Done"), std::string::npos) << list;
	EXPECT_GE(simulator.Look().requests.size(), 3u);
}

TEST(RedSquirrelApaceSimulator, ThePagesMessagesAnswerInTheirShapes)
{
	ApaceSimulator simulator(1s);
	ApaceAppInfo info;
	ASSERT_TRUE(ParseApaceAppInfo(simulator.Answer("app.info"), info));
	EXPECT_EQ(info.version, "simulator 1.0");
	EXPECT_EQ(info.user, "simulator");
	bool simulation = false;
	ASSERT_TRUE(ParseApaceSimState(simulator.Answer("sim.state"), simulation));
	EXPECT_TRUE(simulation);
	simulator.Answer("process.run DemoFail");
	simulator.Advance(10s);
	std::vector<ApaceLogLine> lines;
	ASSERT_TRUE(ParseApaceLogTail(simulator.Answer("log.tail 0 50"), lines));
	ASSERT_FALSE(lines.empty());
	EXPECT_EQ(lines.back().level, "ERROR");
	EXPECT_NE(lines.back().text.find("outside the travel range"), std::string::npos);
	EXPECT_EQ(lines.back().time.front(), '[');   // as APACE writes it: "[2026:11:24 22:14:58.788]"
	EXPECT_EQ(ApaceLogClock("[2026:11:24 22:14:58.788]"), "22:14:58");
	EXPECT_EQ(ApaceLogLastId(simulator.Answer("log.tail 0 1")), lines.back().id);
	EXPECT_EQ(simulator.Answer("log.tail x"), "err need: log.tail <after-id> <max>");
	// While an execution is active (here: stopped on an error) APACE refuses app.dirty.
	EXPECT_EQ(simulator.Answer("app.dirty"), "err refused running");
	EXPECT_EQ(simulator.Answer("process.resetall").rfind("ok", 0), 0u);
	std::string selected;
	ASSERT_TRUE(ParseApaceSelected(simulator.Answer("process.selected"), selected));
	EXPECT_EQ(selected, "DemoRun");
	EXPECT_EQ(simulator.Answer("process.check Nothing").rfind("err no process \"Nothing\"; have: ", 0), 0u);
	std::vector<ApaceGraphProblem> found;
	ASSERT_TRUE(ParseApaceProcessCheck(simulator.Answer("process.check PickAndPlace"), found));
	ASSERT_EQ(found.size(), 4u);
	EXPECT_EQ(found[2].kind, "cycle");
	// The refusals of the messages that change something, in APACE's order, and their words for a person.
	simulator.Answer("simulator.set moving 1");
	EXPECT_EQ(simulator.Answer("sim.off"), "err refused axis not at standstill: AxisY");
	EXPECT_EQ(ApaceRefusalInWords("axis not at standstill: AxisY"), "an axis is still moving (AxisY): wait until it stands still");
	simulator.Answer("simulator.set moving 0");
	simulator.Answer("simulator.set login 0");
	EXPECT_EQ(simulator.Answer("app.close discard"), "err refused no active session");
	EXPECT_EQ(simulator.Answer("sim.off"), "err refused no active session");
	EXPECT_EQ(ApaceRefusalInWords("no active session"), "nobody is logged in: log in to APACE");
	EXPECT_EQ(ApaceRefusalInWords("running"), "a process is running: stop the run first");
	simulator.Answer("simulator.set login 1");
	EXPECT_EQ(simulator.Answer("param.get Global DryRun"), "ok 0");
	EXPECT_EQ(simulator.Answer("param.set global DryRun on"), "ok old=0");
	EXPECT_EQ(simulator.Answer("param.set Global DryRun maybe"), "err invalid value not a boolean (0|1|true|false|on|off): maybe");
	EXPECT_EQ(simulator.Answer("data.get machine state"), "ok Idle");
	EXPECT_EQ(simulator.Answer("process.trace"), "err no trace: the time profiler holds no recording");
	std::vector<ApaceLogLine> later;
	ASSERT_TRUE(ParseApaceLogTail(simulator.Answer("log.tail " + std::to_string(lines.back().id) + " 50"), later));
	EXPECT_TRUE(later.empty());   // only what came after the id
	std::vector<std::string> modules;
	ASSERT_TRUE(ParseApaceDirty(simulator.Answer("app.dirty"), modules));
	EXPECT_TRUE(modules.empty());
	std::vector<ApaceProcessRow> rows;
	ASSERT_TRUE(ParseApaceProcessList(simulator.Answer("process.list"), rows));
	EXPECT_TRUE(rows.front().open);
	EXPECT_FALSE(rows[1].open);
	std::map<std::string, std::string> groups;
	ASSERT_TRUE(ParseApaceProcessGroups(simulator.Answer("process.groups"), groups));
	EXPECT_EQ(groups.at("DemoRun"), "Definition");
	EXPECT_EQ(groups.at("_Homing"), "Global");
	// Axes: axes.state carries power, position, homed and state; axes.list is as APACE has it today.
	std::vector<ApaceAxisRow> axes;
	ASSERT_TRUE(ParseApaceAxisState(simulator.Answer("axes.state"), axes));
	ASSERT_EQ(axes.size(), 3u);
	EXPECT_EQ(axes[2].homed, "no");
	EXPECT_EQ(axes[0].position, "12.500");
	ASSERT_TRUE(ParseApaceAxisList(simulator.Answer("axes.list"), axes));
	ASSERT_EQ(axes.size(), 3u);
	EXPECT_EQ(axes[0].type, "Linear");
	EXPECT_EQ(axes[0].mode, "sim");
	EXPECT_EQ(axes[0].state, "Idle");
	EXPECT_EQ(axes[0].position, "12.500");
	EXPECT_TRUE(axes[0].homed.empty());   // the list does not say
	std::vector<std::string> problems;
	ASSERT_TRUE(ParseApaceGraphProblems(simulator.Answer("graph.problems"), problems));
	EXPECT_EQ(problems.size(), 3u);
}

TEST(RedSquirrelApaceSimulator, SwitchingSimulationOnLeavesMcParUnsavedUntilItIsPutBack)
{
	ApaceSimulator simulator(1s);
	simulator.Answer("simulator.set simulation 0");
	EXPECT_EQ(simulator.Answer("sim.on").rfind("ok sim.on", 0), 0u);
	EXPECT_EQ(simulator.Answer("app.dirty"), "ok modules=1\nMcPar");
	EXPECT_EQ(simulator.Answer("quit"), "ok");
	EXPECT_FALSE(simulator.ExitRequested());   // its dialog is open
	EXPECT_EQ(simulator.Answer("sim.off"), "ok sim.off");
	EXPECT_EQ(simulator.Answer("app.dirty"), "ok modules=0");
	EXPECT_EQ(simulator.Answer("app.close discard"), "err refused simulation-off");   // like APACE: no close with simulation off
	EXPECT_FALSE(simulator.ExitRequested());
	simulator.Answer("simulator.set simulation 1");
	EXPECT_EQ(simulator.Answer("app.close discard"), "ok closing");
	EXPECT_TRUE(simulator.ExitRequested());
	EXPECT_EQ(ApaceSimulator(1s).Answer("simulator.set pageverbs 0"), "ok pageverbs=0");
}
