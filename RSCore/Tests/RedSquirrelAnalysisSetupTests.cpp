#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "RedSquirrelAnalysisSetup.h"
#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelMigrations.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	void WriteText(const fs::path& file, const std::string& text)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file) << text;
	}

	class SetupTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = fs::temp_directory_path() / ("rs_setup_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			fs::remove_all(folder);
			fs::create_directories(folder);
		}
		void TearDown() override { fs::remove_all(folder); }

		void MakeTree(const std::string& cmakeText)
		{
			WriteText(folder / "src" / "a.cpp", "int a;");
			WriteText(folder / "include" / "b.h", "");
			WriteText(folder / "third_party" / "x.h", "");
			WriteText(folder / "CMakeLists.txt", cmakeText);
		}

		static bool Has(const std::vector<std::string>& list, const std::string& wanted)
		{
			return (std::find(list.begin(), list.end(), wanted) != list.end());
		}

		fs::path folder;
	};

	bool ToolOnPath(const char* name)
	{
		return (std::system((std::string("which ") + name + " >/dev/null 2>&1").c_str()) == 0);
	}
}

TEST_F(SetupTest, ChoicesRoundTripThroughTheStore)
{
	Database database(folder / "db.sqlite");
	ASSERT_FALSE(ApplyMigrations(database.ForThisThread()).empty());
	AppConfigStore store(database);
	AnalysisChoices choices;
	choices.enabled["cppcheck"] = false;
	choices.enabled["msvc"] = true;
	choices.levels["clang-tidy"] = AnalysisLevel::Full;
	choices.levels["msvc"] = AnalysisLevel::Bugs;
	choices.overrides["cmake"] = "/opt/cmake/bin/cmake";
	WriteAnalysisChoices(store, choices);
	const AnalysisChoices back = ReadAnalysisChoices(store);
	EXPECT_FALSE(back.enabled.at("cppcheck"));
	EXPECT_TRUE(back.enabled.at("msvc"));
	EXPECT_EQ(back.levels.at("clang-tidy"), AnalysisLevel::Full);
	EXPECT_EQ(back.levels.at("msvc"), AnalysisLevel::Bugs);
	EXPECT_EQ(back.levels.at("cppcheck"), AnalysisLevel::Recommended);
	EXPECT_EQ(back.overrides.at("cmake"), "/opt/cmake/bin/cmake");
	EXPECT_EQ(back.overrides.count("ninja"), 0u);
}

TEST_F(SetupTest, EmptyStoreGivesDefaults)
{
	Database database(folder / "db.sqlite");
	ASSERT_FALSE(ApplyMigrations(database.ForThisThread()).empty());
	AppConfigStore store(database);
	const AnalysisChoices choices = ReadAnalysisChoices(store);
	EXPECT_TRUE(choices.enabled.empty());
	EXPECT_TRUE(choices.overrides.empty());
	EXPECT_EQ(AnalyserLevel(choices, "cppcheck"), AnalysisLevel::Recommended);
}

TEST_F(SetupTest, AnalyserOnFallsBackToFound)
{
	AnalysisChoices choices;
	EXPECT_TRUE(AnalyserOn(choices, "msvc", true));
	EXPECT_FALSE(AnalyserOn(choices, "msvc", false));
	choices.enabled["msvc"] = false;
	EXPECT_FALSE(AnalyserOn(choices, "msvc", true));
	choices.enabled["cppcheck"] = true;
	EXPECT_TRUE(AnalyserOn(choices, "cppcheck", false));
}

TEST_F(SetupTest, AnalyserLevelDefaultsToRecommended)
{
	AnalysisChoices choices;
	EXPECT_EQ(AnalyserLevel(choices, "msvc"), AnalysisLevel::Recommended);
	choices.levels["msvc"] = AnalysisLevel::Full;
	EXPECT_EQ(AnalyserLevel(choices, "msvc"), AnalysisLevel::Full);
}

TEST_F(SetupTest, GuessedPosixCommand)
{
	MakeTree("set(CMAKE_CXX_STANDARD 17)\n");
	const std::string root = folder.generic_string();
	const CompileDb db = GuessCompileDb(root, { "src/a.cpp", "include/b.h" }, false, "c++");
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_EQ(db.source, "guessed");
	const FileCommand& command = db.commands[0];
	EXPECT_EQ(command.file, root + "/src/a.cpp");
	EXPECT_EQ(command.directory, root);
	EXPECT_FALSE(command.msvcStyle);
	EXPECT_EQ(command.arguments[0], "c++");
	EXPECT_EQ(command.arguments[1], "-std=c++17");
	EXPECT_TRUE(Has(command.arguments, "-c"));
	EXPECT_TRUE(Has(command.arguments, "-I" + root + "/include"));
	EXPECT_EQ(command.arguments.back(), command.file);
}

TEST_F(SetupTest, GuessedMsvcCommand)
{
	MakeTree("set(CMAKE_CXX_STANDARD 17)\n");
	const std::string root = folder.generic_string();
	const CompileDb db = GuessCompileDb(root, { "src/a.cpp" }, true, "cl");
	ASSERT_EQ(db.commands.size(), 1u);
	const FileCommand& command = db.commands[0];
	EXPECT_TRUE(command.msvcStyle);
	EXPECT_EQ(command.arguments[1], "/std:c++17");
	EXPECT_TRUE(Has(command.arguments, "/EHsc"));
	EXPECT_TRUE(Has(command.arguments, "/nologo"));
	EXPECT_TRUE(Has(command.arguments, "/c"));
	EXPECT_TRUE(Has(command.arguments, "/I" + root + "/include"));
}

TEST_F(SetupTest, VendorFoldersAreNotIncludePaths)
{
	MakeTree("");
	const std::string root = folder.generic_string();
	const CompileDb db = GuessCompileDb(root, { "src/a.cpp" }, false, "c++");
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_FALSE(Has(db.commands[0].arguments, "-I" + root + "/third_party"));
	EXPECT_EQ(db.commands[0].arguments[1], "-std=c++20");
}

TEST_F(SetupTest, HeadersAndOtherFilesGetNoEntry)
{
	MakeTree("");
	const CompileDb db = GuessCompileDb(folder.generic_string(), { "include/b.h", "readme.md", "src/a.cpp", "x.c", "y.cc", "z.cxx" }, false, "c++");
	EXPECT_EQ(db.commands.size(), 4u);
}

TEST_F(SetupTest, VcxprojStandardIsRead)
{
	MakeTree("");
	WriteText(folder / "app.vcxproj", "<Project><ItemDefinitionGroup><ClCompile><LanguageStandard>stdcpp20</LanguageStandard></ClCompile></ItemDefinitionGroup></Project>");
	EXPECT_EQ(GuessCompileDb(folder.generic_string(), { "src/a.cpp" }, true, "cl").commands[0].arguments[1], "/std:c++20");
}

TEST_F(SetupTest, Cxx23MapsToLatestForMsvc)
{
	MakeTree("set(CMAKE_CXX_STANDARD 23)\n");
	EXPECT_EQ(GuessCompileDb(folder.generic_string(), { "src/a.cpp" }, true, "cl").commands[0].arguments[1], "/std:c++latest");
	EXPECT_EQ(GuessCompileDb(folder.generic_string(), { "src/a.cpp" }, false, "c++").commands[0].arguments[1], "-std=c++23");
}

TEST_F(SetupTest, PrepareArgumentsBothForms)
{
	ToolInfo ninja;
	ninja.path = "/usr/bin/ninja";
	const std::vector<std::string> plain = PrepareCompileDbArguments("/r", "/o", ninja, false);
	const std::vector<std::string> expected = { "-S", "/r", "-B", "/o", "-G", "Ninja", "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
		"-DCMAKE_MAKE_PROGRAM=/usr/bin/ninja", "-DCMAKE_BUILD_TYPE=Debug" };
	EXPECT_EQ(plain, expected);
	const std::vector<std::string> withMsvc = PrepareCompileDbArguments("/r", "/o", ninja, true);
	ASSERT_EQ(withMsvc.size(), expected.size() + 2);
	EXPECT_EQ(withMsvc[withMsvc.size() - 2], "-DCMAKE_C_COMPILER=cl");
	EXPECT_EQ(withMsvc.back(), "-DCMAKE_CXX_COMPILER=cl");
}

TEST_F(SetupTest, PrepareRefusesWithoutCMakeLists)
{
	ToolInfo tool;
	tool.found = true;
	tool.path = "/usr/bin/cmake";
	const PrepareResult result = PrepareCompileDb(folder.generic_string(), (folder / "out").generic_string(), tool, tool, nullptr, {});
	EXPECT_FALSE(result.ok);
	EXPECT_NE(result.message.find("No CMakeLists.txt here"), std::string::npos);
}

TEST_F(SetupTest, PrepareRefusesWithoutTools)
{
	WriteText(folder / "CMakeLists.txt", "project(t CXX)\n");
	const ToolInfo missing;
	const PrepareResult result = PrepareCompileDb(folder.generic_string(), (folder / "out").generic_string(), missing, missing, nullptr, {});
	EXPECT_FALSE(result.ok);
	EXPECT_FALSE(result.message.empty());
}

TEST_F(SetupTest, PrepareRunsCMakeForReal)
{
	if (!ToolOnPath("cmake") || !ToolOnPath("ninja"))
		GTEST_SKIP() << "cmake or ninja missing";
	WriteText(folder / "CMakeLists.txt", "cmake_minimum_required(VERSION 3.10)\nproject(t CXX)\nadd_executable(t main.cpp)\n");
	WriteText(folder / "main.cpp", "int main() { return 0; }\n");
	ToolInfo cmake;
	cmake.id = "cmake";
	cmake.found = true;
	cmake.path = "cmake";
	ToolInfo ninja;
	ninja.id = "ninja";
	ninja.found = true;
	ninja.path = "ninja";
	const std::string out = (folder / "out").generic_string();
	const PrepareResult result = PrepareCompileDb(folder.generic_string(), out, cmake, ninja, nullptr, {});
	ASSERT_TRUE(result.ok) << result.message;
	EXPECT_EQ(result.message, "Ready: 1 files");
	EXPECT_EQ(result.folder, out);
	EXPECT_TRUE(fs::exists(folder / "out" / "compile_commands.json"));
}
