#include <gtest/gtest.h>

#include <filesystem>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelAppSettings.h"
#include "RedSquirrelMigrations.h"

using namespace redsquirrel;

namespace
{
	class StorageTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			CoreSettings settings;
			settings.storage.databaseFile = folder / "data" / "redsquirrel.db";
			RSCore::Instance().Start(settings);
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		std::filesystem::path folder;
	};
}

TEST_F(StorageTest, MigrationsRunOnceAndCreateTheSchema)
{
	EXPECT_TRUE(std::filesystem::exists(folder / "data" / "redsquirrel.db"));
	Database database(folder / "data" / "redsquirrel.db");
	EXPECT_TRUE(ApplyMigrations(database.ForThisThread()).empty());
	Statement count = database.ForThisThread().Prepare("SELECT COUNT(*) FROM schema_migrations");
	ASSERT_TRUE(count.Step());
	EXPECT_EQ(count.Int(0), static_cast<std::int64_t>(AllMigrations().size()));
}

TEST_F(StorageTest, AFailedChangeIsRolledBack)
{
	Database database(folder / "data" / "redsquirrel.db");
	Connection& connection = database.ForThisThread();
	EXPECT_THROW({
		Transaction transaction(connection);
		connection.Execute("INSERT INTO working_set(conversation_id, rel_path, source, updated_at) VALUES ('c', 'a', 'read', 't')");
		connection.Execute("INSERT INTO no_such_table VALUES (1)");
		transaction.Commit();
	}, DatabaseError);
	Statement count = connection.Prepare("SELECT COUNT(*) FROM working_set");
	ASSERT_TRUE(count.Step());
	EXPECT_EQ(count.Int(0), 0);
}

TEST_F(StorageTest, RepositoriesKeepTheirPathAndOneIdPerSpelling)
{
	RepositoryStore& repositories = RSCore::Instance().Repositories();
	const RepositoryRecord first = repositories.Upsert("APACE", "D:\\Code\\APACE");
	const RepositoryRecord again = repositories.Upsert("Apace", "d:/code/apace/");
	EXPECT_EQ(first.id, again.id);
	EXPECT_EQ(again.rootPath, "D:\\Code\\APACE");   // the first spelling stays, it opens the folder
	EXPECT_EQ(again.name, "Apace");
	EXPECT_TRUE(again.lastIndexedAt.empty());
	repositories.MarkIndexed(first.id);
	EXPECT_FALSE(repositories.Get(first.id)->lastIndexedAt.empty());
	ASSERT_EQ(repositories.List().size(), 1u);
	repositories.Remove(first.id);
	EXPECT_FALSE(repositories.Get(first.id).has_value());
}

TEST_F(StorageTest, WorkingSetKeepsEditsAndRemovals)
{
	WorkingSetStore& files = RSCore::Instance().WorkingSet();
	files.Add("c1", { "a.cpp", "b.cpp", "a.cpp" }, FileUse::Read);
	files.Add("c1", { "b.cpp" }, FileUse::Edited);
	files.Add("c1", { "b.cpp" }, FileUse::Read);   // a later read keeps "edited"
	files.Add("c2", { "other.cpp" }, FileUse::Read);
	auto entries = files.List("c1");
	ASSERT_EQ(entries.size(), 2u);
	for (const WorkingSetEntry& entry : entries)
		EXPECT_EQ(entry.use, entry.relPath == "b.cpp" ? FileUse::Edited : FileUse::Read);
	files.Exclude("c1", "a.cpp");
	files.Add("c1", { "a.cpp" }, FileUse::Read);   // removed by the person: stays out
	entries = files.List("c1");
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].relPath, "b.cpp");
}

TEST_F(StorageTest, EachThreadGetsItsOwnConnection)
{
	RepositoryStore& repositories = RSCore::Instance().Repositories();
	std::thread writer([&] { repositories.Upsert("One", "C:/one"); });
	writer.join();
	EXPECT_EQ(repositories.List().size(), 1u);
}

TEST_F(StorageTest, ConfigValuesAreKeptByKey)
{
	AppConfigStore& config = RSCore::Instance().AppConfig();
	EXPECT_FALSE(config.Get("providers").has_value());
	config.Set("providers", "[1]");
	config.Set("providers", "[2]");
	EXPECT_EQ(config.Get("providers"), "[2]");
	config.Remove("providers");
	EXPECT_FALSE(config.Get("providers").has_value());
}

TEST_F(StorageTest, PerformanceSettingsShapeTheIndexSettings)
{
	AppConfigStore& config = RSCore::Instance().AppConfig();
	IndexSettings index;
	ApplyPerformanceSettings(config, index, 12);
	EXPECT_EQ(index.parseThreads, 6);   // auto: half the cores
	EXPECT_TRUE(index.watch);

	IndexSettings small;
	ApplyPerformanceSettings(config, small, 1);
	EXPECT_EQ(small.parseThreads, 1);   // never zero

	EXPECT_TRUE(WriteSetting(config, "index_threads", "3").empty());
	EXPECT_TRUE(WriteSetting(config, "atlas_refresh", "every").empty());
	EXPECT_TRUE(WriteSetting(config, "atlas_refresh_minutes", "5").empty());
	IndexSettings chosen;
	ApplyPerformanceSettings(config, chosen, 12);
	EXPECT_EQ(chosen.parseThreads, 3);
	EXPECT_DOUBLE_EQ(chosen.watchIntervalSeconds, 300.0);

	IndexSettings fromHost;
	fromHost.parseThreads = 2;   // the host's choice wins
	EXPECT_TRUE(WriteSetting(config, "atlas_refresh", "manual").empty());
	ApplyPerformanceSettings(config, fromHost, 12);
	EXPECT_EQ(fromHost.parseThreads, 2);
	EXPECT_FALSE(fromHost.watch);
	EXPECT_FALSE(WriteSetting(config, "index_threads", "9").empty());
}
