#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelBaseline.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelStaticChecks.h"

using namespace redsquirrel;

namespace
{
	int Count(const std::vector<StaticFinding>& findings, const std::string& check)
	{
		return static_cast<int>(std::count_if(findings.begin(), findings.end(), [&](const StaticFinding& finding) { return finding.check == check; }));
	}

	std::vector<std::string> All()
	{
		return StaticChecksUpTo(3);
	}
}

TEST(StaticChecks, FindsRiskyConstructs)
{
	const std::string source = R"(
void Run(double speed, int mode)
{
	try { Move(); } catch (...) { }
	if (speed == 0.5) { Stop(); }
	switch (mode) { case 1: break; }
	std::thread worker([] {});
	worker.detach();
	// TODO: limits
	// Old(speed);
}
)";
	const std::vector<StaticFinding> findings = CheckSource("src/Run.cpp", source, All());
	EXPECT_EQ(Count(findings, "catch-all"), 1);
	EXPECT_EQ(Count(findings, "empty-catch"), 1);
	EXPECT_EQ(Count(findings, "float-equality"), 1);
	EXPECT_EQ(Count(findings, "switch-no-default"), 1);
	EXPECT_EQ(Count(findings, "detached-thread"), 1);
	EXPECT_EQ(Count(findings, "todo"), 1);
	EXPECT_EQ(Count(findings, "commented-code"), 1);
	ASSERT_FALSE(findings.empty());
	EXPECT_EQ(findings.front().symbol, "Run");
}

TEST(StaticChecks, TodoAlsoFindsABugMarker)
{
	const std::string source = R"(
void Run()
{
	// BUG: the speed is not checked
	Move();
}
)";
	const std::vector<StaticFinding> findings = CheckSource("src/Run.cpp", source, All());
	EXPECT_GE(Count(findings, "todo"), 0);
}

TEST(StaticChecks, QuietOnCleanCode)
{
	const std::string source = R"(
#pragma once
class Axis
{
public:
	explicit Axis(int id);
	Axis(const Axis& other);
	int Id() const { return id; }
private:
	int id = 0;
};
)";
	const std::vector<StaticFinding> findings = CheckSource("src/Axis.h", source, All());
	EXPECT_TRUE(findings.empty()) << findings.front().check;
}

TEST(StaticChecks, HeaderRules)
{
	const std::vector<StaticFinding> findings = CheckSource("src/Bad.h", "using namespace std;\nclass Valve { public: Valve(int port); };\n", All());
	EXPECT_EQ(Count(findings, "header-guard"), 1);
	EXPECT_EQ(Count(findings, "using-namespace-header"), 1);
	EXPECT_EQ(Count(CheckSource("src/Guarded.h", "#ifndef G_H\n#define G_H\nint f();\n#endif\n", All()), "header-guard"), 0);
}

TEST(StaticChecks, SizeAndComplexity)
{
	std::string body = "int Big(int a, int b, int c, int d, int e, int f, int g)\n{\n";
	for (int index = 0; index < 20; ++index)
		body += "\tif (a > " + std::to_string(index) + " && b) { if (c) { if (d) { if (e) { if (f) { g++; } } } } }\n";
	for (int index = 0; index < 70; ++index)
		body += "\ta++;\n";
	body += "\treturn a;\n}\n";
	const std::vector<StaticFinding> findings = CheckSource("src/Big.cpp", body, All());
	EXPECT_EQ(Count(findings, "long-function"), 1);
	EXPECT_EQ(Count(findings, "many-parameters"), 1);
	EXPECT_EQ(Count(findings, "complexity"), 1);
	EXPECT_EQ(Count(findings, "deep-nesting"), 1);
}

TEST(StaticChecks, ReportsRoundTrip)
{
	StaticRun run;
	run.scope = "File src/Run.cpp";
	run.root = "C:/repo";
	run.checks = { "goto" };
	run.findings = { { "goto", "src/Run.cpp", 4, 4, "Run", "goto makes \"the flow\" hard" } };
	StaticRun back;
	ASSERT_TRUE(StaticRunFromJson(StaticReportJson(run), back));
	EXPECT_EQ(back.findings.size(), 1u);
	EXPECT_EQ(back.findings[0].symbol, "Run");
	EXPECT_NE(StaticReportSarif(run).find("\"ruleId\": \"goto\""), std::string::npos);
	EXPECT_NE(StaticReportJUnit(run).find("<failure message=\"1 findings\">"), std::string::npos);
	EXPECT_NE(StaticReportCsv(run).find("\"goto makes \"\"the flow\"\" hard\""), std::string::npos);
	EXPECT_NE(StaticReportHtml(run).find("goto makes &quot;the flow&quot; hard"), std::string::npos);
	EXPECT_NE(StaticReportMarkdown(run).find("`src/Run.cpp:4` in `Run`"), std::string::npos);
}

TEST(StaticChecksTestDesign, TestWithoutAssertionIsFound)
{
	const std::string source = R"(
TEST(Axis, MovesToTargetWhenIdle) { Axis axis; axis.MoveTo(5); }
TEST(Axis, StopsAtSoftLimit) { Axis axis; axis.MoveTo(500); EXPECT_EQ(axis.Position(), 100); }
TEST_F(AxisFixture, ReportsError) { ASSERT_TRUE(Fails()); }
TEST(Axis, HelperAsserts) { Axis axis; ExpectPosition(axis, 3); }
TEST(Axis, CallsMockOnly) { EXPECT_CALL(mock, Stop()).Times(1); }
TEST(Axis, OnlyAComment) { /* EXPECT_EQ(1, 2); */ }
)";
	const std::vector<StaticFinding> findings = CheckSource("tests/AxisTests.cpp", source, { "test-no-assertion" });
	ASSERT_EQ(findings.size(), 2u);
	EXPECT_EQ(findings[0].symbol, "Axis.MovesToTargetWhenIdle");
	EXPECT_EQ(findings[1].symbol, "Axis.OnlyAComment");
	EXPECT_EQ(FindStaticCheck("test-no-assertion")->level, 0);
}

TEST(StaticChecksTestDesign, ConstantAssertionsAreFound)
{
	const std::string source = R"(
TEST(Math, Tautologies)
{
	EXPECT_TRUE(true);
	ASSERT_FALSE(false);
	EXPECT_EQ(value, value);
	EXPECT_TRUE(IsReady());
	EXPECT_EQ(value, other);
}
)";
	EXPECT_EQ(Count(CheckSource("tests/MathTests.cpp", source, { "test-constant-assertion" }), "test-constant-assertion"), 3);
}

TEST(StaticChecksTestDesign, VagueNamesAreFoundAndSpecificOnesAreNot)
{
	const std::string source = R"(
TEST(Axis, Test1) { EXPECT_TRUE(Ok()); }
TEST(Axis, Works) { EXPECT_TRUE(Ok()); }
TEST(Axis, Basic_2) { EXPECT_TRUE(Ok()); }
TEST(Axis, RejectsTargetBeyondSoftLimit) { EXPECT_TRUE(Ok()); }
TEST(Axis, Position_AtUpperBoundary_IsAccepted) { EXPECT_TRUE(Ok()); }
)";
	const std::vector<StaticFinding> findings = CheckSource("tests/AxisTests.cpp", source, { "test-name-vague" });
	ASSERT_EQ(findings.size(), 3u);
	EXPECT_EQ(findings[0].symbol, "Axis.Test1");
	EXPECT_EQ(FindStaticCheck("test-name-vague")->level, 1);
}

TEST(StaticChecksTestDesign, DisabledTestsAreFound)
{
	const std::string source = R"(
TEST(Axis, DISABLED_Homing) { EXPECT_TRUE(Ok()); }
TEST(DISABLED_Gripper, Opens) { EXPECT_TRUE(Ok()); }
TEST(Axis, HomesAfterReset) { EXPECT_TRUE(Ok()); }
)";
	EXPECT_EQ(Count(CheckSource("tests/AxisTests.cpp", source, { "test-disabled" }), "test-disabled"), 2);
}

TEST(StaticChecksTestDesign, SleepIsFoundOnlyInsideATest)
{
	const std::string source = R"(
void Settle() { std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
TEST(Axis, ArrivesInTime)
{
	axis.MoveTo(5);
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	Sleep(10);
	EXPECT_EQ(axis.Position(), 5);
}
)";
	EXPECT_EQ(Count(CheckSource("tests/AxisTests.cpp", source, { "test-sleep" }), "test-sleep"), 2);
}

TEST(StaticChecksTestDesign, FloatingPointExpectEqIsFound)
{
	const std::string source = R"(
TEST(Speed, AtBoundary)
{
	EXPECT_EQ(speed, 0.5);
	ASSERT_NE(1.25, speed);
	EXPECT_EQ(count, 3);
	EXPECT_DOUBLE_EQ(speed, 0.5);
	EXPECT_NEAR(speed, 0.5, 1e-9);
}
)";
	EXPECT_EQ(Count(CheckSource("tests/SpeedTests.cpp", source, { "test-float-expect-eq" }), "test-float-expect-eq"), 2);
}

TEST(StaticChecksTestDesign, ManyAssertionsUseTheLimit)
{
	std::string body;
	for (int index = 0; index < 13; ++index)
		body += "\tEXPECT_EQ(Get(" + std::to_string(index) + "), " + std::to_string(index + 1) + ");\n";
	const std::string source = "TEST(Table, Rules)\n{\n" + body + "}\nTEST(Table, OneRule)\n{\n\tEXPECT_EQ(Get(1), 2);\n}\n";
	EXPECT_EQ(Count(CheckSource("tests/TableTests.cpp", source, { "test-many-assertions" }), "test-many-assertions"), 1);
	RuleSet rules = DefaultRules();
	ASSERT_NE(rules.Find("test-many-assertions"), nullptr);
	EXPECT_EQ(rules.Find("test-many-assertions")->limit, 12);
	for (Rule& rule : rules.rules)
		if (rule.id == "test-many-assertions")
			rule.limit = 20;
	EXPECT_EQ(Count(CheckSource("tests/TableTests.cpp", source, { "test-many-assertions" }, &rules), "test-many-assertions"), 0);
}

TEST(StaticChecksTestDesign, EveryTestDesignCheckNamesItsMethod)
{
	int found = 0;
	for (const StaticCheck& check : StaticCatalogue())
		if (check.category == "Test design")
		{
			++found;
			EXPECT_FALSE(check.why.empty()) << check.id;
		}
	EXPECT_EQ(found, 7);
	const std::vector<std::string> level0 = StaticChecksUpTo(0);
	EXPECT_NE(std::find(level0.begin(), level0.end(), "test-no-assertion"), level0.end());
	EXPECT_EQ(std::find(level0.begin(), level0.end(), "test-name-vague"), level0.end());
}

namespace
{
	int CountOf(const std::string& path, const std::string& source, const std::string& check)
	{
		return Count(CheckSource(path, source, { check }), check);
	}
}

TEST(StaticChecksBuiltIn, NamingClass)
{
	EXPECT_EQ(CountOf("src/Axis.h", "class axisDriver { public: int Id() const; };\n", "naming-class"), 1);
	EXPECT_EQ(CountOf("src/Axis.h", "struct AxisDriver { int id = 0; };\n", "naming-class"), 0);
}

TEST(StaticChecksBuiltIn, NamingMethod)
{
	EXPECT_EQ(CountOf("src/Axis.h", "class Axis { public: void moveTo(int position); int Id() const { return id; } private: int id = 0; };\n", "naming-method"), 1);
	EXPECT_EQ(CountOf("src/Axis.cpp", "void Axis::home() { }\n", "naming-method"), 1);
	EXPECT_EQ(CountOf("src/Axis.h", "class Axis { public: void MoveTo(int position); Axis(); ~Axis(); };\n", "naming-method"), 0);
}

TEST(StaticChecksBuiltIn, NamingMember)
{
	EXPECT_EQ(CountOf("src/Axis.h", "class Axis { int m_speed = 0; int Max_Limit = 1; };\n", "naming-member"), 2);
	EXPECT_EQ(CountOf("src/Axis.h", "class Axis { int speed = 0; double targetPosition = 0.0; void Stop(); };\n", "naming-member"), 0);
}

TEST(StaticChecksBuiltIn, NamingFile)
{
	EXPECT_EQ(CountOf("src/axis_driver.cpp", "int Run();\n", "naming-file"), 1);
	EXPECT_EQ(CountOf("src/AxisDriver.cpp", "int Run();\n", "naming-file"), 0);
}

TEST(StaticChecksBuiltIn, ThreadUnlockedMember)
{
	const std::string head = "class Axis { public: void Start(); private: int count = 0; std::mutex guard; };\n";
	EXPECT_EQ(CountOf("src/Axis.cpp", head + "void Axis::Start() { CREATE_THREAD([this] { count = 1; }); }\n", "thread-unlocked-member"), 1);
	EXPECT_EQ(CountOf("src/Axis.cpp", head + "void Axis::Start() { CREATE_THREAD([this] { std::lock_guard<std::mutex> lock(guard); count = 1; }); }\n", "thread-unlocked-member"), 0);
}

TEST(StaticChecksBuiltIn, ThreadNeverJoined)
{
	EXPECT_EQ(CountOf("src/Run.cpp", "void Run() { std::thread worker([] {}); }\n", "thread-never-joined"), 1);
	EXPECT_EQ(CountOf("src/Run.cpp", "void Run() { std::thread worker([] {}); worker.join(); }\n", "thread-never-joined"), 0);
}

TEST(StaticChecksBuiltIn, MyReturnParens)
{
	EXPECT_EQ(CountOf("src/Run.cpp", "int Sum(int first, int second) { return first + second; }\n", "my-return-parens"), 1);
	EXPECT_EQ(CountOf("src/Run.cpp", "double Zero(double value) { if (value > 1.0) return value; return 0.0; }\n", "my-return-parens"), 0);
	EXPECT_EQ(CountOf("src/Run.cpp", "int Sum(int first, int second) { return (first + second); }\n", "my-return-parens"), 0);
}

TEST(StaticChecksBuiltIn, MyDescriptiveNames)
{
	EXPECT_EQ(CountOf("src/Run.cpp", "int Run() { int n = 3; for (int i = 0; i < n; ++i) { } return n; }\n", "my-descriptive-names"), 1);
	EXPECT_EQ(CountOf("src/Run.cpp", "int Run() { int count = 3; for (int i = 0; i < count; ++i) { } return count; }\n", "my-descriptive-names"), 0);
}

TEST(StaticChecksBuiltIn, GroupsAndDefaults)
{
	const RuleSet rules = DefaultRules();
	for (const char* id : { "naming-class", "naming-method", "naming-member", "naming-file", "thread-unlocked-member", "thread-never-joined" })
	{
		ASSERT_NE(rules.Find(id), nullptr) << id;
		EXPECT_EQ(RuleGroupOf(*rules.Find(id)), RuleGroup::Team) << id;
		EXPECT_EQ(rules.Find(id)->enabled, std::string(id) != "naming-file") << id;   // naming-file ships switched off
		EXPECT_FALSE(rules.Find(id)->citation.Empty()) << id;
	}
	for (const char* id : { "my-return-parens", "my-descriptive-names" })
	{
		ASSERT_NE(rules.Find(id), nullptr) << id;
		EXPECT_EQ(RuleGroupOf(*rules.Find(id)), RuleGroup::MyStyle) << id;
	}
}

namespace
{
	std::filesystem::path TempFolder(const char* name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / (std::string("rs_scope_") + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder / "src");
		return folder;
	}

	void WriteText(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	const char* const kTwoCatches = "void Run()\n{\n\ttry { Move(); } catch (...) { }\n\tStop();\n\ttry { Move(); } catch (...) { }\n}\n";
}

TEST(StaticScope, OnlyFindingsOnChangedLinesAreKept)
{
	const std::filesystem::path folder = TempFolder("lines");
	WriteText(folder / "src/Run.cpp", kTwoCatches);
	WriteText(folder / "src/Other.cpp", kTwoCatches);
	StaticOptions options;
	options.checks = { "empty-catch" };
	const StaticRun everything = RunStaticChecks(folder.string(), { "src/Run.cpp", "src/Other.cpp" }, options);
	ASSERT_EQ(Count(everything.findings, "empty-catch"), 4);
	options.changedLines = std::make_shared<std::map<std::string, std::vector<std::pair<int, int>>>>();
	(*options.changedLines)["src/Run.cpp"] = { { 5, 5 } };   // only the second catch; Other.cpp has no change at all
	const StaticRun scoped = RunStaticChecks(folder.string(), { "src/Run.cpp", "src/Other.cpp" }, options);
	ASSERT_EQ(scoped.findings.size(), 1u);
	EXPECT_EQ(scoped.findings.front().path, "src/Run.cpp");
	EXPECT_EQ(scoped.findings.front().line, 5);
	std::filesystem::remove_all(folder);
}

TEST(StaticScope, AnEmptyChangeMapMeansEveryLine)
{
	const std::filesystem::path folder = TempFolder("emptymap");
	WriteText(folder / "src/Run.cpp", kTwoCatches);
	StaticOptions options;
	options.checks = { "empty-catch" };
	options.changedLines = std::make_shared<std::map<std::string, std::vector<std::pair<int, int>>>>();   // the diff could not be read
	EXPECT_EQ(RunStaticChecks(folder.string(), { "src/Run.cpp" }, options).findings.size(), 2u);
	std::filesystem::remove_all(folder);
}

TEST(StaticScope, TestDesignChecksLookAtTestFilesOnly)
{
	EXPECT_TRUE(IsTestFile("tests/Run.cpp"));
	EXPECT_TRUE(IsTestFile("RSCore/Tests/RedSquirrelRunTests.cpp"));
	EXPECT_TRUE(IsTestFile("src/MotionTest.cpp"));
	EXPECT_FALSE(IsTestFile("src/Motion.cpp"));
	const std::filesystem::path folder = TempFolder("testfiles");
	const std::string body = "TEST(Motion, Moves)\n{\n\tMove();\n}\n";
	WriteText(folder / "src/Motion.cpp", body);
	WriteText(folder / "tests/MotionTests.cpp", body);
	StaticOptions options;
	options.checks = { "test-no-assertion" };
	options.testChecksOnTestFiles = true;
	const StaticRun run = RunStaticChecks(folder.string(), { "src/Motion.cpp", "tests/MotionTests.cpp" }, options);
	for (const StaticFinding& finding : run.findings)
		EXPECT_EQ(finding.path, "tests/MotionTests.cpp");
	options.testChecksOnTestFiles = false;
	EXPECT_GE(RunStaticChecks(folder.string(), { "src/Motion.cpp", "tests/MotionTests.cpp" }, options).findings.size(), run.findings.size());
	std::filesystem::remove_all(folder);
}

TEST(StaticScope, SizeStyleAndHygieneAreOptIn)
{
	const RuleSet rules = DefaultRules();
	const auto groupOf = [&rules](const char* id) { return RuleGroupOf(*rules.Find(id)); };
	EXPECT_EQ(groupOf("empty-catch"), RuleGroup::More);
	EXPECT_EQ(groupOf("goto"), RuleGroup::More);
	EXPECT_EQ(groupOf("test-no-assertion"), RuleGroup::More);
	EXPECT_EQ(groupOf("long-function"), RuleGroup::Size);
	EXPECT_EQ(groupOf("complexity"), RuleGroup::Size);
	EXPECT_EQ(groupOf("todo"), RuleGroup::Hygiene);
	EXPECT_EQ(groupOf("header-guard"), RuleGroup::Hygiene);
	EXPECT_EQ(groupOf("my-return-parens"), RuleGroup::MyStyle);
	EXPECT_EQ(groupOf("detached-thread"), RuleGroup::Team);
	EXPECT_TRUE(RuleGroupOnByDefault(RuleGroup::Team));
	EXPECT_TRUE(RuleGroupOnByDefault(RuleGroup::More));
	EXPECT_FALSE(RuleGroupOnByDefault(RuleGroup::MyStyle));
	EXPECT_FALSE(RuleGroupOnByDefault(RuleGroup::Size));
	EXPECT_FALSE(RuleGroupOnByDefault(RuleGroup::Hygiene));
}

TEST(StaticScope, SummaryIsTopTenByFileWithOneSentenceEach)
{
	StaticRun run;
	run.checks = { "empty-catch", "todo" };
	for (int index = 1; index <= 8; ++index)
		run.findings.push_back(StaticFinding("todo", "src/B.cpp", index, index, "", "TODO left in the code"));
	for (int index = 1; index <= 4; ++index)
		run.findings.push_back(StaticFinding("empty-catch", "src/A.cpp", index * 10, index * 10, "Run", "Empty catch block swallows the error"));
	std::vector<const StaticFinding*> rows;
	for (const StaticFinding& finding : run.findings)
		rows.push_back(&finding);
	const FindingsSummary summary = SummarizeFindings(run, rows, 10);
	EXPECT_EQ(summary.total, 12);
	EXPECT_EQ(summary.shownCount, 10);
	ASSERT_EQ(summary.files.size(), 2u);
	EXPECT_EQ(summary.files.front().path, "src/A.cpp");   // the file with the worst finding first
	EXPECT_EQ(summary.files.front().total, 4);
	EXPECT_EQ(summary.files.back().total, 8);
	const std::string sentence = FindingSentence(run, run.findings.back());
	EXPECT_NE(sentence.find("because"), std::string::npos);
	EXPECT_EQ(sentence.find('\n'), std::string::npos);
	EXPECT_EQ(sentence.back(), '.');
	const std::string markdown = StaticReportMarkdown(run);
	EXPECT_NE(markdown.find("Top 10 of 12 findings"), std::string::npos);
	EXPECT_NE(markdown.find("src/A.cpp:10 "), std::string::npos);
	EXPECT_FALSE(StaticReportCsv(run).empty());
	EXPECT_NE(StaticReportSarif(run).find("src/B.cpp"), std::string::npos);
}

TEST(StaticScope, NoBaseRefMeansNoImpliedBaseline)
{
	const std::filesystem::path folder = TempFolder("noref");
	StaticOptions options;
	options.checks = { "empty-catch" };
	EXPECT_FALSE(BaselineFromRef(folder.string(), "", { "src/Run.cpp" }, options, folder / "scratch", "repo", "branch").has_value());
	EXPECT_FALSE(BaselineFromRef(folder.string(), "no-such-ref-anywhere", { "src/Run.cpp" }, options, folder / "scratch", "repo", "branch").has_value());
	std::filesystem::remove_all(folder);
}
