#include <gtest/gtest.h>

#include <algorithm>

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
	int* p = new int(3);
	delete p;
	long l = (long)speed;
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
	EXPECT_EQ(Count(findings, "raw-new-delete"), 2);
	EXPECT_EQ(Count(findings, "c-style-cast"), 1);
	EXPECT_EQ(Count(findings, "float-equality"), 1);
	EXPECT_EQ(Count(findings, "switch-no-default"), 1);
	EXPECT_EQ(Count(findings, "detached-thread"), 1);
	EXPECT_EQ(Count(findings, "todo"), 1);
	EXPECT_EQ(Count(findings, "commented-code"), 1);
	ASSERT_FALSE(findings.empty());
	EXPECT_EQ(findings.front().symbol, "Run");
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
	EXPECT_EQ(Count(findings, "implicit-constructor"), 1);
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
