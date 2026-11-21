#include <gtest/gtest.h>

#include <algorithm>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceRun.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	// The simulator behind a client, in memory. While down nothing answers; Launch brings it up.
	struct RunFixture
	{
		ApaceSimulator simulator{ 1s };
		bool down = false;
		ApaceLinkClient client{ std::make_unique<ScriptedApaceTransport>([this](const std::string& line)
		{
			ApaceReply reply;
			reply.arrived = !down;
			if (down)
				reply.error = "not connected: nothing listens";
			else
				reply.text = simulator.Answer(line);
			return reply;
		}), ApaceLinkClient::Timing{ 1000ms, 3, 0ms } };

		bool WasSent(const std::string& line) const
		{
			const std::vector<std::string> requests = simulator.Look().requests;
			return (std::find(requests.begin(), requests.end(), line) != requests.end());
		}

		void Set(const std::function<void(ApaceSimulator::Switches&)>& change)
		{
			ApaceSimulator::Switches switches;
			change(switches);
			simulator.SetSwitches(switches);
		}
	};

	std::size_t FailedStep(const ApaceRunReport& report)
	{
		for (std::size_t index = 0; index < report.steps.size(); ++index)
			if (report.steps[index].state == ApaceRunStep::State::Failed)
				return index;
		return report.steps.size();
	}
}

TEST(RedSquirrelApaceRun, ANameIsExactOrAUniqueStartElseTheChoicesAreGiven)
{
	const std::vector<ApaceProcessRow> rows = { { "DemoRun" }, { "DemoFail" }, { "Pick" } };
	std::vector<std::string> choices;
	EXPECT_EQ(ResolveApaceProcess("demorun", rows, choices), "DemoRun");
	EXPECT_EQ(ResolveApaceProcess("pi", rows, choices), "Pick");
	EXPECT_TRUE(choices.empty());
	EXPECT_EQ(ResolveApaceProcess("demo", rows, choices), "");
	EXPECT_EQ(choices.size(), 2u);
	EXPECT_EQ(ResolveApaceProcess("nothing", rows, choices), "");
	EXPECT_EQ(choices.size(), 3u);
}

TEST(RedSquirrelApaceRun, TheChainStartsDemoRunAndReportsEveryStep)
{
	RunFixture link;
	int progressCalls = 0;
	ApaceRunHooks hooks;
	hooks.progress = [&progressCalls](const ApaceRunReport&) { ++progressCalls; };
	const ApaceRunReport report = RunApaceProcess(link.client, "demorun", hooks);
	EXPECT_TRUE(report.started) << report.failure;
	EXPECT_EQ(report.process, "DemoRun");
	ASSERT_EQ(report.steps.size(), 5u);
	EXPECT_EQ(FailedStep(report), 5u);
	EXPECT_EQ(progressCalls, 5);
	EXPECT_FALSE(link.WasSent("sim.on"));   // it was on already
	EXPECT_FALSE(link.WasSent("process.start DemoRun"));
	EXPECT_EQ(link.client.Snapshot()->watched.name, "DemoRun");
}

TEST(RedSquirrelApaceRun, SimulationIsSwitchedOnWhenItIsOff)
{
	RunFixture link;
	link.Set([](ApaceSimulator::Switches& switches) { switches.simulation = false; });
	const ApaceRunReport report = RunApaceProcess(link.client, "DemoRun");
	EXPECT_TRUE(report.started) << report.failure;
	EXPECT_TRUE(link.WasSent("sim.on"));
	EXPECT_EQ(report.steps[3].detail, "switched on");
}

TEST(RedSquirrelApaceRun, NothingStartsWithAResourceOnHardwareNoLoginNoLicenceOrAnOlderApace)
{
	const std::vector<std::function<void(ApaceSimulator::Switches&)>> blockers = {
		[](ApaceSimulator::Switches& switches) { switches.resourceOnHardware = true; },
		[](ApaceSimulator::Switches& switches) { switches.loggedIn = false; },
		[](ApaceSimulator::Switches& switches) { switches.licenceValid = false; },
		[](ApaceSimulator::Switches& switches) { switches.newVerbs = false; },
	};
	for (const auto& blocker : blockers)
	{
		RunFixture link;
		link.Set(blocker);
		const ApaceRunReport report = RunApaceProcess(link.client, "DemoRun");
		EXPECT_FALSE(report.started);
		EXPECT_EQ(FailedStep(report), 2u) << report.failure;
		EXPECT_EQ(report.steps[3].state, ApaceRunStep::State::Pending);   // never past a failed step
		EXPECT_FALSE(link.WasSent("process.run DemoRun"));
		EXPECT_FALSE(link.WasSent("sim.on"));
	}
}

TEST(RedSquirrelApaceRun, ASecondRunWhileRunningIsRefusedBeforeAnythingIsSent)
{
	RunFixture link;
	ASSERT_TRUE(RunApaceProcess(link.client, "DemoRun").started);
	const ApaceRunReport again = RunApaceProcess(link.client, "DemoRun");
	EXPECT_FALSE(again.started);
	EXPECT_EQ(again.failure, "DemoRun is already running");
}

TEST(RedSquirrelApaceRun, ApaceIsStartedWhenItDoesNotAnswerAndTheChainStopsWhenItCannotBe)
{
	RunFixture cannot;
	cannot.down = true;
	const ApaceRunReport stopped = RunApaceProcess(cannot.client, "DemoRun");
	EXPECT_FALSE(stopped.started);
	EXPECT_EQ(FailedStep(stopped), 0u);

	RunFixture link;
	link.down = true;
	ApaceRunHooks hooks;
	hooks.launch = [&link](std::string&) { link.down = false; return true; };
	const ApaceRunReport report = RunApaceProcess(link.client, "DemoRun", hooks);
	EXPECT_TRUE(report.started) << report.failure;
	EXPECT_EQ(report.steps[0].detail, "started");
}

TEST(RedSquirrelApaceRun, AnUnclearNameAsksWhichProcess)
{
	RunFixture link;
	const ApaceRunReport report = RunApaceProcess(link.client, "demo");
	EXPECT_FALSE(report.started);
	EXPECT_EQ(FailedStep(report), 1u);
	EXPECT_EQ(report.choices.size(), 2u);
}

TEST(RedSquirrelApaceRun, TheRegisteredActionNeedsAPersonAndAnswersWithTheSteps)
{
	RunFixture link;
	const Command command = MakeApaceRunCommand(link.client, {});
	EXPECT_EQ(command.name, "apace.run");
	EXPECT_EQ(command.tier, CommandTier::Approve);
	const CommandResult result = command.run(Json{ { "process", "DemoFail" } });
	EXPECT_TRUE(result.error.empty()) << result.error;
	EXPECT_EQ(result.data["steps"].size(), 5u);
	EXPECT_TRUE(result.data["started"].get<bool>());
	const CommandResult unclear = command.run(Json{ { "process", "demo" } });
	EXPECT_NE(unclear.error.find("DemoRun, DemoFail"), std::string::npos) << unclear.error;
}
