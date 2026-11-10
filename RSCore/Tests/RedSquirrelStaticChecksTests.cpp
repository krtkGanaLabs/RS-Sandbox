#include <gtest/gtest.h>

#include <algorithm>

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
