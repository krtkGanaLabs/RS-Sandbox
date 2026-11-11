#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelBaseline.h"
#include "RedSquirrelTaskHub.h"

using namespace redsquirrel;

namespace
{
	class BaselineTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("rs_baseline_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "src");
		}
		void TearDown() override { std::filesystem::remove_all(folder); }

		void Write(const std::string& relPath, const std::string& text)
		{
			std::filesystem::create_directories((folder / relPath).parent_path());
			std::ofstream(folder / relPath, std::ios::binary) << text;
		}

		StaticRun Run(const std::vector<std::string>& files)
		{
			StaticOptions options;
			options.checks = { "empty-catch", "catch-all", "goto", "todo" };
			StaticRun run = RunStaticChecks(folder.string(), files, options);
			run.scope = "Repository demo";
			return run;
		}

		std::filesystem::path folder;
	};

	const char* kOld = "void Load()\n{\n\ttry { Read(); } catch (...) { }\n}\n";
}

TEST_F(BaselineTest, AMovedLineStaysUnchanged)
{
	Write("src/a.cpp", kOld);
	const StaticRun first = Run({ "src/a.cpp" });
	ASSERT_EQ(first.findings.size(), 2u);   // catch-all and empty-catch on the same line
	const Baseline baseline = MakeBaseline(first, "demo", "master");
	EXPECT_EQ(baseline.entries.size(), 2u);

	// Lines added above and the line re-indented: the same finding, somewhere else.
	Write("src/a.cpp", "// A new comment\n// and another\nvoid Other() {}\n\nvoid Load()\n{\n    try { Read(); }   catch (...) { }\n}\n");
	const StaticRun second = Run({ "src/a.cpp" });
	ASSERT_EQ(second.findings.size(), 2u);
	EXPECT_NE(second.findings[0].line, first.findings[0].line);
	const BaselineComparison comparison = CompareToBaseline(baseline, second);
	EXPECT_EQ(comparison.unchanged.size(), 2u);
	EXPECT_TRUE(comparison.added.empty());
	EXPECT_TRUE(comparison.fixed.empty());
	EXPECT_EQ(comparison.Summary(), "0 new, 0 fixed, 2 unchanged vs baseline");
}

TEST_F(BaselineTest, NewAndFixedFindingsAreTold)
{
	Write("src/a.cpp", kOld);
	Write("src/b.cpp", "void F() { goto end; end:; }\n");
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp", "src/b.cpp" }), "demo", "master");
	ASSERT_EQ(baseline.entries.size(), 3u);

	Write("src/a.cpp", "void Load()\n{\n\ttry { Read(); } catch (const Error& error) { Log(error); }\n}\n");   // fixed
	Write("src/c.cpp", "void G() { try { Go(); } catch (...) { } }\n");                                         // new file, new findings
	const StaticRun now = Run({ "src/a.cpp", "src/b.cpp", "src/c.cpp" });
	const BaselineComparison comparison = CompareToBaseline(baseline, now);
	EXPECT_EQ(comparison.fixed.size(), 2u);
	EXPECT_EQ(comparison.unchanged.size(), 1u);   // the goto in b.cpp
	EXPECT_EQ(comparison.unchanged[0].finding.check, "goto");
	ASSERT_EQ(comparison.added.size(), 2u);
	EXPECT_EQ(comparison.added[0].finding.path, "src/c.cpp");
	EXPECT_FALSE(comparison.added[0].key.empty());
}

TEST_F(BaselineTest, ChangingTheFlaggedLineIsANewFindingAndTheOldOneIsFixed)
{
	Write("src/a.cpp", "void F() { goto one; one:; }\n");
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp" }), "demo", "master");
	Write("src/a.cpp", "void F() { goto two; two:; }\n");
	const BaselineComparison comparison = CompareToBaseline(baseline, Run({ "src/a.cpp" }));
	EXPECT_EQ(comparison.added.size(), 1u);
	EXPECT_EQ(comparison.fixed.size(), 1u);
}

TEST_F(BaselineTest, IdenticalLinesAreCountedNotMerged)
{
	Write("src/a.cpp", "void F()\n{\n\tgoto x;\n\tgoto x;\n\tx:;\n}\n");
	const StaticRun run = Run({ "src/a.cpp" });
	ASSERT_EQ(run.findings.size(), 2u);
	const std::vector<std::string> keys = FindingKeys(folder.string(), run.findings);
	EXPECT_NE(keys[0], keys[1]);
	const Baseline baseline = MakeBaseline(run, "demo", "master");
	Write("src/a.cpp", "void F()\n{\n\tgoto x;\n\tgoto x;\n\tgoto x;\n\tx:;\n}\n");   // one more of the same
	const BaselineComparison comparison = CompareToBaseline(baseline, Run({ "src/a.cpp" }));
	EXPECT_EQ(comparison.unchanged.size(), 2u);
	EXPECT_EQ(comparison.added.size(), 1u);
}

TEST_F(BaselineTest, ChecksThatDidNotRunAndFilesNotScannedAreNeverFixed)
{
	Write("src/a.cpp", "void F() { goto end; end:; } // TODO later\n");
	Write("src/b.cpp", "void G() { goto end; end:; }\n");
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp", "src/b.cpp" }), "demo", "master");
	ASSERT_EQ(baseline.entries.size(), 3u);

	StaticOptions options;
	options.checks = { "goto" };   // not the todo check
	const StaticRun narrower = RunStaticChecks(folder.string(), { "src/a.cpp" }, options);
	const std::vector<std::string> scanned = { "src/a.cpp" };
	const BaselineComparison comparison = CompareToBaseline(baseline, narrower, &scanned);
	EXPECT_TRUE(comparison.fixed.empty());   // todo did not run, b.cpp was not looked at
	EXPECT_EQ(comparison.unchanged.size(), 1u);
}

TEST_F(BaselineTest, FileWideFindingsIgnoreTheFirstLine)
{
	StaticFinding finding{ "large-file", "src/a.cpp", 1, 1, "", "src/a.cpp has 2000 lines (limit 1500)." };
	Write("src/a.cpp", "#include <a>\nint x;\n");
	const std::vector<std::string> before = FindingKeys(folder.string(), { finding });
	Write("src/a.cpp", "#include <b>\n#include <a>\nint x;\n");
	EXPECT_EQ(FindingKeys(folder.string(), { finding }), before);
}

TEST_F(BaselineTest, TheBaselineIsKeptPerBranchAndReadBack)
{
	Write("src/a.cpp", kOld);
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp" }), "demo", "story/1145", "abc123");
	const std::filesystem::path reports = folder / "Reports" / "demo";
	const std::filesystem::path master = BaselineFile(reports, "master");
	const std::filesystem::path story = BaselineFile(reports, "story/1145");
	EXPECT_NE(master, story);
	EXPECT_EQ(story.parent_path().filename(), "baseline");   // not among the reports
	EXPECT_NE(BaselineFile(reports, "a/b"), BaselineFile(reports, "a_b"));
	std::string error;
	ASSERT_TRUE(SaveBaseline(story, baseline, error)) << error;
	EXPECT_FALSE(LoadBaseline(master).has_value());
	const std::optional<Baseline> loaded = LoadBaseline(story);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->branch, "story/1145");
	EXPECT_EQ(loaded->commit, "abc123");
	EXPECT_EQ(loaded->checks, baseline.checks);
	ASSERT_EQ(loaded->entries.size(), baseline.entries.size());
	EXPECT_EQ(loaded->entries[0].key, baseline.entries[0].key);
	EXPECT_EQ(CompareToBaseline(*loaded, Run({ "src/a.cpp" })).unchanged.size(), 2u);
	std::ofstream(master, std::ios::binary) << "{ broken";
	EXPECT_FALSE(LoadBaseline(master).has_value());
}

TEST_F(BaselineTest, ARenamedFileKeepsItsFindings)
{
	Write("src/a.cpp", kOld);
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp" }), "demo", "master");
	ASSERT_EQ(baseline.entries.size(), 2u);

	// The same code under another name and folder: unchanged, not all new and all fixed.
	std::filesystem::remove(folder / "src/a.cpp");
	Write("lib/loader.cpp", kOld);
	const StaticRun moved = Run({ "lib/loader.cpp" });
	const std::vector<std::string> scanned = { "lib/loader.cpp", "src/a.cpp" };
	const BaselineComparison comparison = CompareToBaseline(baseline, moved, &scanned);
	EXPECT_EQ(comparison.unchanged.size(), 2u);
	EXPECT_TRUE(comparison.added.empty());
	EXPECT_TRUE(comparison.fixed.empty());
}

TEST_F(BaselineTest, KeysTakenAtRunTimeSurviveALaterEdit)
{
	Write("src/a.cpp", kOld);
	StaticRun run = Run({ "src/a.cpp" });
	run.findingKeys = FindingKeys(run.root, run.findings);   // as StartStaticChecksTask does
	const std::vector<std::string> keys = run.findingKeys;
	Write("src/a.cpp", "// edited after the run\n");      // the working tree moves on before the save
	const Baseline baseline = MakeBaseline(run, "demo", "master");
	ASSERT_EQ(baseline.entries.size(), keys.size());
	for (std::size_t index = 0; index < keys.size(); ++index)
		EXPECT_EQ(baseline.entries[index].key, keys[index]);
}

TEST_F(BaselineTest, AnAmbiguousMoveStaysNewAndFixed)
{
	// Two files with the same finding renamed at once: the pairing is not unique, so it is not guessed.
	Write("src/a.cpp", "void F() { goto end; end:; }\n");
	Write("src/b.cpp", "void F() { goto end; end:; }\n");
	const Baseline baseline = MakeBaseline(Run({ "src/a.cpp", "src/b.cpp" }), "demo", "master");
	ASSERT_EQ(baseline.entries.size(), 2u);
	std::filesystem::remove(folder / "src/a.cpp");
	std::filesystem::remove(folder / "src/b.cpp");
	Write("src/c.cpp", "void F() { goto end; end:; }\n");
	Write("src/d.cpp", "void F() { goto end; end:; }\n");
	const BaselineComparison comparison = CompareToBaseline(baseline, Run({ "src/c.cpp", "src/d.cpp" }));
	EXPECT_EQ(comparison.added.size(), 2u);
	EXPECT_EQ(comparison.fixed.size(), 2u);
	EXPECT_TRUE(comparison.unchanged.empty());
}

TEST_F(BaselineTest, AChecksTaskListsItsFilesAndKeysTheFindings)
{
	Write("src/a.cpp", kOld);
	TaskHub hub;
	StaticOptions options;
	options.checks = { "empty-catch", "catch-all" };
	bool listedInTask = false;
	StaticRun result;
	StartStaticChecksTask(hub, "checks", folder.string(), [&listedInTask] { listedInTask = true; return std::vector<std::string>{ "src/a.cpp" }; },
		options, [&result](StaticRun run) { result = std::move(run); });
	ASSERT_TRUE(hub.WaitForIdle(20.0));
	EXPECT_TRUE(listedInTask);
	ASSERT_EQ(result.findings.size(), 2u);
	ASSERT_EQ(result.findingKeys.size(), 2u);   // taken when the run read the file
	EXPECT_EQ(result.findingKeys, FindingKeys(folder.string(), result.findings));
}
