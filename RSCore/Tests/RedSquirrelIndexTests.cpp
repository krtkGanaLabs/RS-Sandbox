#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <regex>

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

namespace
{
	// The matching before "/**/" could match no folder: '*' and '?' as in a regular expression, plus the leading "**/" rule.
	bool MatchedBefore(const std::string& path, const std::string& glob)
	{
		const auto plain = [&](const std::string& pattern)
		{
			std::string expression;
			for (const char letter : pattern)
			{
				if (letter == '*')
					expression += ".*";
				else if (letter == '?')
					expression += ".";
				else if (std::string("\\^$.|+()[]{}").find(letter) != std::string::npos)
					expression += std::string("\\") + letter;
				else
					expression += letter;
			}
			return std::regex_match(path, std::regex(expression));
		};
		return (plain(glob) || (glob.rfind("**/", 0) == 0 && plain(glob.substr(3))));
	}
}

TEST(RedSquirrelFileRules, AFolderStarInTheMiddleMayMatchNoFolder)
{
	EXPECT_TRUE(FileRules::Matches("src/a.cpp", "src/**/*.cpp"));
	EXPECT_TRUE(FileRules::Matches("src/x/y/a.cpp", "src/**/*.cpp"));
	EXPECT_FALSE(FileRules::Matches("lib/a.cpp", "src/**/*.cpp"));
	EXPECT_TRUE(FileRules::Matches("a/b/c.h", "a/**/b/**/c.h"));
	EXPECT_TRUE(FileRules::Matches("a/x/b/c.h", "a/**/b/**/c.h"));
	EXPECT_TRUE(FileRules::Matches("a/b/y/c.h", "a/**/b/**/c.h"));
	EXPECT_TRUE(FileRules::Matches("a/x/b/y/z/c.h", "a/**/b/**/c.h"));
	EXPECT_FALSE(FileRules::Matches("a/c.h", "a/**/b/**/c.h"));
	EXPECT_TRUE(FileRules::Matches("tests/a.cpp", "**/tests/**"));
	EXPECT_TRUE(FileRules::Matches("x/tests/y/a.cpp", "**/tests/**"));
}

TEST(RedSquirrelFileRules, TheIndexGlobsMatchAsBefore)
{
	// Every default include, document and exclude glob of the index has no "/**/" in the middle, so each one matches
	// exactly the paths it matched before.
	const IndexSettings settings;
	std::vector<std::string> globs = settings.includeGlobs;
	globs.insert(globs.end(), settings.documentGlobs.begin(), settings.documentGlobs.end());
	globs.insert(globs.end(), settings.excludeGlobs.begin(), settings.excludeGlobs.end());
	const std::vector<std::string> paths = { "a.cpp", "src/a.cpp", "src/deep/x/a.hpp", "a.pb.cc", "gen/a.pb.h", "ui/moc_window.cpp", "ui_main.h",
		"src/ui_main.h", "docs/readme.md", "cmakelists.txt", "sub/cmakelists.txt", "x.generated.h", "a.grpc.pb.cc", "parser/lex.yy.c", "a.tab.h",
		"app/app.vcxproj", "app/app.vcxproj.filters", "tool.exe", "src/a.cppx", "src/a_gen.cpp", "src/a.g.cpp", "notes.txt", "src/a.inl" };
	for (const std::string& glob : globs)
		for (const std::string& path : paths)
			EXPECT_EQ(FileRules::Matches(path, glob), MatchedBefore(path, glob)) << path << " with " << glob;
	const FileRules rules{ settings };
	EXPECT_TRUE(rules.Accepts("src/deep/x/a.hpp"));
	EXPECT_FALSE(rules.Accepts("gen/a.pb.h"));
	EXPECT_FALSE(rules.Accepts("src/a_gen.cpp"));
}
