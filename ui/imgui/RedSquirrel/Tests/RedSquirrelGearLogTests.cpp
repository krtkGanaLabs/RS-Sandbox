#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelGearLog.h"

using namespace redsquirrel;

namespace
{
	std::filesystem::path FreshFolder(const char* name)
	{
		const auto folder = std::filesystem::temp_directory_path() / "RedSquirrelTests" / name;
		std::filesystem::remove_all(folder);
		return folder;
	}

	std::vector<std::string> ReadLines(const std::filesystem::path& path)
	{
		std::vector<std::string> lines;
		std::ifstream file(path);
		for (std::string line; std::getline(file, line);)
			lines.push_back(line);
		return lines;
	}

	// Every test starts with an empty history and no open file.
	class RedSquirrelGearLogTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			RedSquirrelGearLog::Shutdown();
			RedSquirrelGearLog::ClearHistory();
			RedSquirrelGearLog::SetMinimumLevel(LogLevel::Debug);
		}
		void TearDown() override { RedSquirrelGearLog::Shutdown(); }
	};
}

TEST_F(RedSquirrelGearLogTest, KeepsMessagesFromBeforeInitAndWritesThemToTheFile)
{
	REDSQUIRREL_LOG_INFO("before init ", 1);
	const auto folder = FreshFolder("early");
	RedSquirrelGearLog::Init({ folder, "app.log" });
	RedSquirrelGearLog::Shutdown();

	const auto lines = ReadLines(folder / "app.log");
	ASSERT_EQ(lines.size(), 1u);
	EXPECT_NE(lines[0].find("[INFO] TestBody(): before init 1"), std::string::npos);
}

TEST_F(RedSquirrelGearLogTest, FileLinesCarryTheRealLevel)
{
	const auto folder = FreshFolder("levels");
	RedSquirrelGearLog::Init({ folder, "app.log" });
	REDSQUIRREL_LOG_WARN("careful");
	REDSQUIRREL_LOG_ERROR("broken");
	RedSquirrelGearLog::Shutdown();

	const auto lines = ReadLines(folder / "app.log");
	ASSERT_EQ(lines.size(), 2u);
	EXPECT_NE(lines[0].find("[WARN]"), std::string::npos);
	EXPECT_NE(lines[1].find("[ERROR]"), std::string::npos);
}

TEST_F(RedSquirrelGearLogTest, MessagesBelowTheMinimumLevelAreDropped)
{
	RedSquirrelGearLog::SetMinimumLevel(LogLevel::Warning);
	REDSQUIRREL_LOG_INFO("ignored");
	REDSQUIRREL_LOG_WARN("kept");
	const auto history = RedSquirrelGearLog::Snapshot();
	ASSERT_EQ(history.size(), 1u);
	EXPECT_EQ(history[0].level, LogLevel::Warning);
}

TEST_F(RedSquirrelGearLogTest, ConcurrentProducersLoseNothing)
{
	const auto folder = FreshFolder("threads");
	RedSquirrelGearLog::Init({ folder, "app.log" });
	constexpr int producerCount = 4;
	constexpr int messagesPerProducer = 500;
	std::vector<std::thread> producers;
	for (int producer = 0; producer < producerCount; ++producer)
		producers.emplace_back([producer] {
			for (int index = 0; index < messagesPerProducer; ++index)
				REDSQUIRREL_LOG_DEBUG("producer ", producer, " message ", index);
		});
	for (auto& producer : producers)
		producer.join();
	RedSquirrelGearLog::Shutdown();

	EXPECT_EQ(RedSquirrelGearLog::Snapshot().size(), static_cast<size_t>(producerCount * messagesPerProducer));
	EXPECT_EQ(ReadLines(folder / "app.log").size(), static_cast<size_t>(producerCount * messagesPerProducer));
}

TEST_F(RedSquirrelGearLogTest, RotatesAndKeepsOnlyTheConfiguredBackups)
{
	const auto folder = FreshFolder("rotation");
	RedSquirrelGearLog::Init({ folder, "app.log", 2048, 2 });
	for (int index = 0; index < 400; ++index)
		REDSQUIRREL_LOG_INFO("filler line number ", index);
	RedSquirrelGearLog::Shutdown();

	EXPECT_TRUE(std::filesystem::exists(folder / "app.log.1"));
	EXPECT_TRUE(std::filesystem::exists(folder / "app.log.2"));
	EXPECT_FALSE(std::filesystem::exists(folder / "app.log.3"));
}

TEST_F(RedSquirrelGearLogTest, SnapshotReturnsTheNewestMessagesOldestFirst)
{
	for (int index = 0; index < 5; ++index)
		REDSQUIRREL_LOG_INFO("m", index);
	const auto newest = RedSquirrelGearLog::Snapshot(2);
	ASSERT_EQ(newest.size(), 2u);
	EXPECT_NE(newest[0].text.find("m3"), std::string::npos);
	EXPECT_NE(newest[1].text.find("m4"), std::string::npos);
}

TEST_F(RedSquirrelGearLogTest, SequenceChangesOnlyWhenSomethingWasLogged)
{
	const uint64_t before = RedSquirrelGearLog::Sequence();
	EXPECT_EQ(RedSquirrelGearLog::Sequence(), before);
	REDSQUIRREL_LOG_INFO("tick");
	EXPECT_NE(RedSquirrelGearLog::Sequence(), before);
}
