#include <gtest/gtest.h>

#include <algorithm>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceLinkClient.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	// A client whose transport is the simulator, in memory. loseReplyTo: the reply to this line is lost once, after
	// the simulator has acted on it; unreachable: nothing answers.
	struct LinkFixture
	{
		ApaceSimulator simulator{ 1s };
		std::string loseReplyTo;
		bool unreachable = false;
		ApaceLinkClient client{ std::make_unique<ScriptedApaceTransport>([this](const std::string& line)
		{
			ApaceReply reply;
			if (unreachable)
			{
				reply.error = "not connected: nothing listens";
				return reply;
			}
			reply.text = simulator.Answer(line);
			reply.arrived = (line != loseReplyTo);
			if (!reply.arrived)
			{
				reply.error = "timeout";
				loseReplyTo.clear();
			}
			return reply;
		}), ApaceLinkClient::Timing{ 1000ms, 3, 0ms } };

		bool WasSent(const std::string& line) const
		{
			const std::vector<std::string> requests = simulator.Look().requests;
			return (std::find(requests.begin(), requests.end(), line) != requests.end());
		}
	};

	ApaceLinkClient::Confirmed IsRunning(const std::string& name)
	{
		return [name](const ApaceLinkSnapshot& snapshot)
		{
			return std::any_of(snapshot.processes.begin(), snapshot.processes.end(),
				[&name](const ApaceProcessRow& row) { return row.name == name && row.state == "State_Running"; });
		};
	}
}

TEST(RedSquirrelApaceReplies, AppStateToleratesMissingAndUnknownKeys)
{
	ApaceAppState state;
	ASSERT_TRUE(ParseApaceAppState("ok\r\nsim=1\r\nfuture=7\r\nresourcesHw=2\r\nhw=AxisZ,Valve1\r\nrunning=A,B\r\nlicence=valid", state));
	EXPECT_TRUE(state.known);
	EXPECT_TRUE(state.simulation);
	EXPECT_FALSE(state.loggedIn);   // missing: the careful value
	EXPECT_EQ(state.resourcesOnHardware, 2);
	EXPECT_EQ(state.hardware, "AxisZ,Valve1");
	EXPECT_EQ(state.running.size(), 2u);
	EXPECT_TRUE(state.licenceValid);
	EXPECT_FALSE(ParseApaceAppState("err unknown verb", state));
	EXPECT_FALSE(state.known);
}

TEST(RedSquirrelApaceReplies, TheProcessListSkipsLinesWithoutATabAndNone)
{
	std::vector<ApaceProcessRow> rows;
	ASSERT_TRUE(ParseApaceProcessList("ok\n(none)", rows));
	EXPECT_TRUE(rows.empty());
	ASSERT_TRUE(ParseApaceProcessList("ok 2\nDemoRun\tState_Running exec=R err=0\topen\nsome note\nDemoFail\tState_Error exec=P err=1", rows));
	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(rows[0].name, "DemoRun");
	EXPECT_EQ(rows[0].state, "State_Running");
	EXPECT_EQ(rows[0].flags, "R");
	EXPECT_TRUE(rows[0].open);
	EXPECT_EQ(rows[1].errors, 1);
	EXPECT_FALSE(rows[1].open);
	EXPECT_EQ(ApaceStateLabel(rows[1].state), "Error");
}

TEST(RedSquirrelApaceReplies, TheProcessStateHasAHeaderAndNodeRows)
{
	ApaceProcessDetail detail;
	ASSERT_TRUE(ParseApaceProcessState("ok P\tState_Error\tautostart=0\tstandalone=1\tresettable=1\tnodes=2\nP/A\t1\tA\tNodeStep\tState_Done\t0\t\nP/B\t2\tB\tNodeAxisMove\tState_Error\t1\tout of range\tmore", detail));
	EXPECT_EQ(detail.name, "P");
	EXPECT_EQ(detail.state, "State_Error");
	EXPECT_TRUE(detail.resettable);
	ASSERT_EQ(detail.nodes.size(), 2u);
	EXPECT_EQ(detail.nodes[1].error, "out of range");
	EXPECT_TRUE(detail.nodes[1].breakpoint);
	EXPECT_FALSE(ParseApaceProcessState("err no process 'P'", detail));
}

TEST(RedSquirrelApaceReplies, AReplyIsOkRefusedUnsupportedOrNothing)
{
	ApaceReply reply;
	EXPECT_EQ(KindOfApaceReply(reply), ApaceReplyKind::Nothing);
	reply.arrived = true;
	reply.text = "pong";
	EXPECT_EQ(KindOfApaceReply(reply), ApaceReplyKind::Ok);
	reply.text = "err unknown verb";
	EXPECT_EQ(KindOfApaceReply(reply), ApaceReplyKind::Unsupported);
	EXPECT_EQ(ApaceReplyReason(reply), "not supported by this APACE build");
	reply.text = "err already running";
	EXPECT_EQ(KindOfApaceReply(reply), ApaceReplyKind::Refused);
	EXPECT_EQ(ApaceReplyReason(reply), "already running");
}

TEST(RedSquirrelApaceLinkClient, PollPublishesAppStateProcessesAndTheWatchedNodes)
{
	LinkFixture link;
	EXPECT_FALSE(link.client.Snapshot()->reachable);
	link.client.Watch("DemoFail");
	const std::shared_ptr<const ApaceLinkSnapshot> snapshot = link.client.Poll();
	EXPECT_TRUE(snapshot->reachable);
	EXPECT_TRUE(snapshot->app.known);
	EXPECT_TRUE(snapshot->app.simulation);
	ASSERT_EQ(snapshot->processes.size(), 2u);
	EXPECT_EQ(snapshot->watched.name, "DemoFail");
	EXPECT_EQ(snapshot->watched.nodes.size(), 5u);
	EXPECT_EQ(link.client.Snapshot()->revision, snapshot->revision);
}

TEST(RedSquirrelApaceLinkClient, AnUnreachableApaceIsASnapshotWithTheReason)
{
	LinkFixture link;
	link.unreachable = true;
	const std::shared_ptr<const ApaceLinkSnapshot> snapshot = link.client.Poll();
	EXPECT_FALSE(snapshot->reachable);
	EXPECT_EQ(snapshot->problem.rfind("not connected", 0), 0u);
	EXPECT_FALSE(link.client.Ping());
	EXPECT_EQ(link.client.Send("process.run DemoRun").outcome, ApaceCommandOutcome::Refused);   // the state is not known
}

TEST(RedSquirrelApaceLinkClient, ARunIsConfirmedByTheStateAndASecondOneIsRefused)
{
	LinkFixture link;
	const ApaceCommandRecord first = link.client.Send("process.run DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(first.outcome, ApaceCommandOutcome::Confirmed) << first.detail;
	const ApaceCommandRecord second = link.client.Send("process.run DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(second.outcome, ApaceCommandOutcome::Refused);
	EXPECT_EQ(second.detail, "already running");
	EXPECT_EQ(link.client.Snapshot()->log.size(), 2u);
}

TEST(RedSquirrelApaceLinkClient, NothingIsSentWhileAResourceIsOnHardwareButStoppingAlwaysIs)
{
	LinkFixture link;
	ApaceSimulator::Switches switches;
	switches.resourceOnHardware = true;
	link.simulator.SetSwitches(switches);
	const ApaceCommandRecord run = link.client.Send("process.run DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(run.outcome, ApaceCommandOutcome::Refused);
	EXPECT_NE(run.detail.find("on hardware"), std::string::npos) << run.detail;
	EXPECT_FALSE(link.WasSent("process.run DemoRun"));
	EXPECT_EQ(link.client.Send("sim.on").outcome, ApaceCommandOutcome::Refused);
	EXPECT_FALSE(link.WasSent("sim.on"));
	link.client.Send("axes.cmd AxisZ Stop");
	EXPECT_TRUE(link.WasSent("axes.cmd AxisZ Stop"));
	link.client.Send("process.pause DemoRun");
	EXPECT_TRUE(link.WasSent("process.pause DemoRun"));
	EXPECT_EQ(link.client.Send("axes.cmd AxisZ StartAbs 100").outcome, ApaceCommandOutcome::Refused);   // motion: not a link command
	EXPECT_EQ(link.client.Send("process.delete DemoRun").outcome, ApaceCommandOutcome::Refused);
	EXPECT_FALSE(link.WasSent("process.delete DemoRun"));
}

TEST(RedSquirrelApaceLinkClient, SimulationIsSwitchedOnFirstAndNeverAssumed)
{
	LinkFixture link;
	ApaceSimulator::Switches switches;
	switches.simulation = false;
	link.simulator.SetSwitches(switches);
	const ApaceCommandRecord refused = link.client.Send("process.run DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(refused.outcome, ApaceCommandOutcome::Refused);
	EXPECT_EQ(refused.detail, "global simulation is off");
	EXPECT_FALSE(link.WasSent("process.run DemoRun"));
	const ApaceCommandRecord simulationOn = link.client.Send("sim.on", [](const ApaceLinkSnapshot& snapshot) { return snapshot.app.simulation; });
	EXPECT_EQ(simulationOn.outcome, ApaceCommandOutcome::Confirmed);
	EXPECT_EQ(link.client.Send("process.run DemoRun", IsRunning("DemoRun")).outcome, ApaceCommandOutcome::Confirmed);
}

TEST(RedSquirrelApaceLinkClient, AnOlderApaceCannotConfirmSimulationSoNothingRuns)
{
	LinkFixture link;
	ApaceSimulator::Switches switches;
	switches.newVerbs = false;
	link.simulator.SetSwitches(switches);
	EXPECT_FALSE(link.client.Poll()->app.known);
	EXPECT_EQ(link.client.Poll()->processes.size(), 2u);   // the old verbs still read
	const ApaceCommandRecord run = link.client.Send("process.run DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(run.outcome, ApaceCommandOutcome::Refused);
	EXPECT_FALSE(link.WasSent("process.run DemoRun"));
}

TEST(RedSquirrelApaceLinkClient, ALostReplyIsJudgedByTheStateReadAfterwards)
{
	LinkFixture ran;
	ran.loseReplyTo = "process.run DemoRun";
	EXPECT_EQ(ran.client.Send("process.run DemoRun", IsRunning("DemoRun")).outcome, ApaceCommandOutcome::Confirmed);   // it did run

	LinkFixture notSeen;
	notSeen.loseReplyTo = "process.pause DemoRun";
	const ApaceCommandRecord pause = notSeen.client.Send("process.pause DemoRun", IsRunning("DemoRun"));
	EXPECT_EQ(pause.outcome, ApaceCommandOutcome::Unknown);
	EXPECT_EQ(pause.detail, "timeout");
}
