#include <gtest/gtest.h>

#include "RedSquirrelCompileDb.h"

#include <chrono>
#include <filesystem>
#include <fstream>

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;

	// Temp folder that removes itself.
	class TempDir
	{
	public:
		TempDir()
		{
			static int counter = 0;
			const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
			m_path = fs::temp_directory_path() / ("rs_compiledb_" + std::to_string(stamp) + "_" + std::to_string(counter++));
			fs::create_directories(m_path);
		}
		~TempDir()
		{
			std::error_code error;
			fs::remove_all(m_path, error);
		}
		const fs::path& Path() const { return m_path; }
		std::string Str() const { return m_path.generic_string(); }

		void Write(const std::string& relative, const std::string& content) const
		{
			const fs::path target = m_path / relative;
			fs::create_directories(target.parent_path());
			std::ofstream stream(target, std::ios::binary);
			stream << content;
		}

	private:
		fs::path m_path;
	};

	const char* kWindowsCommandDb = R"([
{"directory":"D:\\r","command":"cl.exe /nologo /IC:\\x \"/DNAME=\\\"a b\\\"\" /c D:\\r\\a.cpp","file":"D:\\r\\a.cpp"}
])";

	const char* kArgumentsDb = R"([
{"directory":"/work/build","arguments":["/usr/bin/g++","-I/inc","-DX=1","-c","/work/src/m.cpp"],"file":"/work/src/m.cpp"}
])";

	const char* kRelativeDb = R"([
{"directory":"/work/build","command":"c++ -c ../src/rel.cpp -o rel.o","file":"../src/rel.cpp"}
])";

	const char* kPosixCommandDb = R"([
{"directory":"/w","command":"g++ -DMSG='hello world' -I\"/a b\" -c /w/p.cpp","file":"/w/p.cpp"}
])";

	const char* kIndexJson = R"({"cmake":{"version":{"string":"3.28.0"}},
"objects":[
{"kind":"codemodel","version":{"major":2,"minor":6},"jsonFile":"codemodel-v2-aaa.json"},
{"kind":"toolchains","version":{"major":1,"minor":0},"jsonFile":"toolchains-v1-bbb.json"}]})";

	const char* kCodemodelJson = R"({"kind":"codemodel",
"paths":{"source":"C:/src/app","build":"C:/src/app/out/build/x64"},
"configurations":[{"name":"Debug","targets":[
{"name":"app","jsonFile":"target-app-Debug-ccc.json"}]}]})";

	const char* kTargetJson = R"({"name":"app",
"sources":[
{"path":"core/a.cpp","compileGroupIndex":0},
{"path":"core/b.cpp","compileGroupIndex":0},
{"path":"util/c.c","compileGroupIndex":1},
{"path":"core/a.h"}],
"compileGroups":[
{"language":"CXX","sourceIndexes":[0,1],
 "compileCommandFragments":[{"fragment":"/nologo /std:c++20 /W4"}],
 "includes":[{"path":"C:/src/app/include"},{"path":"C:/Program Files/lib/inc"}],
 "defines":[{"define":"APP=1"},{"define":"UNICODE"}]},
{"language":"C","sourceIndexes":[2],
 "compileCommandFragments":[{"fragment":"/nologo"}],
 "defines":[{"define":"PLAIN_C"}]}]})";

	const char* kToolchainsJson = R"({"kind":"toolchains","toolchains":[
{"language":"CXX","compiler":{"path":"C:/VS/bin/cl.exe","id":"MSVC"}},
{"language":"C","compiler":{"path":"C:/VS/bin/cl.exe","id":"MSVC"}}]})";

	void WriteFileApiTree(const TempDir& build)
	{
		build.Write(".cmake/api/v1/reply/index-2020-old.json", "{}");
		build.Write(".cmake/api/v1/reply/index-2024-new.json", kIndexJson);
		build.Write(".cmake/api/v1/reply/codemodel-v2-aaa.json", kCodemodelJson);
		build.Write(".cmake/api/v1/reply/toolchains-v1-bbb.json", kToolchainsJson);
		build.Write(".cmake/api/v1/reply/target-app-Debug-ccc.json", kTargetJson);
	}
}

TEST(RedSquirrelCompileDb, SplitWindowsBasicsAndQuotes)
{
	const std::vector<std::string> parts = SplitCommandLine("cl  /c \"a b\" x\"y z\"w", true);
	ASSERT_EQ(parts.size(), 4u);
	EXPECT_EQ(parts[2], "a b");
	EXPECT_EQ(parts[3], "xy zw");
}

TEST(RedSquirrelCompileDb, SplitWindowsBackslashesBeforeQuotes)
{
	// 2n backslashes + quote -> n backslashes, quote toggles; 2n+1 -> literal quote
	const std::vector<std::string> parts = SplitCommandLine(R"("C:\dir\\" a\"b C:\plain\path)", true);
	ASSERT_EQ(parts.size(), 3u);
	EXPECT_EQ(parts[0], R"(C:\dir\)");
	EXPECT_EQ(parts[1], "a\"b");
	EXPECT_EQ(parts[2], R"(C:\plain\path)");
}

TEST(RedSquirrelCompileDb, SplitWindowsDoubledQuoteInsideQuotes)
{
	const std::vector<std::string> parts = SplitCommandLine("\"say \"\"hi\"\"\" next", true);
	ASSERT_EQ(parts.size(), 2u);
	EXPECT_EQ(parts[0], "say \"hi\"");
	EXPECT_EQ(parts[1], "next");
}

TEST(RedSquirrelCompileDb, SplitPosixQuotesAndEscapes)
{
	const std::vector<std::string> parts = SplitCommandLine(R"(g++ 'a b' "c \"d\"" e\ f "" -DX)", false);
	ASSERT_EQ(parts.size(), 6u);
	EXPECT_EQ(parts[1], "a b");
	EXPECT_EQ(parts[2], "c \"d\"");
	EXPECT_EQ(parts[3], "e f");
	EXPECT_EQ(parts[4], "");
	EXPECT_EQ(parts[5], "-DX");
}

TEST(RedSquirrelCompileDb, SplitEmptyInput)
{
	EXPECT_TRUE(SplitCommandLine("   ", true).empty());
	EXPECT_TRUE(SplitCommandLine("", false).empty());
}

TEST(RedSquirrelCompileDb, CommandEntryWithClUsesWindowsRules)
{
	const CompileDb db = ReadCompileCommands(kWindowsCommandDb, "D:/r/compile_commands.json");
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_EQ(db.source, "compile_commands.json");
	const FileCommand& command = db.commands[0];
	EXPECT_EQ(command.file, "D:/r/a.cpp");
	EXPECT_TRUE(command.msvcStyle);
	EXPECT_EQ(command.compiler, "cl.exe");
	ASSERT_EQ(command.arguments.size(), 6u);
	EXPECT_EQ(command.arguments[2], "/IC:\\x");
	EXPECT_EQ(command.arguments[3], "/DNAME=\"a b\"");
	EXPECT_EQ(command.arguments[5], "D:\\r\\a.cpp");
}

TEST(RedSquirrelCompileDb, ArgumentsEntryIsTakenVerbatim)
{
	const CompileDb db = ReadCompileCommands(kArgumentsDb, "/work/build/compile_commands.json");
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_EQ(db.commands[0].arguments.size(), 5u);
	EXPECT_EQ(db.commands[0].compiler, "/usr/bin/g++");
	EXPECT_FALSE(db.commands[0].msvcStyle);
	EXPECT_EQ(db.commands[0].directory, "/work/build");
}

TEST(RedSquirrelCompileDb, RelativeFileIsResolvedAgainstDirectory)
{
	const CompileDb db = ReadCompileCommands(kRelativeDb, "x");
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_EQ(db.commands[0].file, "/work/src/rel.cpp");
}

TEST(RedSquirrelCompileDb, PosixCommandKeepsShellQuoting)
{
	const CompileDb db = ReadCompileCommands(kPosixCommandDb, "x");
	ASSERT_EQ(db.commands.size(), 1u);
	const std::vector<std::string>& arguments = db.commands[0].arguments;
	ASSERT_EQ(arguments.size(), 5u);
	EXPECT_EQ(arguments[1], "-DMSG=hello world");
	EXPECT_EQ(arguments[2], "-I/a b");
}

TEST(RedSquirrelCompileDb, InvalidJsonGivesWarning)
{
	const CompileDb db = ReadCompileCommands("{not json", "p");
	EXPECT_TRUE(db.commands.empty());
	EXPECT_FALSE(db.warnings.empty());
}

TEST(RedSquirrelCompileDb, FindIsCaseInsensitiveAndAcceptsBackslashes)
{
	const CompileDb db = ReadCompileCommands(kWindowsCommandDb, "x");
	EXPECT_NE(db.Find("D:\\R\\A.CPP"), nullptr);
	EXPECT_NE(db.Find("d:/r/a.cpp"), nullptr);
	EXPECT_EQ(db.Find("D:/r/other.cpp"), nullptr);
}

TEST(RedSquirrelCompileDb, CMakeFileApiBuildsCommandsPerCompileGroup)
{
	const TempDir build;
	WriteFileApiTree(build);

	const CompileDb db = ReadCMakeFileApi(build.Str());
	EXPECT_EQ(db.source, "CMake File API");
	ASSERT_EQ(db.commands.size(), 3u);

	const FileCommand* cppFile = db.Find("c:\\src\\app\\core\\a.cpp");
	ASSERT_NE(cppFile, nullptr);
	EXPECT_TRUE(cppFile->msvcStyle);
	EXPECT_EQ(cppFile->compiler, "C:/VS/bin/cl.exe");
	const std::vector<std::string> expected = {
		"C:/VS/bin/cl.exe", "/nologo", "/std:c++20", "/W4",
		"/IC:/src/app/include", "/IC:/Program Files/lib/inc",
		"/DAPP=1", "/DUNICODE", "C:/src/app/core/a.cpp"};
	EXPECT_EQ(cppFile->arguments, expected);

	const FileCommand* cFile = db.Find("C:/src/app/util/c.c");
	ASSERT_NE(cFile, nullptr);
	ASSERT_EQ(cFile->arguments.size(), 4u);
	EXPECT_EQ(cFile->arguments[2], "/DPLAIN_C");
	EXPECT_EQ(db.Find("C:/src/app/core/a.h"), nullptr);
}

TEST(RedSquirrelCompileDb, CMakeFileApiWithoutReplyWarns)
{
	const TempDir empty;
	const CompileDb db = ReadCMakeFileApi(empty.Str());
	EXPECT_TRUE(db.commands.empty());
	EXPECT_FALSE(db.warnings.empty());
}

TEST(RedSquirrelCompileDb, CandidatesListExistingFoldersInOrder)
{
	const TempDir repo;
	fs::create_directories(repo.Path() / "build");
	fs::create_directories(repo.Path() / "out" / "build" / "x64-debug");
	fs::create_directories(repo.Path() / "cmake-build-release");
	fs::create_directories(repo.Path() / "src");

	const std::vector<std::string> candidates = CompileDbCandidates(repo.Str());
	const std::vector<std::string> expected = {
		repo.Str(), repo.Str() + "/build", repo.Str() + "/out/build/x64-debug", repo.Str() + "/cmake-build-release"};
	EXPECT_EQ(candidates, expected);
}

TEST(RedSquirrelCompileDb, LocalFolderIsDataFolderCompiledbRepoId)
{
	EXPECT_EQ(LocalCompileDbFolder("/data", "repo1"), "/data/compiledb/repo1");
}

TEST(RedSquirrelCompileDb, FindPrefersCompileCommandsOverFileApi)
{
	const TempDir repo;
	WriteFileApiTree(repo);
	repo.Write("compile_commands.json", kArgumentsDb);

	const CompileDb db = FindCompileDb(repo.Str(), {});
	EXPECT_EQ(db.source, "compile_commands.json");
	EXPECT_EQ(db.commands.size(), 1u);
}

TEST(RedSquirrelCompileDb, FindUsesPresetFolderAndFileApi)
{
	const TempDir repo;
	const fs::path preset = repo.Path() / "out" / "build" / "x64-debug";
	fs::create_directories(preset);
	const TempDir presetTree;
	WriteFileApiTree(presetTree);
	fs::copy(presetTree.Path() / ".cmake", preset / ".cmake", fs::copy_options::recursive);

	const CompileDb db = FindCompileDb(repo.Str(), {});
	EXPECT_EQ(db.source, "CMake File API");
	EXPECT_EQ(db.commands.size(), 3u);
	EXPECT_EQ(db.location, preset.generic_string());
}

TEST(RedSquirrelCompileDb, FindTriesExtraFoldersFirst)
{
	const TempDir repo;
	repo.Write("compile_commands.json", kArgumentsDb);
	const TempDir extra;
	extra.Write("compile_commands.json", kRelativeDb);

	const CompileDb db = FindCompileDb(repo.Str(), {extra.Str()});
	ASSERT_EQ(db.commands.size(), 1u);
	EXPECT_EQ(db.commands[0].file, "/work/src/rel.cpp");
}

TEST(RedSquirrelCompileDb, FindReportsWhereItLookedWhenNothingExists)
{
	const TempDir repo;
	const CompileDb db = FindCompileDb(repo.Str(), {});
	EXPECT_TRUE(db.commands.empty());
	EXPECT_EQ(db.source, "");
	ASSERT_FALSE(db.warnings.empty());
	EXPECT_NE(db.warnings.back().find(repo.Str()), std::string::npos);
}
