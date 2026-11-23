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
	ASSERT_TRUE(ParseApaceAppState("ok\r\nsim=1\r\nfuture=7\r\nresourcesHw=2\r\nhw=AxisZ,Valve1\r\naxes=AxisX:sim,AxisZ:hw\r\nexecActive=A,B,C\r\nrunning=A,B\r\nlicence=demo", state));
	EXPECT_TRUE(state.known);
	EXPECT_TRUE(state.simulation);
	EXPECT_FALSE(state.loggedIn);   // missing: the careful value
	EXPECT_EQ(state.resourcesOnHardware, 2);
	EXPECT_EQ(state.hardware, "AxisZ,Valve1");
	EXPECT_EQ(state.running.size(), 2u);
	EXPECT_TRUE(state.executionActive);
	EXPECT_EQ(state.executing.size(), 3u);
	EXPECT_EQ(state.axes, 2);
	EXPECT_TRUE(state.licenceValid);   // demo counts
	ASSERT_TRUE(ParseApaceAppState("ok\nlogin=1\nuser=-\nsim=1\nresourcesHw=0\nhw=-\naxes=-\nlicence=expired\nexecActive=-\nrunning=-", state));
	EXPECT_TRUE(state.user.empty());
	EXPECT_TRUE(state.hardware.empty());
	EXPECT_EQ(state.axes, 0);
	EXPECT_FALSE(state.licenceValid);
	EXPECT_FALSE(state.executionActive);
	EXPECT_TRUE(state.running.empty());
	EXPECT_FALSE(ParseApaceAppState("err unknown verb", state));
	EXPECT_FALSE(state.known);
}

TEST(RedSquirrelApaceReplies, TheProcessListSkipsLinesWithoutATabAndNone)
{
	std::vector<ApaceProcessRow> rows;
	ASSERT_TRUE(ParseApaceProcessList("(none)", rows));
	EXPECT_TRUE(rows.empty());
	EXPECT_FALSE(ParseApaceProcessList("err something", rows));
	ASSERT_TRUE(ParseApaceProcessList("DemoRun\tState_Running exec=active,running err=0\t<open>\nsome note\nDemoFail\tState_Done exec=paused err=1", rows));
	ASSERT_EQ(rows.size(), 2u);
	EXPECT_EQ(rows[0].name, "DemoRun");
	EXPECT_EQ(rows[0].state, "State_Running");
	EXPECT_EQ(rows[0].flags, "active,running");
	EXPECT_TRUE(rows[0].active);
	EXPECT_TRUE(rows[0].open);
	EXPECT_EQ(rows[1].errors, 1);
	EXPECT_FALSE(rows[1].open);
	EXPECT_FALSE(rows[1].active);   // "paused" stays behind after Done: only "active" counts
	EXPECT_TRUE(rows[1].paused);
	EXPECT_FALSE(ApaceProcessIsRunning(rows[1].state, rows[1].active));
	EXPECT_EQ(ApaceStateLabel(rows[1].state), "Done");
}

TEST(RedSquirrelApaceReplies, TheProcessStateHasAHeaderAndNodeRows)
{
	ApaceProcessDetail detail;
	ASSERT_TRUE(ParseApaceProcessState("ok P\tState_Error exec=active err=1\tautostart=0\tstandalone=1\tresettable=1\tnodes=2\n-\t1\tA\tWait\tState_Done\t0\t-\nP\t2\tB\tMove Axis\tState_Error\t1\tout of range\tmore", detail));
	EXPECT_EQ(detail.name, "P");
	EXPECT_EQ(detail.state, "State_Error");
	EXPECT_TRUE(detail.resettable);
	ASSERT_EQ(detail.nodes.size(), 2u);
	EXPECT_TRUE(detail.active);
	EXPECT_TRUE(detail.nodes[0].path.empty());
	EXPECT_TRUE(detail.nodes[0].error.empty());   // "-" is no text
	EXPECT_EQ(detail.nodes[1].error, "out of range");
	EXPECT_TRUE(detail.nodes[1].breakpoint);
	EXPECT_FALSE(ParseApaceProcessState("err no process 'P'", detail));
}

TEST(RedSquirrelApaceReplies, LinesTheParserHasNoUseForAreCollected)
{
	std::vector<std::string> unexpected;
	ApaceAppState state;
	ASSERT_TRUE(ParseApaceAppState("ok\nsim=1\nfuture=7\nsome text\nlogin=1", state, &unexpected));
	EXPECT_EQ(unexpected, (std::vector<std::string>{ "future=7", "some text" }));
	unexpected.clear();
	std::vector<ApaceProcessRow> rows;
	ASSERT_TRUE(ParseApaceProcessList("(none)", rows, &unexpected));
	EXPECT_TRUE(unexpected.empty());
	ASSERT_TRUE(ParseApaceProcessList("A\tState_Idle exec=- err=0\nnot a row\nB\tRunning", rows, &unexpected));
	EXPECT_EQ(unexpected, (std::vector<std::string>{ "not a row", "B\tRunning" }));
	unexpected.clear();
	ApaceProcessDetail detail;
	ASSERT_TRUE(ParseApaceProcessState("ok P\tState_Idle exec=- err=0\tnodes=1\nP\t1\tA\tWait\tState_Idle\t0\t-\nshort\trow", detail, &unexpected));
	EXPECT_EQ(unexpected, (std::vector<std::string>{ "short\trow" }));
}

TEST(RedSquirrelApaceLinkClient, AnUnexpectedReplyLineIsNotedOnceWithItsVerb)
{
	ApaceLinkClient client(std::make_unique<ScriptedApaceTransport>([](const std::string& line)
	{
		ApaceReply reply;
		reply.arrived = true;
		reply.text = (line == "process.list") ? "A\tState_Idle exec=- err=0\nwarming up" : (line == "app.state") ? "ok\nsim=1\nnewKey=3" : "done";
		return reply;
	}), ApaceLinkClient::Timing{ 1000ms, 1, 0ms });
	client.Poll();
	client.Poll();   // the same lines again: noted once
	client.Send("process.pause A");
	EXPECT_EQ(client.UnexpectedLines(), (std::vector<std::string>{ "process.list: warming up", "app.state: newKey=3", "process.pause: done" }));
}

TEST(RedSquirrelApaceReplies, TheNoteAboutAnActiveExecutionIsReadNotReported)
{
	std::vector<ApaceProcessRow> rows;
	std::vector<std::string> unexpected;
	std::vector<std::string> stillActive;
	ASSERT_TRUE(ParseApaceProcessList("A\tState_Done exec=active err=0\n(execution active in: A, B - this blocks closing the app and editing graphs; clear it with \"process.reset\")",
		rows, &unexpected, &stillActive));
	EXPECT_EQ(rows.size(), 1u);
	EXPECT_TRUE(unexpected.empty());
	EXPECT_EQ(stillActive, (std::vector<std::string>{ "A", "B" }));
}

TEST(RedSquirrelApaceLinkClient, AStalledApaceKeepsTheLastStateAndIsNotAnUnexpectedLine)
{
	LinkFixture link;
	link.client.Watch("DemoRun");
	ASSERT_EQ(link.client.Poll()->processes.size(), 9u);
	ApaceSimulator::Switches switches;
	switches.stalled = true;
	link.simulator.SetSwitches(switches);
	const std::shared_ptr<const ApaceLinkSnapshot> stalled = link.client.Poll();
	EXPECT_TRUE(stalled->reachable);
	EXPECT_TRUE(stalled->stalled);
	EXPECT_EQ(stalled->processes.size(), 9u) << "what was known stays on screen";
	EXPECT_EQ(stalled->watched.nodes.size(), 5u);
	EXPECT_TRUE(link.client.UnexpectedLines().empty());
	const ApaceCommandRecord run = link.client.Send("process.run DemoRun");
	EXPECT_EQ(run.outcome, ApaceCommandOutcome::Refused);
	EXPECT_EQ(run.detail, std::string(kApaceStalledText));
	switches.stalled = false;
	link.simulator.SetSwitches(switches);
	EXPECT_FALSE(link.client.Poll()->stalled);
}

TEST(RedSquirrelApaceLinkClient, OneLostReplyKeepsTheAppStateAndTheWatchedNodes)
{
	LinkFixture link;
	link.client.Watch("DemoRun");
	ASSERT_TRUE(link.client.Poll()->app.known);
	link.loseReplyTo = "app.state";
	const std::shared_ptr<const ApaceLinkSnapshot> lostApp = link.client.Poll();
	EXPECT_TRUE(lostApp->app.known) << "the chips keep what they showed";
	EXPECT_EQ(lostApp->watched.nodes.size(), 5u);
	link.loseReplyTo = "process.state DemoRun";
	const std::shared_ptr<const ApaceLinkSnapshot> lostNodes = link.client.Poll();
	EXPECT_TRUE(lostNodes->app.known);
	EXPECT_EQ(lostNodes->watched.nodes.size(), 5u) << "the node rows are not cleared by one missed reply";
}

TEST(RedSquirrelApaceLinkClient, AnExecutionLeftActiveIsListedUntilAReset)
{
	LinkFixture link;
	ApaceSimulator::Switches switches;
	switches.leaveActive = true;
	link.simulator.SetSwitches(switches);
	ASSERT_EQ(link.client.Send("process.run DemoRun").outcome, ApaceCommandOutcome::Confirmed);
	link.simulator.Advance(10s);
	EXPECT_EQ(link.client.Poll()->stillActive, (std::vector<std::string>{ "DemoRun" }));
	EXPECT_EQ(link.client.Send("process.reset DemoRun").outcome, ApaceCommandOutcome::Confirmed);
	EXPECT_TRUE(link.client.Poll()->stillActive.empty());
	EXPECT_TRUE(link.client.UnexpectedLines().empty());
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
	reply.text = "err refused pause first";
	EXPECT_EQ(KindOfApaceReply(reply), ApaceReplyKind::Refused);
	EXPECT_EQ(ApaceReplyReason(reply), "pause first");
	reply.text = "err need: process.run <name>";
	EXPECT_EQ(ApaceReplyReason(reply), "need: process.run <name>");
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
	ASSERT_EQ(snapshot->processes.size(), 9u);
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
	EXPECT_EQ(second.detail, "execution already active: DemoRun");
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
	link.client.Send("axes.cmd AxisZ Stop");
	EXPECT_TRUE(link.WasSent("axes.cmd AxisZ Stop"));
	// Abort is what people read; both words are accepted and the wire carries the one APACE is reported to expect.
	EXPECT_EQ(link.client.Send("axes.cmd AxisZ Abort").outcome, ApaceCommandOutcome::Confirmed);
	EXPECT_EQ(link.client.Send("axes.cmd AxisZ Atop").outcome, ApaceCommandOutcome::Confirmed);
	EXPECT_TRUE(link.WasSent("axes.cmd AxisZ " + std::string(kApaceAbortOnWire)));
	EXPECT_EQ(ApaceWireLine("axes.cmd AxisZ Abort"), "axes.cmd AxisZ " + std::string(kApaceAbortOnWire));
	EXPECT_EQ(ApaceWireLine("axes.cmd Abort Stop"), "axes.cmd Abort Stop");   // an axis that happens to be called Abort
	EXPECT_EQ(ApaceWireLine("process.run Abort"), "process.run Abort");
	EXPECT_EQ(link.client.Snapshot()->log.back().sent, "axes.cmd AxisZ Atop");   // the log shows what was asked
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
	EXPECT_EQ(link.client.Poll()->processes.size(), 9u);   // the old verbs still read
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
