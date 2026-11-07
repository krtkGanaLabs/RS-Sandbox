#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

#include "RedSquirrelFileRules.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelIndexWatcher.h"
#include "RedSquirrelScanner.h"

using namespace redsquirrel;

namespace
{
	class IndexTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			root = std::filesystem::temp_directory_path() / ("redsquirrel_" +
				std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(root);
			std::filesystem::create_directories(root / "src");
			std::filesystem::create_directories(root / "Debug");
			std::filesystem::create_directories(root / ".vs");
		}

		void TearDown() override
		{
			std::filesystem::remove_all(root);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::ofstream(root / relPath, std::ios::binary) << text;
		}

		// A later change time, so a rewrite within the same tick still counts as a change.
		void Touch(const std::string& relPath, const std::string& text)
		{
			Write(relPath, text);
			const auto file = root / relPath;
			std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(1));
		}

		std::filesystem::path root;
	};
}

TEST(RedSquirrelFileRules, WildcardsWorkLikeTheRepositoryGlobs)
{
	EXPECT_TRUE(FileRules::Matches("a.cpp", "**/*.cpp"));          // "**/" may match no folder
	EXPECT_TRUE(FileRules::Matches("src/deep/a.cpp", "**/*.cpp"));
	EXPECT_FALSE(FileRules::Matches("a.cppx", "**/*.cpp"));
	EXPECT_TRUE(FileRules::Matches("src/moc_window.cpp", "**/moc_*.cpp"));
	EXPECT_TRUE(FileRules::Matches("a1.h", "a[0-9].h"));
	EXPECT_FALSE(FileRules::Matches("ab.h", "a[!b].h"));
	EXPECT_TRUE(FileRules::Matches("a.grpc.pb.cc", "**/*.grpc.pb.*"));
}

TEST(RedSquirrelFileRules, DefaultsTakeCodeAndDocsButNotGeneratedFiles)
{
	const FileRules rules{ IndexSettings{} };
	EXPECT_TRUE(rules.Accepts("Src\\Axis.CPP"));
	EXPECT_TRUE(rules.Accepts("CMakeLists.txt"));
	EXPECT_TRUE(rules.Accepts("App/App.vcxproj"));
	EXPECT_FALSE(rules.Accepts("App/App.vcxproj.filters"));
	EXPECT_FALSE(rules.Accepts("src/moc_window.cpp"));
	EXPECT_FALSE(rules.Accepts("tool.exe"));
	EXPECT_TRUE(rules.SkipsFolder("Debug"));
	EXPECT_TRUE(rules.SkipsFolder(".git"));
	EXPECT_FALSE(rules.SkipsFolder("src"));
	EXPECT_EQ(LanguageFor("src/Axis.h"), Language::Header);
	EXPECT_EQ(LanguageFor("CMakeLists.txt"), Language::Build);
	EXPECT_EQ(std::string(LanguageName(LanguageFor("a.cpp"))), "cpp");
}

TEST_F(IndexTest, ScannerHashesAcceptedFilesAndSkipsTheRest)
{
	Write("src/Axis.cpp", "int a;\n");
	Write("src/Big.cpp", std::string(200, 'x'));
	Write("Debug/Out.cpp", "int b;\n");
	Write(".vs/State.cpp", "int c;\n");
	Write("notes.bin", "x");
	IndexSettings settings;
	const ScanResult result = ScanRepository("r1", root, FileRules(settings), 100);
	ASSERT_EQ(result.files.size(), 1u);
	const ScannedFile& file = result.files[0];
	EXPECT_EQ(file.relPath, "src/Axis.cpp");
	EXPECT_EQ(file.id, FileId("r1", "src/Axis.cpp"));
	EXPECT_EQ(file.language, Language::Cpp);
	EXPECT_EQ(file.sizeBytes, 7u);
	EXPECT_EQ(file.sha256.size(), 64u);
	EXPECT_TRUE(file.mtimeNs > 0);
	EXPECT_EQ(result.skippedTooLarge, 1);
}

TEST_F(IndexTest, WatcherReindexesOnceChangesSettle)
{
	Write("src/Axis.cpp", "int a;\n");
	double now = 0.0;
	int runs = 0;
	int reloads = 0;
	IndexWatcher watcher(root, FileRules(IndexSettings{}),
		{ [&] { ++runs; return true; }, [&] { ++reloads; } }, 1.5, [&] { return now; });
	Write("Debug/Out.cpp", "x");   // excluded folder
	Write("notes.bin", "x");       // no wildcard matches
	watcher.Poll();
	EXPECT_EQ(runs, 0);
	Touch("src/Axis.cpp", "int b;\n");
	watcher.Poll();
	now = 1.0;
	watcher.Poll();
	EXPECT_EQ(runs, 0);            // still settling
	now = 2.0;
	watcher.Poll();
	watcher.Poll();
	EXPECT_EQ(runs, 1);
	EXPECT_EQ(reloads, 0);
}

TEST_F(IndexTest, WatcherAsksABusyIndexAgainAndReloadsTheSolution)
{
	Write("src/Axis.cpp", "int a;\n");
	Write("App.vcxproj.filters", "<Project/>");
	double now = 0.0;
	bool busy = true;
	int runs = 0;
	int reloads = 0;
	IndexWatcher watcher(root, FileRules(IndexSettings{}),
		{ [&] { if (busy) { busy = false; return false; } ++runs; return true; }, [&] { ++reloads; } },
		1.5, [&] { return now; });
	Touch("App.vcxproj.filters", "<Project><ItemGroup/></Project>");
	Write("src/New.cpp", "int c;\n");
	watcher.Poll();
	now = 2.0;
	watcher.Poll();
	EXPECT_EQ(runs, 0);            // the index was busy
	EXPECT_EQ(reloads, 1);
	now = 5.0;
	watcher.Poll();
	EXPECT_EQ(runs, 1);
	EXPECT_EQ(reloads, 1);
}

TEST_F(IndexTest, WatcherThreadStopsPromptly)
{
	IndexWatcher watcher(root, FileRules(IndexSettings{}), { [] { return true; }, [] {} }, 1.5);
	watcher.Start(60.0);
	const auto started = std::chrono::steady_clock::now();
	watcher.Stop();
	EXPECT_TRUE(std::chrono::steady_clock::now() - started < std::chrono::seconds(2));
}
