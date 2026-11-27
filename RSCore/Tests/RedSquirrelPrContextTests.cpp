#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include "RSCore.h"
#include "RedSquirrelAdoDemo.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelActivityLog.h"
#include "RedSquirrelAgentCommands.h"
#include "RedSquirrelChangeSet.h"
#include "RedSquirrelGitRunCache.h"
#include "RedSquirrelReview.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelPrContext.h"
#include "RedSquirrelPrContextCommands.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelSchemas.h"

using namespace redsquirrel;

namespace
{
	const char* const kHeadMove = "int Axis::Move(int target)\n{\n\tint limited = Clamp(target);\n\treturn (limited * kScale);\n}\n";
	const char* const kPatch = "--- a/src/Axis.cpp\n+++ b/src/Axis.cpp\n@@ -2,3 +2,4 @@\n {\n-\tint limited = target;\n+\tint limited = Clamp(target);\n \treturn (limited * kScale);\n }\n";

	std::map<std::string, std::string> Files()
	{
		return { { "src/Axis.cpp", kHeadMove },
			{ "src/Clamp.cpp", "// helper\nint Clamp(int value)\n{\n\treturn value;\n}\n" },
			{ "src/Drive.cpp", "void Drive::Run()\n{\n\tAxis axis;\n\taxis.Move(5);\n}\n" },
			{ "src/Other.cpp", "void Elsewhere()\n{\n\tMove (3);\n}\n" },
			{ "src/Types.h", "struct Scale\n{\n\tint value;\n};\n" },
			{ "src/AxisTest.cpp", "TEST(Axis, Moves)\n{\n\tAxis axis;\n\taxis.Move(1);\n}\n" } };
	}

	ContextIndex MakeIndex(const std::map<std::string, std::string>& files)
	{
		ContextIndex index;
		index.readFile = [files](const std::string& path) { const auto found = files.find(path); return found == files.end() ? std::string() : found->second; };
		index.callers = [](const std::string& name) -> std::vector<ContextRef>
		{
			if (name == "Axis::Move")
				return { { "Drive::Run", "src/Drive.cpp", 4, 0.95 } };
			return {};
		};
		index.callees = [](const std::string& name) -> std::vector<ContextRef>
		{
			if (name == "Axis::Move")
				return { { "Clamp", "src/Clamp.cpp", 2, 0.7 } };
			return {};
		};
		index.locate = [](const std::string& name) -> std::optional<ContextSymbol>
		{
			if (name == "Drive::Run")
				return ContextSymbol{ name, "src/Drive.cpp", 1, "method" };
			if (name == "kScale")
				return std::nullopt;
			if (name == "Scale")
				return ContextSymbol{ name, "src/Types.h", 1, "struct" };
			if (name == "Axis_Moves")
				return ContextSymbol{ name, "src/AxisTest.cpp", 1, "function" };
			return std::nullopt;
		};
		index.testsReaching = [](const std::string&) { return std::vector<std::string>{ "Axis_Moves" }; };
		index.recentCommits = [](const std::string&) { return std::vector<std::string>{ "abc1234 fix(axis): clamp the target" }; };
		index.listFiles = [files]
		{
			std::vector<std::string> names;
			for (const auto& [path, text] : files)
				names.push_back(path);
			return names;
		};
		return index;
	}

	std::vector<ContextChangedFile> Changed()
	{
		ContextChangedFile file;
		file.relPath = "src/Axis.cpp";
		file.patch = kPatch;
		file.added = 1;
		file.removed = 1;
		file.functions.push_back({ "Axis::Move", "src/Axis.cpp", 1, 5, false, false });
		return { file };
	}
}

TEST(PrContext, OldSideUndoesThePatch)
{
	const std::string old = OldSideText(kHeadMove, kPatch);
	EXPECT_NE(old.find("int limited = target;"), std::string::npos);
	EXPECT_EQ(old.find("Clamp(target)"), std::string::npos);
}

TEST(PrContext, SmallHasChangedCodeSignaturesAndTypesOnly)
{
	const PrContext context = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Small);
	const std::string text = PrContextMarkdown(context);
	EXPECT_NE(text.find("Before ("), std::string::npos);
	EXPECT_NE(text.find("After ("), std::string::npos);
	EXPECT_NE(text.find("caller `void Drive::Run()`"), std::string::npos);
	EXPECT_NE(text.find("(resolved;"), std::string::npos);
	EXPECT_NE(text.find("(likely)"), std::string::npos);   // the callee at 0.7
	EXPECT_EQ(text.find("## Call sites"), std::string::npos);
	EXPECT_EQ(text.find("## Whole files"), std::string::npos);
	EXPECT_NE(text.find("## Contents"), std::string::npos);
	EXPECT_NE(text.find("src/Drive.cpp:1"), std::string::npos);
}

namespace
{
	// A header with its source in another folder (include/ and src/, as a library has them) and a test file.
	std::map<std::string, std::string> BrakeFiles()
	{
		return { { "include/ruckig/brake.hpp", "class BrakeProfile {\npublic:\n    void finalize(double& ps) {\n        integrate(ps, 1e-12);\n    }\n    void get_position_brake_trajectory(double v0, double a0);\n};\n" },
			{ "src/ruckig/brake.cpp", "#include \"brake.hpp\"\n\nvoid BrakeProfile::get_position_brake_trajectory(double v0, double a0) {\n    t[0] = v0;\n    t[1] = a0;\n}\n\nvoid BrakeProfile::finalize(double& ps) {\n    x = 1;\n}\n" },
			{ "test/test_target.cpp", "#include <catch.hpp>\n\nTEST_CASE(\"finalize\")\n{\n    BrakeProfile profile;\n    profile.finalize(value);\n    CHECK(value == 1);\n}\n\nTEST_CASE(\"other\")\n{\n}\n" } };
	}

	ContextIndex BrakeIndex(bool linkedTests)
	{
		const std::map<std::string, std::string> files = BrakeFiles();
		ContextIndex index;
		index.readFile = [files](const std::string& path) { const auto found = files.find(path); return found == files.end() ? std::string() : found->second; };
		index.listFiles = [files]
		{
			std::vector<std::string> names;
			for (const auto& [path, text] : files)
				names.push_back(path);
			return names;
		};
		if (linkedTests)
		{
			index.testsReaching = [](const std::string&) { return std::vector<std::string>{ "Catch_finalize", "Catch_other" }; };
			index.locate = [](const std::string& name) -> std::optional<ContextSymbol>
			{
				if (name == "Catch_finalize")
					return ContextSymbol{ name, "test/test_target.cpp", 3, "function" };
				if (name == "Catch_other")
					return ContextSymbol{ name, "test/test_target.cpp", 10, "function" };
				return std::nullopt;
			};
		}
		return index;
	}

	std::vector<ContextChangedFile> ChangedHeader()
	{
		ContextChangedFile file;
		file.relPath = "include/ruckig/brake.hpp";
		file.patch = "@@ -3,3 +3,3 @@\n     void finalize(double& ps) {\n-        integrate(ps);\n+        integrate(ps, 1e-12);\n     }\n";
		file.added = 1;
		file.removed = 1;
		file.functions.push_back({ "BrakeProfile::finalize", "include/ruckig/brake.hpp", 3, 5, false, false });
		return { file };
	}

	std::vector<ContextChangedFile> ChangedSource()
	{
		ContextChangedFile file;
		file.relPath = "src/ruckig/brake.cpp";
		file.patch = "@@ -4,3 +4,3 @@\n     t[0] = v0;\n-    t[1] = 0;\n+    t[1] = a0;\n }\n";
		file.added = 1;
		file.removed = 1;
		file.functions.push_back({ "BrakeProfile::get_position_brake_trajectory", "src/ruckig/brake.cpp", 3, 6, false, false });
		return { file };
	}
}

TEST(PrContext, SmallBringsTheDefinitionFromThePairedSourceOfAChangedHeader)
{
	const std::string text = PrContextMarkdown(GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small));
	EXPECT_NE(text.find("## Other half of the changed files"), std::string::npos);
	EXPECT_NE(text.find("Definition of `BrakeProfile::finalize` in the paired source src/ruckig/brake.cpp:8-10:"), std::string::npos);
	EXPECT_NE(text.find("void BrakeProfile::finalize(double& ps) {\n    x = 1;\n}"), std::string::npos);
	EXPECT_EQ(text.find("get_position_brake_trajectory"), std::string::npos) << "only the changed function, not the whole file";
	EXPECT_EQ(text.find("## Name-only hits"), std::string::npos) << "the paired source and the test are shown, so they are not name-only hits again";
}

TEST(PrContext, SmallBringsOnlyTheDeclarationFromThePairedHeaderOfAChangedSource)
{
	const std::string text = PrContextMarkdown(GatherContext(ChangedSource(), BrakeIndex(true), ContextDepth::Small));
	EXPECT_NE(text.find("Declaration of `BrakeProfile::get_position_brake_trajectory` in the paired header include/ruckig/brake.hpp:6:"), std::string::npos);
	EXPECT_NE(text.find("    void get_position_brake_trajectory(double v0, double a0);\n```"), std::string::npos);
	EXPECT_EQ(text.find("integrate(ps, 1e-12)"), std::string::npos);
}

TEST(PrContext, SmallShowsTheFirstTestThatReachesTheChangeAndNamesTheOthers)
{
	const PrContext context = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small);
	const std::string text = PrContextMarkdown(context);
	EXPECT_NE(text.find("`Catch_finalize` test/test_target.cpp:3-8:"), std::string::npos);
	EXPECT_NE(text.find("CHECK(value == 1);"), std::string::npos);
	EXPECT_EQ(text.find("`Catch_other` test/test_target.cpp:10"), std::string::npos) << "the first case only";
	ASSERT_EQ(context.leftOut.size(), 1u);
	EXPECT_EQ(context.leftOut[0], "1 more test reaches BrakeProfile::finalize (Catch_other test/test_target.cpp:10)");
	EXPECT_NE(text.find("Exists, not shown: 1 more test reaches BrakeProfile::finalize (Catch_other test/test_target.cpp:10).\n"), std::string::npos);
}

TEST(PrContext, SmallFindsTheTestFileByNameWhenTheIndexLinksNone)
{
	const std::string text = PrContextMarkdown(GatherContext(ChangedHeader(), BrakeIndex(false), ContextDepth::Small));
	EXPECT_NE(text.find("Calls `BrakeProfile::finalize` at test/test_target.cpp:6 (not linked by the index) test/test_target.cpp:3-8:"), std::string::npos);
	EXPECT_NE(text.find("TEST_CASE(\"finalize\")"), std::string::npos);
	EXPECT_EQ(text.find("TEST_CASE(\"other\")"), std::string::npos);
}

TEST(PrContext, SmallNeighboursAreCutByTheBudgetTestsFirstAndNamed)
{
	const PrContext whole = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small);
	int testTokens = 0;
	for (const ContextItem& item : whole.items)
		if (item.group == ContextGroup::Test)
			testTokens += item.tokens;
	ASSERT_GT(testTokens, 0);
	const PrContext cut = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small, whole.tokens - 1);
	const std::string text = PrContextMarkdown(cut);
	EXPECT_NE(text.find("- tests (1): test Catch_finalize reaches BrakeProfile::finalize test/test_target.cpp:3"), std::string::npos);
	EXPECT_EQ(text.find("- paired files ("), std::string::npos) << "the other half stays while the budget allows it";
	EXPECT_NE(text.find("in the paired source src/ruckig/brake.cpp"), std::string::npos);
	const PrContext tight = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small, 1);
	EXPECT_NE(PrContextMarkdown(tight).find("- paired files (1): pair of BrakeProfile::finalize src/ruckig/brake.cpp:8"), std::string::npos);
	for (const ContextItem& item : tight.items)
		if (item.group == ContextGroup::Changed)
			EXPECT_TRUE(item.included) << "changed code is never cut";
}

TEST(PrContext, SmallNamesAPairedFileThatHasNoMatchingFunctionAndKeepsTheSameBytes)
{
	ContextChangedFile file = ChangedHeader().front();
	file.functions.clear();
	const PrContext context = GatherContext({ file }, BrakeIndex(false), ContextDepth::Small);
	ASSERT_EQ(context.leftOut.size(), 1u);
	EXPECT_EQ(context.leftOut[0], "src/ruckig/brake.cpp (other half of include/ruckig/brake.hpp)");
	EXPECT_EQ(PrContextMarkdown(GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small)), PrContextMarkdown(GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small)));
}

TEST(PrContext, SmallTakesTheFileListFromTheReferenceFilesWhenThereIsNoOther)
{
	ContextIndex index = BrakeIndex(false);
	index.referenceFiles = index.listFiles;
	index.listFiles = nullptr;
	EXPECT_NE(PrContextMarkdown(GatherContext(ChangedHeader(), index, ContextDepth::Small)).find("in the paired source src/ruckig/brake.cpp"), std::string::npos);
}

namespace
{
	// The lookups a big repository's index answers by name: no list of every file, no cap.
	ContextIndex BrakeIndexWithLookups(int* wholeListReads, std::vector<std::string>* extraTestFiles)
	{
		ContextIndex index = BrakeIndex(false);
		const std::vector<std::string> everyFile = index.listFiles();
		index.listFiles = [wholeListReads]
		{
			++*wholeListReads;
			return std::vector<std::string>();   // what a capped list would give for a late file: nothing
		};
		index.filesWithStem = [everyFile](const std::string& stem)
		{
			std::vector<std::string> found;
			for (const std::string& path : everyFile)
			{
				const std::size_t slash = path.find_last_of('/');
				const std::string name = path.substr(slash == std::string::npos ? 0 : slash + 1);
				if (name.substr(0, name.find_last_of('.')) == stem)
					found.push_back(path);
			}
			return found;
		};
		index.testFiles = [extraTestFiles, everyFile]
		{
			std::vector<std::string> found = *extraTestFiles;
			for (const std::string& path : everyFile)
				if (path.find("test") != std::string::npos)
					found.push_back(path);
			return found;
		};
		return index;
	}

	std::vector<std::string> FillerTests(int count)
	{
		std::vector<std::string> paths;
		for (int number = 0; number < count; ++number)
		{
			char name[64];
			std::snprintf(name, sizeof(name), "test/test_a%04d.cpp", number);
			paths.push_back(name);
		}
		return paths;
	}

	bool HasTestItemIn(const PrContext& context, const std::string& relPath)
	{
		return std::any_of(context.items.begin(), context.items.end(), [&](const ContextItem& item) { return (item.group == ContextGroup::Test && item.relPath == relPath); });
	}
}

TEST(PrContext, ThePairedFileIsFoundByStemWithoutReadingTheListOfEveryFile)
{
	int wholeListReads = 0;
	std::vector<std::string> noExtraTests;
	const ContextIndex index = BrakeIndexWithLookups(&wholeListReads, &noExtraTests);
	const PrContext header = GatherNeighbours(ChangedHeader(), index);
	EXPECT_NE(PrContextMarkdown(header).find("in the paired source src/ruckig/brake.cpp"), std::string::npos);
	const PrContext source = GatherNeighbours(ChangedSource(), index);
	EXPECT_NE(PrContextMarkdown(source).find("in the paired header include/ruckig/brake.hpp"), std::string::npos);
	EXPECT_EQ(wholeListReads, 0);
}

TEST(PrContext, TheTestFallbackLooksPastTheFirstFortyTestFilesByName)
{
	int wholeListReads = 0;
	std::vector<std::string> fillers = FillerTests(100);   // all sort before test/test_target.cpp
	const ContextIndex index = BrakeIndexWithLookups(&wholeListReads, &fillers);
	const PrContext context = GatherNeighbours(ChangedHeader(), index);
	EXPECT_TRUE(HasTestItemIn(context, "test/test_target.cpp"));
	EXPECT_EQ(wholeListReads, 0);
}

TEST(PrContext, TheTestFallbackSearchesTheTestsNamedAfterTheChangedFileFirstAndSaysWhatItLeftOut)
{
	int wholeListReads = 0;
	std::vector<std::string> fillers = FillerTests(450);
	const ContextIndex plain = BrakeIndexWithLookups(&wholeListReads, &fillers);
	const PrContext tooMany = GatherNeighbours(ChangedHeader(), plain);
	EXPECT_FALSE(HasTestItemIn(tooMany, "test/test_target.cpp")) << "451 test files are more than one search reads";
	ASSERT_FALSE(tooMany.leftOut.empty());
	EXPECT_EQ(tooMany.leftOut.back(), "51 more test files not searched for the name of BrakeProfile::finalize");

	// The same repository, but a test file is named after the changed file: it is read first, wherever its name sorts.
	ContextIndex named = BrakeIndexWithLookups(&wholeListReads, &fillers);
	const auto base = named.readFile;
	named.readFile = [base](const std::string& path) { return (path == "test/zz_brake_test.cpp" ? base("test/test_target.cpp") : base(path)); };
	const auto testFiles = named.testFiles;
	named.testFiles = [testFiles]
	{
		std::vector<std::string> found = testFiles();
		found.push_back("test/zz_brake_test.cpp");
		return found;
	};
	const PrContext first = GatherNeighbours(ChangedHeader(), named);
	EXPECT_TRUE(HasTestItemIn(first, "test/zz_brake_test.cpp"));
}

TEST(PrContext, TheTestFallbackStopsAtALimitOfLinesAndSaysSo)
{
	int wholeListReads = 0;
	std::vector<std::string> fillers = FillerTests(350);   // 350 files of 1000 lines: more than one pass scans, and fewer than the file limit
	ContextIndex index = BrakeIndexWithLookups(&wholeListReads, &fillers);
	const auto base = index.readFile;
	index.readFile = [base](const std::string& path)
	{
		if (path.rfind("test/test_a", 0) == 0)
		{
			std::string text;
			for (int line = 0; line < 1000; ++line)
				text += "int filler;\n";
			return text;
		}
		return base(path);
	};
	const PrContext context = GatherNeighbours(ChangedHeader(), index);
	EXPECT_FALSE(HasTestItemIn(context, "test/test_target.cpp"));
	ASSERT_FALSE(context.leftOut.empty());
	EXPECT_EQ(context.leftOut.back(), "the test search for BrakeProfile::finalize stopped at its limit of 300000 lines");
}

TEST(PrContext, SmallWithoutNeighboursAndFullLeaveThemOut)
{
	const PrContext none = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Small, 0, std::chrono::seconds(25), false);
	for (const ContextItem& item : none.items)
		EXPECT_TRUE(item.group != ContextGroup::Pair && item.group != ContextGroup::Test);
	EXPECT_TRUE(none.leftOut.empty());
	const PrContext full = GatherContext(ChangedHeader(), BrakeIndex(true), ContextDepth::Full);
	for (const ContextItem& item : full.items)
		EXPECT_NE(item.group, ContextGroup::Pair);
}

TEST(PrContext, FullAddsCallSitesBodiesTestsFilesAndCommits)
{
	const PrContext context = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Full);
	const std::string text = PrContextMarkdown(context);
	EXPECT_NE(text.find("## Call sites"), std::string::npos);
	EXPECT_NE(text.find("axis.Move(5);"), std::string::npos);
	EXPECT_NE(text.find("## Callee bodies"), std::string::npos);
	EXPECT_NE(text.find("## Tests that reach the change"), std::string::npos);
	EXPECT_NE(text.find("## Whole files"), std::string::npos);
	EXPECT_NE(text.find("abc1234 fix(axis)"), std::string::npos);
	EXPECT_NE(text.find("Nothing was cut."), std::string::npos);
}

TEST(PrContext, BudgetCutsCalleeBodiesFirstThenCallSitesAndNamesThem)
{
	const PrContext full = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Full);
	int calleeTokens = 0;
	for (const ContextItem& item : full.items)
		if (item.group == ContextGroup::CalleeBody)
			calleeTokens += item.tokens;
	ASSERT_GT(calleeTokens, 0);
	const PrContext cut = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Full, full.tokens - 1);
	const std::string text = PrContextMarkdown(cut);
	EXPECT_NE(text.find("## Not included (budget)"), std::string::npos);
	EXPECT_NE(text.find("- callee bodies (1)"), std::string::npos);
	EXPECT_EQ(text.find("- call sites ("), std::string::npos);   // one cut was enough
	EXPECT_NE(text.find("After ("), std::string::npos);
}

TEST(PrContext, ChangedCodeAndSignaturesAreNeverCut)
{
	const PrContext tiny = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Full, 1);
	for (const ContextItem& item : tiny.items)
		if (item.group == ContextGroup::Changed || item.group == ContextGroup::Signature || item.group == ContextGroup::TypeDeclaration)
			EXPECT_TRUE(item.included) << item.title;
	EXPECT_GT(tiny.tokens, 1);
}

TEST(PrContext, ACalleeBodyIsShownOnlyForTheCalledFunctionNotForATypeOrAFunctionOfAnotherArity)
{
	std::map<std::string, std::string> files = {
		{ "src/Axis.cpp", "int Axis::Move(int target)\n{\n\tint limited = Clamp(target);\n\tint scaled = Apply(limited);\n\treturn Scale::Apply(scaled);\n}\n" },
		{ "src/Types.h", "struct Scale\n{\n\tint value;\n};\n" },
		{ "src/Apply.cpp", "int Apply(int value)\n{\n\treturn value;\n}\n" },
		{ "src/Clamp.cpp", "int Clamp(int value, int low)\n{\n\treturn (value < low ? low : value);\n}\n" } };
	ContextIndex index = MakeIndex(files);
	index.callees = [](const std::string& name) -> std::vector<ContextRef>
	{
		if (name != "Axis::Move")
			return {};
		return { { "Apply", "src/Apply.cpp", 1, 0.9 }, { "Scale::Apply", "src/Types.h", 1, 0.9 }, { "Scale", "src/Types.h", 1, 0.9 }, { "Clamp", "src/Clamp.cpp", 1, 0.9 } };
	};
	ContextChangedFile file;
	file.relPath = "src/Axis.cpp";
	file.functions.push_back({ "Axis::Move", "src/Axis.cpp", 1, 6, false, false });
	const PrContext context = GatherContext({ file }, index, ContextDepth::Full);
	std::map<std::string, std::string> bodies;   // the callee items by title
	for (const ContextItem& item : context.items)
		if (item.group == ContextGroup::CalleeBody)
			bodies[item.title] = item.text;
	ASSERT_EQ(bodies.size(), 4u);
	// The function itself: its body.
	EXPECT_NE(bodies["callee Apply"].find("int Apply(int value)\n{\n\treturn value;\n}"), std::string::npos);
	// The method of a type, resolved by the index to the line of the struct: no body, and the candidate is named.
	EXPECT_EQ(bodies["callee Scale::Apply"], "Body not resolved: the index points at `struct Scale` (src/Types.h:1), which is not a function named `Apply`.\n");
	// The type itself, which the index knows as a struct.
	EXPECT_EQ(bodies["callee Scale"], "Body not resolved: the index names the struct `struct Scale` (src/Types.h:1), not the called function `Scale`.\n");
	// A function of the same name taking two parameters when the call passes one.
	EXPECT_EQ(bodies["callee Clamp"], "Body not resolved: `int Clamp(int value, int low)` (src/Clamp.cpp:1) takes 2 parameters, the call in `Axis::Move` passes 1.\n");
	for (const auto& [title, text] : bodies)
		if (title != "callee Apply")
			EXPECT_EQ(text.find("```"), std::string::npos) << title;   // no code block under a name that is not the function
}

TEST(PrContext, ParametersAndCallArgumentsAreCountedAtTheirOwnLevel)
{
	const ParameterRange range = ParametersOfDeclaration("int Axis::Move(std::map<int, int> targets, int speed = 3)", "Move");
	EXPECT_TRUE(range.callable);
	EXPECT_EQ(range.fewest, 1);   // the one with a default value is not needed
	EXPECT_EQ(range.most, 2);
	EXPECT_FALSE(ParametersOfDeclaration("struct Scale", "Apply").callable);
	const ParameterRange none = ParametersOfDeclaration("void Reset(void)", "Reset");
	EXPECT_TRUE(none.callable);
	EXPECT_EQ(none.most, 0);
	const ParameterRange variadic = ParametersOfDeclaration("int Log(const char* format, ...)", "Log");
	EXPECT_EQ(variadic.fewest, 1);
	EXPECT_EQ(variadic.most, -1);
	// Nested calls and strings with commas count as one argument; Remove is another word than Move.
	EXPECT_EQ(CallArgumentCountsIn("a.Move(Pick(1, 2), \"x,y\");\nMove();\nRemove(1);", "Move"), (std::vector<int>{ 2, 0 }));
	EXPECT_EQ(SignatureAt("int a;\nint Axis::Move(int a,\n\tint b)\n{\n}\n", 2), "int Axis::Move(int a, int b)");
}

TEST(PrContext, NameOnlyHitsComeFromFilesTheIndexDidNotLink)
{
	const PrContext context = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Small);
	bool other = false;
	for (const NameOnlyHit& hit : context.nameOnly)
	{
		EXPECT_NE(hit.relPath, "src/Drive.cpp");   // linked by the index
		other = other || hit.relPath == "src/Other.cpp";
	}
	EXPECT_TRUE(other);
	EXPECT_NE(PrContextMarkdown(context).find("## Name-only hits"), std::string::npos);
}

TEST(PrContext, TheNameScanAsksForItsFilesTogetherBeforeReadingThem)
{
	ContextIndex index = MakeIndex(Files());
	std::vector<std::string> asked;
	int prefetches = 0;
	index.prefetch = [&](const std::vector<std::string>& paths) { asked = paths; ++prefetches; };
	const PrContext context = GatherContext(Changed(), index, ContextDepth::Small);
	EXPECT_EQ(prefetches, 1);
	EXPECT_EQ(std::count(asked.begin(), asked.end(), "src/Axis.cpp"), 0) << "a changed file is not part of the scan";
	EXPECT_EQ(std::count(asked.begin(), asked.end(), "src/Drive.cpp"), 0) << "a linked file is not part of the scan";
	EXPECT_EQ(std::count(asked.begin(), asked.end(), "src/Other.cpp"), 1);
	EXPECT_EQ(context.nameOnly.size(), GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Small).nameOnly.size()) << "same hits with and without it";
}

TEST(PrContext, ConfidenceLabels)
{
	EXPECT_STREQ(ConfidenceLabel(0.95), "resolved");
	EXPECT_STREQ(ConfidenceLabel(0.7), "likely");
	EXPECT_STREQ(ConfidenceLabel(0.4), "name only");
}

TEST(PrContext, PacketJsonFollowsThePacketSchemaAndCardSwitches)
{
	const PrFlow* flow = FindPrFlow("Self-review");
	ASSERT_NE(flow, nullptr);
	const PrContext context = GatherContext(Changed(), MakeIndex(Files()), ContextDepth::Small);
	std::vector<PacketCard> cards = OrderCards(*flow, "", "", ChangesMarkdown(Changed()), PrContextMarkdown(context), "", "");
	ASSERT_EQ(cards.size(), 8u);
	EXPECT_FALSE(cards[2].on);   // the pull request card is not part of Self-review
	cards[1].on = false;
	const nlohmann::json packet = PacketJson(*flow, cards, "story/1-x", "main", "now", ContextDepth::Small, context);
	const nlohmann::json schema = nlohmann::json::parse(*SchemaText("packet"));
	EXPECT_TRUE(MissingRequiredKeys(schema, packet).empty());
	std::string titles;
	for (const nlohmann::json& section : packet["sections"])
		titles += section["title"].get<std::string>() + "|";
	EXPECT_EQ(titles.find("Story"), std::string::npos);
	EXPECT_NE(titles.find("Gather Context"), std::string::npos);
	EXPECT_NE(PacketText(*flow, cards).find("## Gather Context"), std::string::npos);
	EXPECT_EQ(packet["depth"], "small");
}

TEST(PrContext, FlowXmlRoundTrip)
{
	PrFlow flow = *FindPrFlow("Describe");
	flow.name = "Mine";
	flow.extra = "Answer in German.";
	std::string error;
	const std::optional<PrFlow> back = PrFlowFromXml(PrFlowToXml(flow), error);
	ASSERT_TRUE(back.has_value()) << error;
	EXPECT_EQ(back->name, "Mine");
	EXPECT_EQ(back->extra, "Answer in German.");
	EXPECT_EQ(back->cardsOn, flow.cardsOn);
	EXPECT_FALSE(PrFlowFromXml("<APACE FileType=\"RedSquirrelFlow\"><flow/></APACE>", error).has_value());
}

TEST(PrContext, DeliveryWritesFilesAndExcludesOnlyLocally)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "rs_prcontext_delivery";
	std::filesystem::remove_all(root);
	std::filesystem::create_directories(root / ".git" / "info");
	{
		std::ofstream(root / ".gitignore") << "build/\n";
	}
	std::string error;
	const std::string id = PacketId(0, "story/12-x");
	EXPECT_EQ(id, "story-12-x");
	const auto written = DeliverFiles(root, id, "packet text", true, true, error);
	EXPECT_EQ(written.size(), 2u);
	EXPECT_TRUE(std::filesystem::exists(root / ".github" / "prompts" / "rs-pr-story-12-x.prompt.md"));
	EXPECT_TRUE(std::filesystem::exists(root / ".redsquirrel" / "context" / "pr-story-12-x.md"));
	std::ostringstream exclude;
	exclude << std::ifstream(root / ".git" / "info" / "exclude").rdbuf();
	EXPECT_NE(exclude.str().find("rs-pr-story-12-x.prompt.md"), std::string::npos);
	std::ostringstream ignore;
	ignore << std::ifstream(root / ".gitignore").rdbuf();
	EXPECT_EQ(ignore.str(), "build/\n");
	EXPECT_TRUE(ExcludeLocally(root, PromptFileRelPath(id), error));   // twice adds no second line
	std::ostringstream again;
	again << std::ifstream(root / ".git" / "info" / "exclude").rdbuf();
	EXPECT_EQ(again.str(), exclude.str());
	// A saved flow is found again, and a same-named one replaces the built-in.
	PrFlow flow = *FindPrFlow("Review");
	flow.footer = "Mine.";
	ASSERT_TRUE(SavePrFlow(root, flow, error)) << error;
	for (const PrFlow& loaded : LoadPrFlows(root))
		if (loaded.name == "Review")
			EXPECT_EQ(loaded.footer, "Mine.");
	std::filesystem::remove_all(root);
}

TEST(PrContext, CommandReturnsThePacketFromARealBranch)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_prcontext_cmd";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	const auto write = [](const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	};
	const auto git = [&](std::vector<std::string> arguments) { RunProcess("git", arguments, repo); };
	write(repo / "src/Axis.cpp", "int Helper(int v)\n{\n\treturn v;\n}\n\nint Axis_Move(int target)\n{\n\treturn Helper(target);\n}\n");
	std::filesystem::create_directories(repo);
	git({ "init", "-q", "-b", "main" });
	git({ "config", "user.name", "Test" });
	git({ "config", "user.email", "test@example.com" });
	git({ "add", "." });
	git({ "commit", "-q", "-m", "chore: start" });
	git({ "switch", "-q", "-c", "story/1175-axis" });
	write(repo / "src/Axis.cpp", "int Helper(int v)\n{\n\treturn v;\n}\n\nint Axis_Move(int target)\n{\n\tint clamped = Helper(target);\n\treturn clamped;\n}\n");
	git({ "add", "." });
	git({ "commit", "-q", "-m", "fix(axis): clamp" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
	ado::AdoStore(core.GetDatabase()).Save(repository.id, ado::DemoSnapshot());
	CommandRegistry commands(CommandScope{ repository.id, repo }, nullptr);
	AddPrContextCommands(commands, { core.GetDatabase(), repository.id, repo, 0.4, [] { return std::string("Use plain names."); } });
	const CommandCaller agent{ "mcp:claude", CommandTier::Navigate, {}, {} };
	EXPECT_EQ(commands.Find("pr_context")->tier, CommandTier::Navigate);

	const CommandResult small = commands.Run("pr_context", { { "flow", "Self-review" } }, agent);
	ASSERT_TRUE(small.error.empty()) << small.error;
	EXPECT_NE(small.text.find("## Contents"), std::string::npos) << small.text;
	EXPECT_NE(small.text.find("Axis_Move"), std::string::npos);
	EXPECT_NE(small.text.find("Use plain names."), std::string::npos);
	EXPECT_EQ(small.data["depth"], "small");
	EXPECT_EQ(small.data["flow"], "Self-review");
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("packet")), small.data).empty());

	const CommandResult full = commands.Run("pr_context", { { "flow", "Risk check" }, { "depth", "full" }, { "with_cards", true } }, agent);
	ASSERT_TRUE(full.error.empty()) << full.error;
	EXPECT_EQ(full.data["depth"], "full");
	EXPECT_EQ(full.data["cards"].size(), 8u);
	EXPECT_FALSE(commands.Run("pr_context", { { "flow", "Nope" } }, agent).error.empty());
	EXPECT_FALSE(commands.Run("pr_context", { { "branch", "--upload-pack=x" } }, agent).error.empty());

	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(PrContext, TheGitRunCacheAnswersTheSameArgumentsOnce)
{
	GitRunCache cache;
	int runs = 0;
	const auto ask = [&](const std::vector<std::string>& arguments, bool ok)
	{
		return cache.Answer(arguments, [&] { ++runs; return GitAnswer{ ok, "text of " + arguments.back() }; });
	};
	EXPECT_EQ(ask({ "merge-base", "main", "story" }, true).text, "text of story");
	EXPECT_EQ(ask({ "merge-base", "main", "story" }, false).text, "text of story") << "the first answer stays";
	EXPECT_TRUE(ask({ "merge-base", "main", "story" }, false).ok);
	EXPECT_EQ(runs, 1);
	EXPECT_FALSE(ask({ "rev-parse", "--verify", "origin/main" }, false).ok);
	EXPECT_FALSE(ask({ "rev-parse", "--verify", "origin/main" }, true).ok) << "a failure is kept too";
	EXPECT_EQ(runs, 2);
	EXPECT_EQ(cache.Hits(), 3u);
}

TEST(PrContext, ReviewAndChangeSetShareOneRunsGitAnswers)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_prcontext_cache";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	const auto write = [](const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	};
	const auto git = [&](std::vector<std::string> arguments) { RunProcess("git", arguments, repo); };
	write(repo / "src/Axis.cpp", "int Axis_Move(int target)\n{\n\treturn target;\n}\n");
	git({ "init", "-q", "-b", "main" });
	git({ "config", "user.name", "Test" });
	git({ "config", "user.email", "test@example.com" });
	git({ "add", "." });
	git({ "commit", "-q", "-m", "chore: start" });
	git({ "switch", "-q", "-c", "story/1-axis" });
	write(repo / "src/Axis.cpp", "int Axis_Move(int target)\n{\n\tint clamped = target;\n\treturn clamped;\n}\n");
	git({ "add", "." });
	git({ "commit", "-q", "-m", "fix(axis): clamp" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
	GraphQueries graph(core.GetDatabase(), 0.4);

	const ReviewReport plainReport = BuildReview(graph, repository.id, repo, "main", 8, "story/1-axis");
	const ChangeSet plainChanges = BuildChangeSet(core.GetDatabase(), repository.id, repo, plainReport.base, "story/1-axis", ChangeSetOptions());

	GitRunCache cache;
	const std::size_t before = ProcessStartCount();
	const ReviewReport report = BuildReview(graph, repository.id, repo, "main", 8, "story/1-axis", &cache);
	ChangeSetOptions options;
	options.gitCache = &cache;
	const ChangeSet changes = BuildChangeSet(core.GetDatabase(), repository.id, repo, report.base, "story/1-axis", options);
	const std::size_t cachedProcesses = ProcessStartCount() - before;
	const std::size_t beforePlain = ProcessStartCount();
	BuildReview(graph, repository.id, repo, "main", 8, "story/1-axis");
	BuildChangeSet(core.GetDatabase(), repository.id, repo, plainReport.base, "story/1-axis", ChangeSetOptions());
	const std::size_t plainProcesses = ProcessStartCount() - beforePlain;

	EXPECT_GE(cache.Hits(), 4u) << "merge-base, the short head, the name-status diff and the head file are asked by both";
	EXPECT_LT(cachedProcesses, plainProcesses);
	EXPECT_EQ(plainReport.mergesCleanly, 1);
	const ReviewReport withoutMergeCheck = BuildReview(graph, repository.id, repo, "main", 8, "story/1-axis", nullptr, false);
	EXPECT_EQ(withoutMergeCheck.mergesCleanly, -1) << "not asked, so not known";
	EXPECT_EQ(withoutMergeCheck.files.size(), plainReport.files.size());
	EXPECT_EQ(report.base, plainReport.base);
	EXPECT_EQ(report.head, plainReport.head);
	EXPECT_EQ(report.files.size(), plainReport.files.size());
	EXPECT_EQ(report.files.at(0).patch, plainReport.files.at(0).patch);
	EXPECT_EQ(changes.mergeBase, plainChanges.mergeBase);
	EXPECT_EQ(changes.symbols.size(), plainChanges.symbols.size());
	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(PrContext, FlowXmlChangesListNodesAddedAndRemovedAndMarkCommandsAndScripts)
{
	const std::string patch = "--- a/.redsquirrel/flows/check.xml\n+++ b/.redsquirrel/flows/check.xml\n@@ -3,2 +3,9 @@\n <item>\n-<nodeType>NodeBranch</nodeType>\n-<id>3</id>\n-<name>Pick</name>\n"
		"+<nodeType>NodeCommand</nodeType>\n+<id>4</id>\n+<name>Run tests</name>\n+<nodeType>NodeScript</nodeType>\n+<id>5</id>\n+<nodeType>NodeNote</nodeType>\n";
	EXPECT_TRUE(IsFlowXml(".redsquirrel/flows/check.xml", patch));
	EXPECT_FALSE(IsFlowXml("src/config.xml", "+<a/>\n"));
	const std::vector<FlowNodeChange> changes = FlowNodeChanges(patch);
	ASSERT_EQ(changes.size(), 4u);
	EXPECT_FALSE(changes[0].added);
	EXPECT_EQ(changes[0].name, "Pick");
	EXPECT_TRUE(changes[1].added);
	EXPECT_TRUE(changes[1].risky);
	EXPECT_EQ(changes[1].name, "Run tests");
	EXPECT_TRUE(changes[2].risky);
	EXPECT_FALSE(changes[3].risky);
}

TEST(PrContext, AgentSchemasListNodesConditionsAndStepKinds)
{
	const nlohmann::json nodes = nlohmann::json::parse(*SchemaText("flow-nodes"));
	std::string paths;
	for (const nlohmann::json& variant : nodes["oneOf"])
		paths += variant["x-path"].get<std::string>() + "|";
	for (const char* path : { "Logic/Compare", "Loop/Repeat", "AI/Prompt", "Tools/Command", "Tools/Script", "Agent/Tool" })
		EXPECT_NE(paths.find(path), std::string::npos) << path;
	EXPECT_NE(nodes["oneOf"][0]["description"].get<std::string>(), "");
	const nlohmann::json conditions = nlohmann::json::parse(*SchemaText("flow-conditions"));
	EXPECT_EQ(conditions["x-operators"].size(), 13u);
	const nlohmann::json steps = nlohmann::json::parse(*SchemaText("test-steps"));
	bool processStepIsSuiteOnly = false;
	for (const nlohmann::json& step : steps["x-steps"])
		if (step["do"] == "apace_process")
			processStepIsSuiteOnly = step["suiteStepOnly"];
	EXPECT_TRUE(processStepIsSuiteOnly);
	const nlohmann::json index = nlohmann::json::parse(SchemaIndexJson());
	std::string listed;
	for (const nlohmann::json& kind : index["kinds"])
		listed += kind["name"].get<std::string>() + "|";
	for (const char* name : { "flow-nodes", "flow-conditions", "test-steps" })
		EXPECT_NE(listed.find(name), std::string::npos) << name;
}

TEST(PrContext, StopsAtTheTimeLimitWithAPartialResult)
{
	std::vector<ContextChangedFile> files(3);
	for (std::size_t index = 0; index < files.size(); ++index)
		files[index].relPath = "src/f" + std::to_string(index) + ".cpp";
	const PrContext none = GatherContext(files, ContextIndex(), ContextDepth::Small, 0, std::chrono::seconds(0));
	EXPECT_TRUE(none.partial);
	EXPECT_EQ(none.filesRead, 0);
	EXPECT_EQ(none.filesTotal, 3);
	EXPECT_NE(PrContextMarkdown(none).find("Partial:"), std::string::npos);
	const PrContext all = GatherContext(files, ContextIndex(), ContextDepth::Small);
	EXPECT_FALSE(all.partial);
	EXPECT_EQ(all.filesRead, 3);
}

TEST(RedSquirrelPrContext, TheDeliveryNoticeNamesEachFileAndTheExcludeOutcome)
{
	EXPECT_EQ(DeliverNotice({}, "", false), "Nothing was written.");
	EXPECT_EQ(DeliverNotice({}, "disk full", true), "disk full");
	EXPECT_EQ(DeliverNotice({ "a.md" }, "", false), "Wrote a.md");
	EXPECT_EQ(DeliverNotice({ "a.md", "b.md" }, "", true), "Wrote a.md\nWrote b.md\nAdded to .git/info/exclude, so git does not list it.");
	EXPECT_EQ(DeliverNotice({ "a.md" }, "No .git folder here", true), "Wrote a.md\nNo .git folder here");
}

TEST(PrContext, TheAgentPacketOfAPrRunsPrContextThroughTheRegistry)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_prcontext_viaregistry";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "repo");
	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
	const auto log = std::make_shared<ActivityLog>(folder / "activity");
	CommandRegistry commands(CommandScope{ repository.id, folder / "repo" }, log);
	const PrContextSources sources{ core.GetDatabase(), repository.id, folder / "repo", 0.4, nullptr, std::filesystem::path() };
	commands.Add({ "review", "pr_context", "A stand-in", { { "depth", ParameterKind::Choice, "small or full", false, "small", { "small", "full" }, {}, {} } }, CommandTier::Navigate, [](const Json&) { CommandResult result; result.text = "the packet"; return result; } });
	const AgentSources agent = MakeAgentSources(sources, folder / "userdata", &commands);
	ASSERT_TRUE(static_cast<bool>(agent.prPacket));
	EXPECT_EQ(agent.prPacket(AgentDepth::Small), "the packet");
	bool logged = false;
	for (const auto& file : std::filesystem::directory_iterator(folder / "activity"))
	{
		std::ifstream stream(file.path());
		for (std::string line; std::getline(stream, line);)
			logged = logged || line.find("pr_context") != std::string::npos;
	}
	EXPECT_TRUE(logged);

	// A stand-in that needs more than Navigate is refused: the packet is empty and nothing ran.
	CommandRegistry stricter(CommandScope{ repository.id, folder / "repo" }, nullptr);
	bool ran = false;
	stricter.Add({ "review", "pr_context", "A stand-in", { { "depth", ParameterKind::Choice, "small or full", false, "small", { "small", "full" }, {}, {} } }, CommandTier::Change, [&ran](const Json&) { ran = true; return CommandResult{}; } });
	const AgentSources strict = MakeAgentSources(sources, folder / "userdata", &stricter);
	EXPECT_EQ(strict.prPacket(AgentDepth::Small), "");
	EXPECT_FALSE(ran);
	core.Stop();
	std::filesystem::remove_all(folder);
}
