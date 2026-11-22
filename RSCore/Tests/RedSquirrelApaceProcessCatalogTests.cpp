#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "ApaceSimulator.h"
#include "RedSquirrelApaceLinkService.h"
#include "RedSquirrelApaceProcessCatalog.h"

using namespace redsquirrel;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace
{
	const std::vector<std::string> kNames = { "DemoRun", "DemoFail", "_Homing", "_TableCalibration", "PickAndPlace", "SuitePassA", "SuitePassB" };

	fs::path FreshCatalogFolder(const char* name)
	{
		const fs::path folder = fs::temp_directory_path() / name;
		fs::remove_all(folder);
		fs::create_directories(folder);
		return folder;
	}
}

TEST(RedSquirrelApaceProcessCatalog, TheListIsKeptPerWorkspaceAndPortAndReadBackAsKept)
{
	const fs::path file = FreshCatalogFolder("redsquirrel_apace_catalog") / "UserData" / "apace-processes.json";
	EXPECT_FALSE(ReadApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 8790)).Known()) << "no file yet";

	ApaceProcessCatalog fetched;
	fetched.names = kNames;
	fetched.fetchedAt = 1795300000.0;
	ASSERT_TRUE(WriteApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 8790), fetched));
	ApaceProcessCatalog other;
	other.names = { "Only" };
	other.fetchedAt = 1795300100.0;
	other.simulator = true;
	ASSERT_TRUE(WriteApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 18793), other));

	const ApaceProcessCatalog kept = ReadApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 8790));
	EXPECT_TRUE(kept.Known());
	EXPECT_TRUE(kept.fromCache);
	EXPECT_FALSE(kept.simulator);
	EXPECT_EQ(kept.names, kNames);
	EXPECT_DOUBLE_EQ(kept.fetchedAt, 1795300000.0);
	EXPECT_TRUE(kept.Has("_Homing"));
	EXPECT_FALSE(kept.Has("Homing")) << "names are exact: the underscore is part of the name";

	const ApaceProcessCatalog second = ReadApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 18793));
	EXPECT_TRUE(second.simulator);
	EXPECT_EQ(second.names.size(), 1u);
	EXPECT_FALSE(ReadApaceCatalog(file, ApaceCatalogKey("C:\\\\elsewhere", 8790)).Known());

	std::ofstream(file) << "not json";
	EXPECT_FALSE(ReadApaceCatalog(file, ApaceCatalogKey("C:\\\\ws", 8790)).Known()) << "a broken file is no list, not a crash";
}

TEST(RedSquirrelApaceProcessCatalog, SuggestionsHoldWhatIsTypedWithStartsFirst)
{
	EXPECT_EQ(SuggestApaceProcesses("", kNames, 3), (std::vector<std::string>{ "DemoRun", "DemoFail", "_Homing" }));
	EXPECT_EQ(SuggestApaceProcesses("hom", kNames), (std::vector<std::string>{ "_Homing" })) << "the underscore and the case are ignored for matching";
	EXPECT_EQ(SuggestApaceProcesses("suite", kNames), (std::vector<std::string>{ "SuitePassA", "SuitePassB" }));
	EXPECT_EQ(SuggestApaceProcesses("a", kNames, 2).size(), 2u);
	EXPECT_EQ(SuggestApaceProcesses("pass", kNames), (std::vector<std::string>{ "SuitePassA", "SuitePassB" }));
	EXPECT_EQ(SuggestApaceProcesses("p", kNames).front(), "PickAndPlace") << "names that start with it come first";
	EXPECT_TRUE(SuggestApaceProcesses("zzz", kNames).empty());
}

TEST(RedSquirrelApaceProcessCatalog, DidYouMeanGivesTheClosestNamesAtMostThree)
{
	EXPECT_EQ(ClosestApaceProcesses("TableCalibratoin", kNames), (std::vector<std::string>{ "_TableCalibration" }));
	EXPECT_EQ(ClosestApaceProcesses("homing", kNames).front(), "_Homing");
	EXPECT_EQ(ClosestApaceProcesses("DemoRum", kNames).front(), "DemoRun");
	EXPECT_LE(ClosestApaceProcesses("Suite", kNames).size(), 3u);
	EXPECT_EQ(ClosestApaceProcesses("SuitePasA", kNames).size(), 2u);
	EXPECT_TRUE(ClosestApaceProcesses("CompletelyDifferentName", kNames).empty());
	EXPECT_TRUE(ClosestApaceProcesses("", kNames).empty());
}

TEST(RedSquirrelApaceProcessCatalog, TheServiceFetchesAtConnectKeepsTheListAndOffersItWithoutAConnection)
{
	const fs::path file = FreshCatalogFolder("redsquirrel_apace_catalog_service") / "apace-processes.json";
	ApaceSimulator simulator{ 1s };
	std::atomic<bool> down{ false };
	std::atomic<int> lists{ 0 };
	const auto transport = [&]
	{
		return std::make_unique<ScriptedApaceTransport>([&](const std::string& line)
		{
			ApaceReply reply;
			reply.arrived = !down;
			if (down)
				reply.error = "not connected: nothing listens";
			else
				reply.text = simulator.Answer(line);
			if (line == "process.list")
				++lists;
			return reply;
		});
	};
	ApaceLinkService::Options options;
	options.pollEvery = 10ms;
	options.lookTimeout = 100ms;
	options.catalogFile = file;
	options.port = 18793;
	const auto eventually = [](ApaceLinkService& service, const std::function<bool()>& condition)
	{
		for (int attempt = 0; attempt < 400; ++attempt)
		{
			if (condition())
				return true;
			service.Show();
			std::this_thread::sleep_for(5ms);
		}
		return false;
	};
	{
		TaskHub hub;
		ApaceRunner runner;
		ApaceLinkService service(hub, runner, transport(), ApaceLinkClient::Timing{ 1000ms, 2, 0ms });
		service.Configure(options);
		EXPECT_FALSE(service.Catalog()->Known());
		ASSERT_TRUE(eventually(service, [&service] { return service.Catalog()->Known(); }));
		EXPECT_EQ(service.Catalog()->names.size(), 9u);
		EXPECT_TRUE(service.Catalog()->simulator);
		EXPECT_FALSE(service.Catalog()->fromCache);
		const double firstFetch = service.Catalog()->fetchedAt;
		std::this_thread::sleep_for(20ms);
		service.RequestRefresh();
		EXPECT_TRUE(eventually(service, [&] { return service.Catalog()->fetchedAt > firstFetch; })) << "Refresh fetches again";
		down = true;
		EXPECT_TRUE(eventually(service, [&service] { return service.Catalog()->fromCache; })) << "connection gone: the same names, marked as kept";
		EXPECT_EQ(service.Catalog()->names.size(), 9u);
		service.Shutdown();
		service.WaitUntilIdle(3s);
	}
	{
		// A new start with APACE not running: the kept list of this workspace and port is offered.
		TaskHub hub;
		ApaceRunner runner;
		ApaceLinkService service(hub, runner, transport(), ApaceLinkClient::Timing{ 1000ms, 2, 0ms });
		service.Configure(options);
		ASSERT_TRUE(eventually(service, [&service] { return service.Catalog()->Known(); }));
		EXPECT_TRUE(service.Catalog()->fromCache);
		EXPECT_TRUE(service.Catalog()->Has("_TableCalibration"));
		service.Shutdown();
		service.WaitUntilIdle(3s);
	}
}
