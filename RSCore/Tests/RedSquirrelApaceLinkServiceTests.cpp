#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <regex>
#include <thread>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceLinkService.h"

using namespace redsquirrel;
using namespace std::chrono_literals;

namespace
{
	struct ServiceFixture
	{
		ApaceSimulator simulator{ 1s };
		std::atomic<bool> down{ false };
		std::atomic<int> exchanges{ 0 };
		std::atomic<int> inExchange{ 0 };
		std::atomic<int> mostAtOnce{ 0 };
		TaskHub hub;
		ApaceRunner runner;
		ApaceLinkService service{ hub, runner, std::make_unique<ScriptedApaceTransport>([this](const std::string& line)
		{
			const int now = ++inExchange;
			mostAtOnce = std::max(mostAtOnce.load(), now);
			++exchanges;
			ApaceReply reply;
			reply.arrived = !down;
			if (down)
				reply.error = "not connected: nothing listens";
			else
				reply.text = simulator.Answer(line);
			--inExchange;
			return reply;
		}), ApaceLinkClient::Timing{ 1000ms, 3, 0ms } };

		ServiceFixture()
		{
			ApaceLinkService::Options options;
			options.pollEvery = 10ms;
			options.lookTimeout = 150ms;
			options.readyTimeout = 300ms;
			service.Configure(options);
		}

		template <typename Condition> bool Eventually(Condition condition)
		{
			for (int attempt = 0; attempt < 400; ++attempt)
			{
				if (condition())
					return true;
				service.Show();
				std::this_thread::sleep_for(5ms);
			}
			return false;
		}
	};
}

TEST(RedSquirrelApaceLinkService, ShowingKeepsTheSnapshotFreshAndTheTaskEndsWhenNobodyLooks)
{
	ServiceFixture link;
	EXPECT_FALSE(link.service.Busy());
	link.service.Watch("DemoRun");
	EXPECT_TRUE(link.Eventually([&link] { return link.service.Snapshot()->reachable && link.service.Snapshot()->watched.nodes.size() == 5; }));
	EXPECT_TRUE(link.service.WaitUntilIdle(3s)) << "no Show any more: the one task ends";
	const int after = link.exchanges;
	std::this_thread::sleep_for(60ms);
	EXPECT_EQ(link.exchanges, after) << "nothing polls while nobody looks";
}

TEST(RedSquirrelApaceLinkService, TheChainAndCommandsGoThroughTheOneTaskInOrder)
{
	ServiceFixture link;
	std::atomic<int> changes{ 0 };
	link.service.SetOnChanged([&changes] { ++changes; });
	link.service.RequestRun("DemoRun");
	link.service.RequestCommand("process.pause DemoRun");
	EXPECT_TRUE(link.Eventually([&link] { return link.service.Snapshot()->log.size() >= 2; }));
	EXPECT_TRUE(link.service.RunReport()->started) << link.service.RunReport()->failure;
	const std::vector<ApaceCommandRecord> log = link.service.Snapshot()->log;
	EXPECT_EQ(log[0].sent, "process.run DemoRun");
	EXPECT_EQ(log[1].sent, "process.pause DemoRun");
	EXPECT_EQ(link.mostAtOnce, 1) << "only one job ever holds the connection";
	EXPECT_GT(changes, 0);
	EXPECT_EQ(link.hub.Snapshot().active.size() + link.hub.Snapshot().history.size(), 1u) << "one entry in the Activity drawer, not one per poll";
}

TEST(RedSquirrelApaceLinkService, AStartThatCannotHappenSaysWhyAndTheChainStopsAtItsFirstStep)
{
	ServiceFixture link;
	link.down = true;
	link.service.RequestRun("DemoRun");   // no program is set, so APACE cannot be started
	EXPECT_TRUE(link.Eventually([&link] { return !link.service.RunReport()->failure.empty(); }));
	const std::shared_ptr<const ApaceRunReport> report = link.service.RunReport();
	EXPECT_FALSE(report->started);
	EXPECT_EQ(report->steps[0].state, ApaceRunStep::State::Failed);
	EXPECT_EQ(report->steps[1].state, ApaceRunStep::State::Pending);
	EXPECT_FALSE(link.service.LastStartProblem().empty());
	EXPECT_FALSE(link.service.Snapshot()->reachable);
}

// The offline build holds no socket code: the system's socket headers are included in one file of the link library,
// and whatever else in RSCore or the app includes one of the link's headers does so only inside REDSQUIRREL_WITH_APACE_LINK.
// Closing APACE: the simulator's exit is the program ending, so the transport goes down with it.
namespace
{
	bool ClosePhaseBecomes(ServiceFixture& fixture, ApaceCloseState::Phase phase)
	{
		return fixture.Eventually([&]
		{
			if (fixture.simulator.ExitRequested())
				fixture.down = true;
			return (fixture.service.CloseState()->phase == phase);
		});
	}
}

TEST(RedSquirrelApaceLinkService, CloseWithNothingUnsavedClosesAtOnce)
{
	ServiceFixture fixture;
	fixture.service.RequestClose(false);
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
	EXPECT_TRUE(fixture.simulator.ExitRequested());
}

TEST(RedSquirrelApaceLinkService, CloseWithUnsavedChangesWaitsForThePersonsChoice)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set dirty 1");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Dirty));
	EXPECT_EQ(fixture.service.CloseState()->modules, std::vector<std::string>({ "ProcessManager" }));
	EXPECT_FALSE(fixture.simulator.ExitRequested());   // nothing is closed before the choice
	fixture.service.AnswerClose(false);
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
}

namespace
{
	// Where a request stands among those the simulator received; -1 when it was never sent.
	int RequestAt(const ServiceFixture& fixture, const std::string& line)
	{
		const std::vector<std::string> requests = fixture.simulator.Look().requests;
		const auto found = std::find(requests.begin(), requests.end(), line);
		return (found == requests.end() ? -1 : static_cast<int>(found - requests.begin()));
	}
}

TEST(RedSquirrelApaceLinkService, SimulationTheLinkSwitchedOnIsSwitchedOffAndThenApaceIsClosedWithoutAQuestion)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set simulation 0");
	fixture.service.RequestRun("DemoRun");
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.RunReport()->started; }));
	EXPECT_TRUE(fixture.simulator.Look().switches.simulation);
	fixture.simulator.Advance(10s);   // the process is over
	fixture.service.RequestClose(false);
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
	EXPECT_FALSE(fixture.simulator.Look().switches.simulation);
	// sim.off, then what is unsaved, then the close: in that order, and never APACE's plain quit.
	EXPECT_GE(RequestAt(fixture, "sim.off"), 0);
	EXPECT_LT(RequestAt(fixture, "sim.off"), RequestAt(fixture, "app.close discard"));
	EXPECT_EQ(RequestAt(fixture, "quit"), -1);
}

TEST(RedSquirrelApaceLinkService, SimulationThatWasOnBeforeIsNeverSwitchedOff)
{
	ServiceFixture fixture;
	fixture.service.RequestRun("DemoRun");
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.RunReport()->started; }));
	fixture.simulator.Advance(10s);
	fixture.service.RequestClose(false);
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
	EXPECT_EQ(RequestAt(fixture, "sim.off"), -1);
	EXPECT_GE(RequestAt(fixture, "app.close discard"), 0);
	EXPECT_EQ(RequestAt(fixture, "quit"), -1);
}

TEST(RedSquirrelApaceLinkService, SimulationIsSwitchedOffAlsoWhenMoreIsUnsavedAndSaveClosesWithSimulationOff)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set simulation 0");
	fixture.simulator.Answer("simulator.set dirty 1");
	fixture.service.RequestRun("DemoRun");
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.RunReport()->started; }));
	fixture.simulator.Advance(10s);
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Dirty));
	EXPECT_FALSE(fixture.simulator.Look().switches.simulation);   // switched back although ProcessManager is unsaved too
	EXPECT_EQ(fixture.service.CloseState()->modules, std::vector<std::string>({ "ProcessManager" }));   // McPar is clean again
	fixture.service.AnswerClose(true);
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
	EXPECT_GE(RequestAt(fixture, "app.close save"), 0);
}

TEST(RedSquirrelApaceLinkService, AnAxisStillMovingStopsTheCloseBeforeAnythingElseIsAsked)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set simulation 0");
	fixture.service.RequestRun("DemoRun");
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.RunReport()->started; }));
	fixture.simulator.Advance(10s);
	fixture.simulator.Answer("simulator.set moving 1");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Failed));
	EXPECT_NE(fixture.service.CloseState()->message.find("an axis is still moving (AxisY)"), std::string::npos);
	EXPECT_EQ(RequestAt(fixture, "app.close discard"), -1);
	EXPECT_FALSE(fixture.simulator.ExitRequested());
	EXPECT_TRUE(fixture.simulator.Look().switches.simulation);
}

TEST(RedSquirrelApaceLinkService, ACloseApaceRefusesIsShownWithItsReasonInWords)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set dirty 1");
	// A save that fails: APACE stays open and says which module.
	fixture.simulator.Answer("simulator.set savefails 1");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Dirty));
	fixture.service.AnswerClose(true);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Failed));
	EXPECT_NE(fixture.service.CloseState()->message.find("APACE could not save ProcessManager, so it stays open"), std::string::npos);
	EXPECT_FALSE(fixture.simulator.ExitRequested());
	// Nobody logged in.
	fixture.simulator.Answer("simulator.set savefails 0");
	fixture.simulator.Answer("simulator.set login 0");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Dirty));
	fixture.service.AnswerClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Failed));
	EXPECT_NE(fixture.service.CloseState()->message.find("log in to APACE"), std::string::npos);
}

TEST(RedSquirrelApaceLinkService, AnOlderApaceThatRefusesTheCloseWithSimulationOffIsWaitedForWithoutAnError)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set closegate 1");
	fixture.simulator.Answer("simulator.set simulation 0");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::AnswerInApace));
	EXPECT_EQ(fixture.service.CloseState()->message, "APACE is asking about unsaved changes: answer it in APACE");
	EXPECT_EQ(RequestAt(fixture, "quit"), -1);
	fixture.down = true;   // the person closed APACE there
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Closed));
}

TEST(RedSquirrelApaceLinkService, CloseWhileAProcessRunsSaysToStopTheRunFirst)
{
	ServiceFixture fixture;
	fixture.service.RequestRun("DemoRun");
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.RunReport()->started; }));
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::Failed));
	EXPECT_EQ(fixture.service.CloseState()->message, "DemoRun is running: stop the run first");
	EXPECT_FALSE(fixture.simulator.ExitRequested());
}

TEST(RedSquirrelApaceLinkService, WhatWasUnsavedBeforeTheLinksFirstCommandIsKeptForTheNotice)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set dirty 1");   // a fresh workspace, or an edit in APACE
	ASSERT_TRUE(fixture.Eventually([&] { return (!fixture.service.UnsavedAtStart().empty()); }));
	EXPECT_EQ(fixture.service.UnsavedAtStart(), std::vector<std::string>({ "ProcessManager" }));
	const std::vector<std::string> requests = fixture.simulator.Look().requests;
	EXPECT_EQ(std::find(requests.begin(), requests.end(), "sim.on"), requests.end());   // asked before any command of the link
	fixture.simulator.Answer("simulator.set dirty 0");   // saved in APACE
	fixture.service.RequestRefresh();
	EXPECT_TRUE(fixture.Eventually([&] { return fixture.service.UnsavedAtStart().empty(); }));
}

TEST(RedSquirrelApaceLinkService, ApacesLogIsReadWithItsBracketedTime)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("process.run DemoRun");
	fixture.simulator.Advance(10s);
	ASSERT_TRUE(fixture.Eventually([&] { fixture.service.ShowPage(); return (fixture.service.Snapshot()->apaceLog.size() >= 5); }));
	EXPECT_EQ(ApaceLogClock(fixture.service.Snapshot()->apaceLog.front().time).size(), 8u);   // "22:14:58" of the bracketed time
}

TEST(RedSquirrelApaceLinkService, AnApaceWithoutTheCloseMessagesIsLeftToThePersonAndNeverAskedToQuit)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set pageverbs 0");
	fixture.simulator.Answer("simulator.set dirty 1");
	fixture.service.RequestClose(false);
	ASSERT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::AnswerInApace));
	EXPECT_NE(fixture.service.CloseState()->message.find("close it in APACE"), std::string::npos);
	EXPECT_EQ(RequestAt(fixture, "quit"), -1);   // its own close could open the Unsaved Changes dialog
	fixture.service.CancelClose();
	EXPECT_TRUE(ClosePhaseBecomes(fixture, ApaceCloseState::Phase::None));
	EXPECT_FALSE(fixture.simulator.ExitRequested());
}

TEST(RedSquirrelApaceLinkService, ThePagesPartsAreReadOnlyWhileThePageShows)
{
	ServiceFixture fixture;
	ASSERT_TRUE(fixture.Eventually([&] { return fixture.service.Snapshot()->reachable; }));
	EXPECT_FALSE(fixture.service.Snapshot()->info.known);
	fixture.service.CheckProcesses({ "DemoRun", "PickAndPlace" });
	ASSERT_TRUE(fixture.Eventually([&]
	{
		fixture.service.ShowPage();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = fixture.service.Snapshot();
		return (snapshot->info.known && snapshot->axes.size() == 3 && snapshot->checks.size() == 2);
	}));
	const std::shared_ptr<const ApaceLinkSnapshot> snapshot = fixture.service.Snapshot();
	EXPECT_EQ(snapshot->info.machine, "Idle");
	EXPECT_EQ(snapshot->axes[2].homed, "no");
	EXPECT_TRUE(snapshot->checks.at("DemoRun").empty());
	EXPECT_EQ(snapshot->processes.front().group, "Definition");   // from process.groups
	ASSERT_EQ(snapshot->checks.at("PickAndPlace").size(), 4u);
	EXPECT_EQ(snapshot->checks.at("PickAndPlace")[1].kind, "dead end");
	EXPECT_EQ(snapshot->checks.at("PickAndPlace")[2].kind, "cycle");
	EXPECT_EQ(snapshot->checks.at("PickAndPlace")[3].kind, "other");
	EXPECT_EQ(snapshot->checks.at("PickAndPlace")[3].node, "node WaitGripper: the timeout is 0");
}

TEST(RedSquirrelApaceLinkService, AnOlderApaceHidesThePagesPartsInsteadOfFailing)
{
	ServiceFixture fixture;
	fixture.simulator.Answer("simulator.set pageverbs 0");
	fixture.service.CheckProcesses({ "DemoRun" });
	ASSERT_TRUE(fixture.Eventually([&]
	{
		fixture.service.ShowPage();
		const std::shared_ptr<const ApaceLinkSnapshot> snapshot = fixture.service.Snapshot();
		return (snapshot->reachable && !snapshot->infoSupported && !snapshot->logSupported && !snapshot->checkSupported);
	}));
	// The older messages still answer: the axes from axes.list, and graph.problems instead of process.check.
	ASSERT_TRUE(fixture.Eventually([&]
	{
		fixture.service.ShowPage();
		return (fixture.service.Snapshot()->axes.size() == 3 && fixture.service.Snapshot()->graphLinesKnown);
	}));
	EXPECT_EQ(fixture.service.Snapshot()->axes[0].type, "Linear");
	EXPECT_EQ(fixture.service.Snapshot()->graphLines.size(), 3u);
	EXPECT_TRUE(fixture.service.Snapshot()->processes.front().group.empty());   // no process.groups: one list
}

TEST(RedSquirrelApaceLink, SocketCodeStaysInsideTheLinkLibraryAndBehindTheBuildOption)
{
	namespace fs = std::filesystem;
	const fs::path tree = REDSQUIRREL_SOURCE_TREE;
	const std::regex socketHeader(R"(#\s*include\s*<(winsock2?\.h|ws2tcpip\.h|sys/socket\.h|netinet/in\.h|arpa/inet\.h)>)");
	const std::regex linkHeader(R"re(#\s*include\s*"(RedSquirrelApace(Socket|Transport|Replies|LinkClient|LinkService|Run)\.h|ApaceSimulator\.h)")re");
	int filesRead = 0;
	for (const fs::path& top : { tree / "RSCore", tree / "ui" / "imgui" })
	{
		for (fs::recursive_directory_iterator file(top, fs::directory_options::skip_permission_denied), end; file != end; ++file)
		{
			const std::string name = file->path().generic_string();
			if (name.find("/out/") != std::string::npos || name.find("/build") != std::string::npos || name.find("/imgui/imgui/") != std::string::npos)
			{
				if (file->is_directory())
					file.disable_recursion_pending();
				continue;
			}
			const std::string extension = file->path().extension().string();
			if (!file->is_regular_file() || (extension != ".h" && extension != ".cpp"))
				continue;
			std::ifstream stream(file->path());
			const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
			++filesRead;
			const bool insideLink = name.find("/RSCore/Apace/") != std::string::npos;
			const bool isTest = name.find("/Tests/") != std::string::npos;
			if (std::regex_search(text, socketHeader))
				EXPECT_EQ(file->path().filename().string(), "RedSquirrelApaceSocket.cpp") << name;
			if (!insideLink && !isTest && std::regex_search(text, linkHeader))
				EXPECT_NE(text.find("REDSQUIRREL_WITH_APACE_LINK"), std::string::npos) << name << " uses the link outside the build option";
		}
	}
	EXPECT_GT(filesRead, 100);
}
