#include <gtest/gtest.h>

#include <filesystem>

#include "RedSquirrelToolFinder.h"

using namespace redsquirrel;

TEST(ToolFinderTests, ParseVswhereSortsNewestFirst)
{
	const std::string json = R"([{"installationPath":"C:/VS/2022","installationVersion":"17.9.1","displayName":"VS 2022"},
		{"installationPath":"C:/VS/2026","installationVersion":"18.1.0","displayName":"VS 2026"}])";
	const std::vector<VsInstall> installs = ParseVswhere(json);
	ASSERT_EQ(installs.size(), 2u);
	EXPECT_EQ(installs[0].displayName, "VS 2026");
	EXPECT_EQ(installs[1].path, "C:/VS/2022");
}

TEST(ToolFinderTests, ParseVswhereIgnoresBadJson)
{
	EXPECT_TRUE(ParseVswhere("not json").empty());
	EXPECT_TRUE(ParseVswhere("{}").empty());
	EXPECT_TRUE(ParseVswhere("").empty());
}

TEST(ToolFinderTests, LatestMsvcToolsVersionComparesNumbers)
{
	EXPECT_EQ(LatestMsvcToolsVersion({ "14.9.1", "14.44.0", "14.5.99999" }), "14.44.0");
	EXPECT_EQ(LatestMsvcToolsVersion({ "14.44.35207", "14.44.35100" }), "14.44.35207");
	EXPECT_EQ(LatestMsvcToolsVersion({ "junk" }), "");
}

TEST(ToolFinderTests, PathBuilders)
{
	const std::string vs = "C:/VS";
	EXPECT_EQ(MsvcClPath(ToolPaths{ vs, "14.44.35207" }), "C:/VS/VC/Tools/MSVC/14.44.35207/bin/Hostx64/x64/cl.exe");
	EXPECT_EQ(ClangTidyPathInVs(vs), "C:/VS/VC/Tools/Llvm/x64/bin/clang-tidy.exe");
	EXPECT_EQ(CMakePathInVs(vs), "C:/VS/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe");
	EXPECT_EQ(NinjaPathInVs(vs), "C:/VS/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe");
	EXPECT_EQ(VcvarsPath(vs), "C:/VS/VC/Auxiliary/Build/vcvars64.bat");
}

TEST(ToolFinderTests, ParseClVersion)
{
	const std::string banner = "Microsoft (R) C/C++ Optimizing Compiler Version 19.51.36014 for x64\r\nCopyright (C) Microsoft Corporation.";
	EXPECT_EQ(ParseClVersion(banner), "19.51.36014");
	EXPECT_EQ(ParseClVersion("nothing"), "");
}

TEST(ToolFinderTests, ParseClangTidyVersion)
{
	const std::string text = "LLVM (http://llvm.org/):\n  LLVM version 19.1.5\n  Optimized build.";
	EXPECT_EQ(ParseClangTidyVersion(text), "19.1.5");
}

TEST(ToolFinderTests, ParseCMakeVersion)
{
	EXPECT_EQ(ParseCMakeVersion("cmake version 3.31.2\n\nCMake suite maintained"), "3.31.2");
}

TEST(ToolFinderTests, ParseCppcheckVersion)
{
	EXPECT_EQ(ParseCppcheckVersion("Cppcheck 2.16.0\n"), "2.16.0");
}

TEST(ToolFinderTests, ParseSetOutputHandlesCrlfAndEquals)
{
	const std::string text = "PATH=C:\\a;C:\\b\r\nOPTS=--x=1\r\nEMPTY=\r\nno equals here\r\n";
	const std::map<std::string, std::string> variables = ParseSetOutput(text);
	EXPECT_EQ(variables.size(), 3u);
	EXPECT_EQ(variables.at("PATH"), "C:\\a;C:\\b");
	EXPECT_EQ(variables.at("OPTS"), "--x=1");
	EXPECT_EQ(variables.at("EMPTY"), "");
}

TEST(ToolFinderTests, EnvironmentDifferenceNamesChanges)
{
	const std::map<std::string, std::string> before = { { "PATH", "a" }, { "HOME", "h" } };
	const std::map<std::string, std::string> after = { { "PATH", "a;b" }, { "HOME", "h" }, { "INCLUDE", "i" }, { "LIB", "l" } };
	const std::vector<std::string> changed = EnvironmentDifference(before, after);
	EXPECT_EQ(changed, (std::vector<std::string>{ "INCLUDE", "LIB", "PATH" }));
}

TEST(ToolFinderTests, OverrideToMissingFileIsNotFoundWithReason)
{
	const std::vector<ToolInfo> tools = FindAnalysisTools({ { "cppcheck", "/no/such/dir/cppcheck-fake" } });
	ASSERT_EQ(tools.size(), 5u);
	for (const ToolInfo& tool : tools)
	{
		if (tool.id != "cppcheck")
			continue;
		EXPECT_FALSE(tool.found && tool.path == "/no/such/dir/cppcheck-fake");
		if (!tool.found)
		{
			EXPECT_FALSE(tool.why.empty());
		}
	}
}

TEST(ToolFinderTests, FindsClangTidyOnLinux)
{
	if (!std::filesystem::exists("/usr/bin/clang-tidy"))
		GTEST_SKIP();
	const std::vector<ToolInfo> tools = FindAnalysisTools({});
	bool seen = false;
	for (const ToolInfo& tool : tools)
	{
		if (tool.id == "clang-tidy")
		{
			seen = true;
			EXPECT_TRUE(tool.found);
			EXPECT_FALSE(tool.path.empty());
		}
	}
	EXPECT_TRUE(seen);
}
