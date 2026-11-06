#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "Logger.h"

namespace
{
	std::filesystem::path FreshFolder(const char* name)
	{
		const auto folder = std::filesystem::temp_directory_path() / "redsquirrel_tests" / name;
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
	class LoggerTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			Logger::Shutdown();
			Logger::ClearHistory();
			Logger::SetMinimumLevel(LogLevel::Debug);
		}
		void TearDown() override { Logger::Shutdown(); }
	};
}

TEST_F(LoggerTest, KeepsMessagesFromBeforeInitAndWritesThemToTheFile)
{
	LOG_INFO("before init ", 1);
	const auto folder = FreshFolder("early");
	Logger::Init({ folder, "app.log" });
	Logger::Shutdown();

	const auto lines = ReadLines(folder / "app.log");
	ASSERT_EQ(lines.size(), 1u);
	EXPECT_NE(lines[0].find("[INFO] TestBody(): before init 1"), std::string::npos);
}

TEST_F(LoggerTest, FileLinesCarryTheRealLevel)
{
	const auto folder = FreshFolder("levels");
	Logger::Init({ folder, "app.log" });
	LOG_WARN("careful");
	LOG_ERROR("broken");
	Logger::Shutdown();

	const auto lines = ReadLines(folder / "app.log");
	ASSERT_EQ(lines.size(), 2u);
	EXPECT_NE(lines[0].find("[WARN]"), std::string::npos);
	EXPECT_NE(lines[1].find("[ERROR]"), std::string::npos);
}

TEST_F(LoggerTest, MessagesBelowTheMinimumLevelAreDropped)
{
	Logger::SetMinimumLevel(LogLevel::Warning);
	LOG_INFO("ignored");
	LOG_WARN("kept");
	const auto history = Logger::Snapshot();
	ASSERT_EQ(history.size(), 1u);
	EXPECT_EQ(history[0].level, LogLevel::Warning);
}

TEST_F(LoggerTest, ConcurrentProducersLoseNothing)
{
	const auto folder = FreshFolder("threads");
	Logger::Init({ folder, "app.log" });
	constexpr int producerCount = 4;
	constexpr int messagesPerProducer = 500;
	std::vector<std::thread> producers;
	for (int producer = 0; producer < producerCount; ++producer)
		producers.emplace_back([producer] {
			for (int index = 0; index < messagesPerProducer; ++index)
				LOG_DEBUG("producer ", producer, " message ", index);
		});
	for (auto& producer : producers)
		producer.join();
	Logger::Shutdown();

	EXPECT_EQ(Logger::Snapshot().size(), static_cast<size_t>(producerCount * messagesPerProducer));
	EXPECT_EQ(ReadLines(folder / "app.log").size(), static_cast<size_t>(producerCount * messagesPerProducer));
}

TEST_F(LoggerTest, RotatesAndKeepsOnlyTheConfiguredBackups)
{
	const auto folder = FreshFolder("rotation");
	Logger::Init({ folder, "app.log", 2048, 2 });
	for (int index = 0; index < 400; ++index)
		LOG_INFO("filler line number ", index);
	Logger::Shutdown();

	EXPECT_TRUE(std::filesystem::exists(folder / "app.log.1"));
	EXPECT_TRUE(std::filesystem::exists(folder / "app.log.2"));
	EXPECT_FALSE(std::filesystem::exists(folder / "app.log.3"));
}

TEST_F(LoggerTest, SnapshotReturnsTheNewestMessagesOldestFirst)
{
	for (int index = 0; index < 5; ++index)
		LOG_INFO("m", index);
	const auto newest = Logger::Snapshot(2);
	ASSERT_EQ(newest.size(), 2u);
	EXPECT_NE(newest[0].text.find("m3"), std::string::npos);
	EXPECT_NE(newest[1].text.find("m4"), std::string::npos);
}

TEST_F(LoggerTest, SequenceChangesOnlyWhenSomethingWasLogged)
{
	const uint64_t before = Logger::Sequence();
	EXPECT_EQ(Logger::Sequence(), before);
	LOG_INFO("tick");
	EXPECT_NE(Logger::Sequence(), before);
}
