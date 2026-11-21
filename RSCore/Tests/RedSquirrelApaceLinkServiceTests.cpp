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
