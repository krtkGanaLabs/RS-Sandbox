#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	class OverviewTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo" / "motion" / "axis");
			std::filesystem::create_directories(folder / "repo" / "app");
			Write("motion/axis/Axis.h", "class Axis { public: virtual void Home(); };\nclass LinearAxis : public Axis { public: void Home() override; };\n");
			Write("motion/axis/Axis.cpp", "#include \"Axis.h\"\nvoid Axis::Home() {}\nvoid LinearAxis::Home() { Axis::Home(); }\n");
			Write("app/main.cpp", "#include \"motion/axis/Axis.h\"\nint main() { LinearAxis axis; axis.Home(); return 0; }\n");
			Write("README.md", "# Demo\n\nBuild it with `cmake -B build` and run it.\n\n```\nctest --test-dir build\n```\n");
			Write("CMakeLists.txt", "cmake_minimum_required(VERSION 3.20)\nproject(Demo CXX)\nadd_executable(demo app/main.cpp)\n");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			settings.index.watchIntervalSeconds = 0.2;
			settings.index.watchSettleSeconds = 0.2;
			RSCore::Instance().Start(settings);
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		IndexState WaitForIndex(int minimumRuns = 0)
		{
			IndexService& indexing = RSCore::Instance().Indexing();
			for (int attempt = 0; attempt < 200; ++attempt)
			{
				const IndexState state = indexing.State(repository.id);
				if (!state.running && state.lastRun && state.fileChanges >= minimumRuns)
					return state;
				std::this_thread::sleep_for(std::chrono::milliseconds(25));
			}
			return indexing.State(repository.id);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
	};
}

TEST_F(OverviewTest, BackgroundIndexBuildsTheAtlasAndTheProfile)
{
	IndexService& indexing = RSCore::Instance().Indexing();
	ASSERT_TRUE(indexing.Start(repository.id));
	const IndexState state = WaitForIndex();
	ASSERT_TRUE(state.lastRun.has_value());
	EXPECT_EQ(state.lastRun->status, IndexStatus::Completed);
	EXPECT_FALSE(RSCore::Instance().Repositories().Get(repository.id)->lastIndexedAt.empty());

	const std::shared_ptr<const Atlas> atlas = indexing.AtlasOf(repository.id);
	ASSERT_EQ(atlas->modules.size(), 3u);   // ".", "app" and "motion/axis"
	EXPECT_EQ(atlas->modules[1].name, "app");
	EXPECT_EQ(atlas->modules[1].includes.at("motion/axis"), 1);
	ASSERT_EQ(atlas->entryPoints.size(), 1u);
	EXPECT_EQ(atlas->entryPoints[0].relPath, "app/main.cpp");
	ASSERT_EQ(atlas->hierarchies.size(), 1u);
	EXPECT_EQ(atlas->hierarchies[0].name, "Axis");

	std::string profile;
	for (const ProfileSection& section : RSCore::Instance().Profiles().Load(repository.id))
		profile += section.content + "\n";
	EXPECT_NE(profile.find("- project: Demo"), std::string::npos);
	EXPECT_NE(profile.find("cmake -B build    # README.md"), std::string::npos);
	EXPECT_NE(profile.find("ctest --test-dir build    # README.md"), std::string::npos);
	EXPECT_NE(profile.find("- LinearAxis  // motion/axis/Axis.h:2"), std::string::npos);
	Database check(folder / "redsquirrel.db");
	EXPECT_EQ(RSCore::Instance().Profiles().Save(repository.id, BuildProfile(check.ForThisThread(), repository.id, folder / "repo")), 0);   // nothing moved
}

// Several build files of the same kind (llama.cpp has dozens of CMakeLists.txt): the profile still finishes, the
// shallowest file first. Sorting them once spun forever and kept the index run, and the app, from ending.
TEST_F(OverviewTest, AProfileWithManyBuildFilesFinishes)
{
	for (const char* relPath : { "motion/CMakeLists.txt", "motion/axis/CMakeLists.txt", "app/CMakeLists.txt" })
		Write(relPath, "add_library(part STATIC x.cpp)\n");
	Database check(folder / "redsquirrel.db");
	const auto started = std::chrono::steady_clock::now();
	const std::vector<ProfileSection> sections = BuildProfile(check.ForThisThread(), repository.id, folder / "repo");
	EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(), 5.0);
	std::string profile;
	for (const ProfileSection& section : sections)
		profile += section.content + "\n";
	EXPECT_NE(profile.find("- project: Demo"), std::string::npos);   // the top CMakeLists.txt wins
}

TEST_F(OverviewTest, TheWatcherReindexesChangedFilesByItself)
{
	IndexService& indexing = RSCore::Instance().Indexing();
	indexing.Start(repository.id);
	WaitForIndex();
	indexing.Watch(repository.id);
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	Write("app/extra.cpp", "void Extra() {}\n");
	const IndexState state = WaitForIndex(1);
	EXPECT_EQ(state.fileChanges, 1);
	EXPECT_EQ(RSCore::Instance().Symbols().ByName(repository.id, "Extra").size(), 1u);
}
