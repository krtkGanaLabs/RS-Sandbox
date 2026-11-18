#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include <nlohmann/json.hpp>

#include "RedSquirrelAnalysisProviders.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;

	bool Has(const std::vector<std::string>& list, const std::string& value)
	{
		return (std::find(list.begin(), list.end(), value) != list.end());
	}

	FileCommand ClCommand()
	{
		FileCommand command;
		command.file = "D:/src/app/main.cpp";
		command.directory = "D:/build";
		command.compiler = "cl.exe";
		command.msvcStyle = true;
		command.arguments = { "cl.exe", "/c", "/ID:/src/inc", "/DNDEBUG", "/std:c++20", "/EHsc", "/Zi", "/FoD:/build/main.obj",
			"/FdD:/build/vc.pdb", "/Yupch.h", "/MP8", "/showIncludes", "/Gm-", "-Fpx.pch", "D:/src/app/main.cpp" };
		return command;
	}

	ToolInfo FoundTool(const std::string& id, const std::string& path, const std::string& version)
	{
		ToolInfo tool;
		tool.id = id;
		tool.found = true;
		tool.path = path;
		tool.version = version;
		return tool;
	}
}

TEST(AnalysisProvidersTests, MsvcArgumentsDropAndAppend)
{
	const std::vector<std::string> arguments = MsvcAnalyzeArguments(ClCommand(), AnalysisLevel::Recommended, "s.sarif", "r.ruleset", "rules", "bin");
	EXPECT_TRUE(Has(arguments, "/ID:/src/inc"));
	EXPECT_TRUE(Has(arguments, "/DNDEBUG"));
	EXPECT_TRUE(Has(arguments, "/std:c++20"));
	EXPECT_TRUE(Has(arguments, "/EHsc"));
	EXPECT_TRUE(Has(arguments, "/FIpch.h"));
	EXPECT_TRUE(Has(arguments, "D:/src/app/main.cpp"));
	for (const std::string dropped : { "/Zi", "/FoD:/build/main.obj", "/FdD:/build/vc.pdb", "/Yupch.h", "/MP8", "/showIncludes", "/Gm-", "-Fpx.pch" })
	{
		EXPECT_FALSE(Has(arguments, dropped)) << dropped;
	}
	EXPECT_EQ(std::count(arguments.begin(), arguments.end(), "/c"), 1);
	EXPECT_TRUE(Has(arguments, "/analyze:only"));
	EXPECT_TRUE(Has(arguments, "/analyze:log"));
	EXPECT_TRUE(Has(arguments, "s.sarif"));
	EXPECT_TRUE(Has(arguments, "bin/EspXEngine.dll"));
	EXPECT_EQ(arguments.back(), "/analyze:external-");
}

TEST(AnalysisProvidersTests, MsvcBugsHasNoPluginAndAddsCompileFlag)
{
	FileCommand command = ClCommand();
	command.arguments = { "cl.exe", "/EHsc", "D:/src/app/main.cpp" };
	const std::vector<std::string> arguments = MsvcAnalyzeArguments(command, AnalysisLevel::Bugs, "s.sarif", "r.ruleset", "rules", "bin");
	EXPECT_FALSE(Has(arguments, "/analyze:plugin"));
	EXPECT_TRUE(Has(arguments, "/c"));
}

TEST(AnalysisProvidersTests, MsvcRuleSetXmlPerLevel)
{
	const std::string bugs = MsvcRuleSetXml(AnalysisLevel::Bugs);
	const std::string recommended = MsvcRuleSetXml(AnalysisLevel::Recommended);
	const std::string full = MsvcRuleSetXml(AnalysisLevel::Full);
	EXPECT_NE(bugs.find("RuleSet Name=\"RedSquirrel bugs\" ToolsVersion=\"17.0\""), std::string::npos);
	EXPECT_NE(bugs.find("NativeMinimumRules.ruleset"), std::string::npos);
	EXPECT_EQ(bugs.find("CppCoreCheck"), std::string::npos);
	EXPECT_NE(recommended.find("CppCoreCheckLifetimeRules.ruleset"), std::string::npos);
	EXPECT_NE(recommended.find("CppCoreCheckConcurrencyRules.ruleset"), std::string::npos);
	EXPECT_NE(full.find("CppCoreCheckRules.ruleset"), std::string::npos);
	EXPECT_EQ(full.find("Lifetime"), std::string::npos);
}

TEST(AnalysisProvidersTests, MsvcBuildJobRefusesGcc)
{
	const ToolInfo cl = FoundTool("msvc", "C:/VS/VC/Tools/MSVC/14.44/bin/Hostx64/x64/cl.exe", "19.44");
	const auto providers = MakeAnalysisProviders({ cl }, {});
	ASSERT_EQ(providers.size(), 1u);
	FileCommand command;
	command.file = "/src/a.cpp";
	command.compiler = "g++";
	command.arguments = { "g++", "-c", "/src/a.cpp" };
	std::string why;
	const auto job = providers[0]->BuildJob(command, AnalysisLevel::Bugs, "/tmp/unused", why);
	EXPECT_FALSE(job.has_value());
	EXPECT_NE(why.find("this file is built with g++"), std::string::npos);
}

TEST(AnalysisProvidersTests, MsvcBuildJobAndCacheKey)
{
	const ToolInfo cl = FoundTool("msvc", "C:/VS/VC/Tools/MSVC/14.44/bin/Hostx64/x64/cl.exe", "19.44");
	const ProcessEnvironment environment = { { "INCLUDE", "x" } };
	const auto providers = MakeAnalysisProviders({ cl }, environment);
	ASSERT_EQ(providers.size(), 1u);
	const fs::path scratch = fs::temp_directory_path() / "rs_msvc_job_test";
	std::string why;
	const auto job = providers[0]->BuildJob(ClCommand(), AnalysisLevel::Full, scratch.generic_string(), why);
	ASSERT_TRUE(job.has_value()) << why;
	EXPECT_EQ(job->program, cl.path);
	EXPECT_EQ(job->workingDirectory, "D:/build");
	EXPECT_EQ(job->environment, environment);
	EXPECT_TRUE(fs::exists(scratch / "redsquirrel-full.ruleset"));
	EXPECT_TRUE(Has(job->arguments, "C:/VS/Team Tools/Static Analysis Tools/Rule Sets"));
	EXPECT_TRUE(Has(job->arguments, "C:/VS/VC/Tools/MSVC/14.44/bin/Hostx64/x64/EspXEngine.dll"));
	EXPECT_EQ(providers[0]->Name(), "MSVC Code Analysis");
	EXPECT_EQ(providers[0]->CacheKey(AnalysisLevel::Full), "msvc|19.44|full");
	EXPECT_NE(providers[0]->CacheKey(AnalysisLevel::Bugs), providers[0]->CacheKey(AnalysisLevel::Full));
	std::error_code error;
	fs::remove_all(scratch, error);
}

TEST(AnalysisProvidersTests, MsvcBuildJobIsSkippedWithAReasonWhileScriptsAreOff)
{
	const ToolInfo cl = FoundTool("msvc", "C:/VS/VC/Tools/MSVC/14.44/bin/Hostx64/x64/cl.exe", "19.44");
	const auto providers = MakeAnalysisProviders({ cl }, { { "INCLUDE", "x" } });
	ASSERT_EQ(providers.size(), 1u);
	const bool scriptsWereAllowed = ScriptsAllowed();
	SetScriptsAllowed(false);
	std::string why;
	const auto job = providers[0]->BuildJob(ClCommand(), AnalysisLevel::Bugs, (fs::temp_directory_path() / "rs_msvc_off_test").generic_string(), why);
	SetScriptsAllowed(scriptsWereAllowed);
	EXPECT_FALSE(job.has_value());
	EXPECT_NE(why.find("Allow scripts is off"), std::string::npos);
}

TEST(AnalysisProvidersTests, ClangTidyBuildJobIsSkippedForClCommandsWhileScriptsAreOff)
{
	const auto providers = MakeAnalysisProviders({ FoundTool("clang-tidy", "/usr/bin/clang-tidy", "18") }, {});
	ASSERT_EQ(providers.size(), 1u);
	const bool scriptsWereAllowed = ScriptsAllowed();
	SetScriptsAllowed(false);
	std::string why;
	const auto job = providers[0]->BuildJob(ClCommand(), AnalysisLevel::Bugs, (fs::temp_directory_path() / "rs_tidy_off_test").generic_string(), why);
	SetScriptsAllowed(scriptsWereAllowed);
	EXPECT_FALSE(job.has_value());
	EXPECT_NE(why.find("Allow scripts is off"), std::string::npos);
}

TEST(AnalysisProvidersTests, ClangTidyChecksPerLevel)
{
	const std::string bugs = ClangTidyChecks(AnalysisLevel::Bugs);
	const std::string recommended = ClangTidyChecks(AnalysisLevel::Recommended);
	const std::string full = ClangTidyChecks(AnalysisLevel::Full);
	EXPECT_EQ(bugs.rfind("-*,bugprone-*", 0), 0u);
	EXPECT_EQ(bugs.find("performance-*"), std::string::npos);
	EXPECT_NE(recommended.find("performance-*"), std::string::npos);
	EXPECT_EQ(recommended.find("readability-*"), std::string::npos);
	EXPECT_NE(full.find("readability-*"), std::string::npos);
	EXPECT_NE(full.find("-modernize-use-trailing-return-type"), std::string::npos);
}

TEST(AnalysisProvidersTests, ClangTidyArgumentsShape)
{
	const std::vector<std::string> arguments = ClangTidyArguments(ClCommand(), AnalysisLevel::Bugs, "/tmp/db");
	ASSERT_EQ(arguments.size(), 5u);
	EXPECT_EQ(arguments[0], "--quiet");
	EXPECT_EQ(arguments[1], "-p");
	EXPECT_EQ(arguments[2], "/tmp/db");
	EXPECT_EQ(arguments[3], "--checks=" + ClangTidyChecks(AnalysisLevel::Bugs));
	EXPECT_EQ(arguments[4], "D:/src/app/main.cpp");
}

TEST(AnalysisProvidersTests, OneFileCompileCommandsParsesBack)
{
	FileCommand command;
	command.file = "/src/a.cpp";
	command.directory = "/build";
	command.arguments = { "c++", "-c", "/src/a.cpp" };
	const nlohmann::json parsed = nlohmann::json::parse(OneFileCompileCommands(command));
	ASSERT_TRUE(parsed.is_array());
	ASSERT_EQ(parsed.size(), 1u);
	EXPECT_EQ(parsed[0]["directory"], "/build");
	EXPECT_EQ(parsed[0]["file"], "/src/a.cpp");
	EXPECT_EQ(parsed[0]["arguments"].size(), 3u);
}

TEST(AnalysisProvidersTests, ParseClangTidyPosixAndHelpUri)
{
	const std::string text =
		"/repo/src/a.cpp:12:3: warning: use nullptr [modernize-use-nullptr]\n"
		"/repo/src/a.cpp:12:3: note: expanded here\n"
		"/repo/src/b.cpp:5:1: warning: null dereference [clang-analyzer-core.NullDereference]\n";
	const std::vector<SarifFinding> findings = ParseClangTidyOutput(text, "/repo", "18.1");
	ASSERT_EQ(findings.size(), 2u);
	EXPECT_EQ(findings[0].path, "src/a.cpp");
	EXPECT_EQ(findings[0].line, 12);
	EXPECT_EQ(findings[0].column, 3);
	EXPECT_EQ(findings[0].ruleId, "modernize-use-nullptr");
	EXPECT_EQ(findings[0].level, "warning");
	EXPECT_EQ(findings[0].tool, "clang-tidy");
	EXPECT_EQ(findings[0].toolVersion, "18.1");
	EXPECT_EQ(findings[0].message, "use nullptr");
	EXPECT_EQ(findings[0].helpUri, "https://clang.llvm.org/extra/clang-tidy/checks/modernize/use-nullptr.html");
	EXPECT_TRUE(findings[1].helpUri.empty());
}

TEST(AnalysisProvidersTests, ParseClangTidyWindowsPathErrorAndDedupe)
{
	const std::string text =
		"D:\\Repo\\x\\y.cpp:12:3: warning: first [bugprone-foo]\r\n"
		"D:\\Repo\\x\\y.cpp:12:9: warning: again [bugprone-foo]\r\n"
		"d:\\repo\\x\\y.cpp:20:1: error: unknown type name 'Foo'\r\n";
	const std::vector<SarifFinding> findings = ParseClangTidyOutput(text, "d:/repo", "17");
	ASSERT_EQ(findings.size(), 2u);
	EXPECT_EQ(findings[0].path, "x/y.cpp");
	EXPECT_EQ(findings[1].path, "x/y.cpp");
	EXPECT_EQ(findings[1].ruleId, "clang-diagnostic-error");
	EXPECT_EQ(findings[1].level, "error");
	EXPECT_EQ(findings[1].message, "unknown type name 'Foo'");
}

TEST(AnalysisProvidersTests, CppcheckArgumentsFromCommand)
{
	FileCommand command;
	command.file = "/src/a.cpp";
	command.arguments = { "c++", "-I/inc/one", "-I", "/inc/two", "-DFLAG=1", "-D", "OTHER", "-c", "/src/a.cpp" };
	std::vector<std::string> arguments = CppcheckArguments(command, AnalysisLevel::Recommended, "out.sarif");
	EXPECT_EQ(arguments[0], "--output-format=sarif");
	EXPECT_EQ(arguments[1], "--output-file=out.sarif");
	EXPECT_TRUE(Has(arguments, "-I/inc/one"));
	EXPECT_TRUE(Has(arguments, "-I/inc/two"));
	EXPECT_TRUE(Has(arguments, "-DFLAG=1"));
	EXPECT_TRUE(Has(arguments, "-DOTHER"));
	EXPECT_TRUE(Has(arguments, "--enable=warning,performance,portability"));
	EXPECT_EQ(arguments.back(), "/src/a.cpp");

	FileCommand clCommand = ClCommand();
	arguments = CppcheckArguments(clCommand, AnalysisLevel::Full, "out.sarif");
	EXPECT_TRUE(Has(arguments, "-ID:/src/inc"));
	EXPECT_TRUE(Has(arguments, "-DNDEBUG"));
	EXPECT_TRUE(Has(arguments, "--enable=all"));
	EXPECT_TRUE(Has(arguments, "--suppress=unusedFunction"));

	arguments = CppcheckArguments(command, AnalysisLevel::Bugs, "out.sarif");
	EXPECT_FALSE(Has(arguments, "--enable=all"));
	EXPECT_FALSE(Has(arguments, "--enable=warning,performance,portability"));
}

TEST(AnalysisProvidersTests, CacheKeysDifferPerLevelAndToolSet)
{
	const std::vector<ToolInfo> tools = { FoundTool("clang-tidy", "/usr/bin/clang-tidy", "18"), FoundTool("cmake", "/usr/bin/cmake", "3"),
		FoundTool("cppcheck", "/usr/bin/cppcheck", "2.13") };
	const auto providers = MakeAnalysisProviders(tools, {});
	ASSERT_EQ(providers.size(), 2u);
	EXPECT_EQ(providers[0]->Id(), "clang-tidy");
	EXPECT_EQ(providers[1]->Id(), "cppcheck");
	EXPECT_NE(providers[0]->CacheKey(AnalysisLevel::Bugs), providers[0]->CacheKey(AnalysisLevel::Full));
	EXPECT_NE(providers[0]->CacheKey(AnalysisLevel::Bugs), providers[1]->CacheKey(AnalysisLevel::Bugs));
}

TEST(AnalysisProvidersTests, LevelNames)
{
	EXPECT_EQ(AnalysisLevelName(AnalysisLevel::Bugs), "bugs");
	EXPECT_EQ(AnalysisLevelFrom("full"), AnalysisLevel::Full);
	EXPECT_EQ(AnalysisLevelFrom("bugs"), AnalysisLevel::Bugs);
	EXPECT_EQ(AnalysisLevelFrom("whatever"), AnalysisLevel::Recommended);
}

TEST(AnalysisProvidersTests, RealClangTidyRunFindsNullDereference)
{
#ifdef _WIN32
	GTEST_SKIP() << "Linux only";
#else
	const std::string tidyPath = "/usr/bin/clang-tidy";
	if (!fs::exists(tidyPath))
	{
		GTEST_SKIP() << "clang-tidy is not installed";
	}
	const fs::path folder = fs::temp_directory_path() / "rs_real_tidy_test";
	std::error_code error;
	fs::remove_all(folder, error);
	fs::create_directories(folder);
	const fs::path source = folder / "divide.cpp";
	{
		std::ofstream stream(source);
		stream << "int Divide(int value) { int* pointer = nullptr; return *pointer + value; }\n";
	}
	FileCommand command;
	command.file = source.generic_string();
	command.directory = folder.generic_string();
	command.compiler = "/usr/bin/c++";
	command.arguments = { "/usr/bin/c++", "-std=c++17", "-c", command.file };

	const auto providers = MakeAnalysisProviders({ FoundTool("clang-tidy", tidyPath, "") }, {});
	ASSERT_EQ(providers.size(), 1u);
	std::string why;
	const auto job = providers[0]->BuildJob(command, AnalysisLevel::Bugs, (folder / "scratch").generic_string(), why);
	ASSERT_TRUE(job.has_value()) << why;
	const ProcessResult result = RunProcess(job->program, job->arguments, job->workingDirectory, {}, std::chrono::seconds(60));
	const std::vector<SarifFinding> findings = providers[0]->ReadOutput(result.output, "", folder.generic_string());
	bool foundCoreFinding = false;
	for (const SarifFinding& finding : findings)
	{
		foundCoreFinding = foundCoreFinding || finding.ruleId.rfind("clang-analyzer-core", 0) == 0;
	}
	EXPECT_TRUE(foundCoreFinding) << result.output << result.errors;
	fs::remove_all(folder, error);
#endif
}
