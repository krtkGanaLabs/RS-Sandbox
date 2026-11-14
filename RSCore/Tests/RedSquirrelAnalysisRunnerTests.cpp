#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelAnalysisRunner.h"

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;

	// Parses "path:line:rule" lines.
	class FakeProvider : public AnalysisProvider
	{
	public:
		std::string Id() const override { return "fake"; }
		std::string Name() const override { return "Fake Analyser"; }
		const ToolInfo& Tool() const override { return tool; }
		std::string CacheKey(AnalysisLevel level) const override { return "fake-1-" + AnalysisLevelName(level); }
		std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel, const std::string&, std::string&) const override
		{
			AnalysisJob job;
			job.program = "fake";
			job.arguments = { command.file };
			return job;
		}
		std::vector<SarifFinding> ReadOutput(const std::string& stdoutText, const std::string&, const std::string&) const override
		{
			std::vector<SarifFinding> findings;
			std::istringstream lines(stdoutText);
			std::string line;
			while (std::getline(lines, line))
			{
				const size_t first = line.find(':');
				const size_t second = line.find(':', first + 1);
				if (first == std::string::npos || second == std::string::npos)
				{
					continue;
				}
				SarifFinding finding;
				finding.tool = "fake";
				finding.path = line.substr(0, first);
				finding.line = std::stoi(line.substr(first + 1, second - first - 1));
				finding.ruleId = line.substr(second + 1);
				finding.level = "warning";
				finding.message = "message " + finding.ruleId;
				findings.push_back(finding);
			}
			return findings;
		}
		ToolInfo tool;
	};

	class AnalysisRunnerTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			root = (fs::temp_directory_path() / ("rs_analysis_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
				::testing::UnitTest::GetInstance()->current_test_info()->name())).generic_string();
			fs::remove_all(root);
			fs::create_directories(root + "/src");
			for (const char* name : { "a.cpp", "b.cpp", "c.cpp", "d.cpp" })
			{
				Write(std::string("src/") + name, std::string("int ") + name + ";\n");
				FileCommand command;
				command.file = root + "/src/" + name;
				command.arguments = { "c++", command.file };
				db.commands.push_back(command);
			}
			Write("src/x.h", "#pragma once\n");
			request.root = root;
			request.files = { "src/d.cpp", "src/a.cpp", "src/c.cpp", "src/b.cpp" };
			request.db = &db;
			request.jobs = 1;
			providers = { &provider };
		}
		void TearDown() override { fs::remove_all(root); }

		void Write(const std::string& relative, const std::string& text)
		{
			std::ofstream(root + "/" + relative, std::ios::binary) << text;
		}

		JobRunner Runner()
		{
			return [this](const AnalysisJob& job, std::chrono::seconds)
			{
				++calls;
				ProcessResult result;
				result.exitCode = 1;   // a non-zero exit with findings is normal
				if (timeOut)
				{
					result.timedOut = true;
					return result;
				}
				const std::string absolute = job.arguments.at(0);
				const std::string relative = absolute.substr(root.size() + 1);
				result.output = relative + ":7:R2\n" + relative + ":3:R1\n";
				if (afterFirstCall)
				{
					afterFirstCall();
				}
				return result;
			};
		}

		std::string root;
		CompileDb db;
		FakeProvider provider;
		std::vector<const AnalysisProvider*> providers;
		AnalysisRequest request;
		std::atomic<int> calls{ 0 };
		bool timeOut = false;
		std::function<void()> afterFirstCall;
	};
}

TEST_F(AnalysisRunnerTest, RunsAllFilesAndSortsFindings)
{
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, Runner());
	EXPECT_EQ(calls.load(), 4);
	ASSERT_EQ(outcome.findings.size(), 8u);
	EXPECT_EQ(outcome.findings.front().path, "src/a.cpp");
	EXPECT_EQ(outcome.findings.front().line, 3);
	EXPECT_EQ(outcome.findings.front().check, "fake:R1");
	EXPECT_EQ(outcome.findings.back().path, "src/d.cpp");
	EXPECT_EQ(outcome.findings.back().line, 7);
	ASSERT_EQ(outcome.tools.size(), 1u);
	EXPECT_EQ(outcome.tools[0].files, 4);
	EXPECT_EQ(outcome.tools[0].findings, 8);
	EXPECT_FALSE(outcome.cancelled);
}

TEST_F(AnalysisRunnerTest, ParallelGivesTheSameResult)
{
	const AnalysisOutcome single = RunAnalysis(request, providers, nullptr, Runner());
	request.jobs = 3;
	const AnalysisOutcome parallel = RunAnalysis(request, providers, nullptr, Runner());
	ASSERT_EQ(single.findings.size(), parallel.findings.size());
	for (size_t index = 0; index < single.findings.size(); ++index)
	{
		EXPECT_EQ(single.findings[index].path, parallel.findings[index].path);
		EXPECT_EQ(single.findings[index].line, parallel.findings[index].line);
		EXPECT_EQ(single.findings[index].check, parallel.findings[index].check);
	}
}

TEST_F(AnalysisRunnerTest, SecondRunComesFromTheCache)
{
	const auto cache = AnalysisCache::InMemory();
	const AnalysisOutcome first = RunAnalysis(request, providers, cache.get(), Runner());
	EXPECT_EQ(calls.load(), 4);
	const AnalysisOutcome second = RunAnalysis(request, providers, cache.get(), Runner());
	EXPECT_EQ(calls.load(), 4);
	EXPECT_EQ(second.tools[0].cached, 4);
	EXPECT_EQ(second.findings.size(), first.findings.size());
}

TEST_F(AnalysisRunnerTest, ChangedContentMissesTheCache)
{
	const auto cache = AnalysisCache::InMemory();
	RunAnalysis(request, providers, cache.get(), Runner());
	Write("src/b.cpp", "int changed;\n");
	const AnalysisOutcome again = RunAnalysis(request, providers, cache.get(), Runner());
	EXPECT_EQ(calls.load(), 5);
	EXPECT_EQ(again.tools[0].cached, 3);
}

TEST_F(AnalysisRunnerTest, CacheWorksOverTheDatabase)
{
	Database database(fs::path(root) / "cache.db");
	AnalysisCache cache(database);
	RunAnalysis(request, providers, &cache, Runner());
	RunAnalysis(request, providers, &cache, Runner());
	EXPECT_EQ(calls.load(), 4);
	cache.Clear();
	RunAnalysis(request, providers, &cache, Runner());
	EXPECT_EQ(calls.load(), 8);
}

TEST_F(AnalysisRunnerTest, CachePutAndGetRoundTrip)
{
	Database database(fs::path(root) / "cache.db");
	AnalysisCache cache(database);
	EXPECT_FALSE(cache.Get("k").has_value());
	SarifFinding finding;
	finding.ruleId = "R9";
	finding.path = "src/a.cpp";
	finding.line = 12;
	finding.message = "quote \" and\nnewline";
	cache.Put("k", { finding });
	const auto read = cache.Get("k");
	ASSERT_TRUE(read.has_value());
	ASSERT_EQ(read->size(), 1u);
	EXPECT_EQ((*read)[0].message, finding.message);
	EXPECT_EQ((*read)[0].line, 12);
}

TEST_F(AnalysisRunnerTest, HeaderIsSkippedWithAReason)
{
	request.files.push_back("src/x.h");
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, Runner());
	EXPECT_EQ(calls.load(), 4);
	ASSERT_EQ(outcome.tools[0].skipped.size(), 1u);
	EXPECT_EQ(outcome.tools[0].skipped[0], "src/x.h: no compile command (a header is checked through the files that include it)");
}

TEST_F(AnalysisRunnerTest, ChangedLinesKeepOnlyTheirFindings)
{
	request.changedLines["src/a.cpp"] = { { 1, 5 } };
	request.changedLines["src/b.cpp"] = { { 7, 7 } };
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, Runner());
	ASSERT_EQ(outcome.findings.size(), 2u);
	EXPECT_EQ(outcome.findings[0].path, "src/a.cpp");
	EXPECT_EQ(outcome.findings[0].line, 3);
	EXPECT_EQ(outcome.findings[1].path, "src/b.cpp");
	EXPECT_EQ(outcome.findings[1].line, 7);
}

TEST_F(AnalysisRunnerTest, CancelStopsEarly)
{
	std::atomic<bool> stop{ false };
	afterFirstCall = [&stop] { stop = true; };
	request.cancelled = [&stop] { return stop.load(); };
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, Runner());
	EXPECT_TRUE(outcome.cancelled);
	EXPECT_LT(calls.load(), 4);
}

TEST_F(AnalysisRunnerTest, TimeoutCountsAsFailedAndIsNotCached)
{
	const auto cache = AnalysisCache::InMemory();
	timeOut = true;
	const AnalysisOutcome outcome = RunAnalysis(request, providers, cache.get(), Runner());
	EXPECT_EQ(outcome.tools[0].failed, 4);
	EXPECT_TRUE(outcome.findings.empty());
	timeOut = false;
	const AnalysisOutcome again = RunAnalysis(request, providers, cache.get(), Runner());
	EXPECT_EQ(again.tools[0].cached, 0);
	EXPECT_EQ(again.findings.size(), 8u);
}

TEST_F(AnalysisRunnerTest, ProgressReachesTheTotal)
{
	int lastDone = 0;
	int lastTotal = 0;
	request.progress = [&](int done, int total) { lastDone = done; lastTotal = total; };
	RunAnalysis(request, providers, nullptr, Runner());
	EXPECT_EQ(lastDone, 4);
	EXPECT_EQ(lastTotal, 4);
}

TEST_F(AnalysisRunnerTest, MergeNamesTheChecks)
{
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, Runner());
	StaticRun run;
	MergeAnalysisIntoRun(run, outcome, providers);
	MergeAnalysisIntoRun(run, AnalysisOutcome(), providers);
	EXPECT_EQ(run.findings.size(), 8u);
	EXPECT_EQ(std::count(run.checks.begin(), run.checks.end(), "fake:*"), 1);
	const StaticCheck* check = FindStaticCheck("fake:R1");
	ASSERT_NE(check, nullptr);
	EXPECT_EQ(check->name, "R1");
	EXPECT_EQ(check->category, "Fake Analyser");
	EXPECT_EQ(run.checkInfo.size(), 2u);
}

// Remove this block once RedSquirrelAnalysisProviders.cpp defines AnalysisLevelName.

TEST_F(AnalysisRunnerTest, ACompileErrorFailsTheFileAndCompilerWarningsAreLeftOut)
{
	JobRunner runner = [this](const AnalysisJob& job, std::chrono::seconds)
	{
		ProcessResult result;
		result.exitCode = 1;
		const std::string relative = job.arguments.at(0).substr(root.size() + 1);
		if (relative == "src/a.cpp")
			result.output = relative + ":1:clang-diagnostic-error\n" + relative + ":4:R1\n";
		else
			result.output = relative + ":2:C4100\n" + relative + ":3:C6011\n";
		return result;
	};
	const AnalysisOutcome outcome = RunAnalysis(request, providers, nullptr, runner);
	EXPECT_EQ(outcome.tools[0].failed, 1);
	ASSERT_EQ(outcome.tools[0].skipped.size(), 1u);
	EXPECT_EQ(outcome.tools[0].skipped[0], "src/a.cpp: could not be compiled with these flags: message clang-diagnostic-error");
	ASSERT_EQ(outcome.findings.size(), 3u);   // C6011 in b, c and d; no C4100, nothing from a
	for (const StaticFinding& finding : outcome.findings)
		EXPECT_EQ(finding.check, "fake:C6011");
}

TEST(AnalysisRunner, MergeShowsRulesByName)
{
	AnalysisOutcome outcome;
	outcome.findings.emplace_back("msvc:C6011", "a.cpp", 1, 1, std::string(), "m", "warning");
	outcome.findings.emplace_back("clang-tidy:bugprone-use-after-move", "a.cpp", 2, 2, std::string(), "m", "warning");
	outcome.findings.emplace_back("cppcheck:nullPointer", "a.cpp", 3, 3, std::string(), "m", "warning");
	outcome.findings.emplace_back("msvc:C9999", "a.cpp", 4, 4, std::string(), "m", "warning");
	StaticRun run;
	MergeAnalysisIntoRun(run, outcome, {});
	ASSERT_EQ(run.checkInfo.size(), 4u);
	EXPECT_EQ(run.checkInfo[0].name, "Dereferencing NULL pointer (C6011)");
	EXPECT_EQ(run.checkInfo[1].name, "Use after move (bugprone-use-after-move)");
	EXPECT_EQ(run.checkInfo[2].name, "nullPointer");
	EXPECT_EQ(run.checkInfo[3].name, "C9999");
}
