#include <gtest/gtest.h>

#include "RedSquirrelReviewFindings.h"
#include "RedSquirrelReviewHeuristics.h"

using namespace redsquirrel;

namespace
{
	// A file as the heuristics read it: the lines of text, all of them inside one changed function that spans the whole text.
	ReviewFileInput FileOf(const std::vector<std::string>& lines, const std::string& functionName = "Run")
	{
		ReviewFileInput file;
		file.path = "src/Sample.cpp";
		for (std::size_t index = 0; index < lines.size(); ++index)
		{
			file.lines[static_cast<int>(index) + 1] = lines[index];
			file.changedLines.insert(static_cast<int>(index) + 1);
		}
		ReviewFunctionSpan function;
		function.name = functionName;
		function.qualifiedName = functionName;
		function.startLine = 1;
		function.endLine = static_cast<int>(lines.size());
		function.isNew = true;
		file.functions.push_back(function);
		return file;
	}

	ReviewFinding Finding(const std::string& rule, const std::string& path, int line, const std::string& severity = "warning", const std::string& source = "rules")
	{
		ReviewFinding finding;
		finding.rule = rule;
		finding.path = path;
		finding.line = line;
		finding.severity = severity;
		finding.reason = "because";
		finding.evidence = "the line";
		finding.source = source;
		finding.id = ReviewFindingId(rule, path, line);
		return finding;
	}
}

// ---- h-naming-local --------------------------------------------------------------------------------------------------------------

TEST(ReviewHeuristics, NamingLocalFlagsAnUnderscoreInALocalVariable)
{
	const ReviewFileInput file = FileOf({ "void Retrigger(int target)", "{", "\tint last_target = target;", "\tDrive(last_target);", "}" }, "Retrigger");
	const std::vector<ReviewFinding> findings = HeuristicNamingLocal(file);
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].rule, "h-naming-local");
	EXPECT_EQ(findings[0].line, 3);
	EXPECT_EQ(findings[0].source, "rules");
	EXPECT_EQ(findings[0].confidence, "medium");
	EXPECT_NE(findings[0].reason.find("lastTarget"), std::string::npos);   // names the camelCase spelling
	EXPECT_EQ(findings[0].symbol, "Retrigger");
}

TEST(ReviewHeuristics, NamingLocalSeesTypedDeclarationsAndForHeaders)
{
	const ReviewFileInput file = FileOf({ "void Run()", "{", "\tconst std::string file_name = Name();", "\tstd::vector<int> my_list;", "\tfor (int loop_index = 0; loop_index < 3; ++loop_index) {}", "}" });
	const std::vector<ReviewFinding> findings = HeuristicNamingLocal(file);
	ASSERT_EQ(findings.size(), 3u);
	EXPECT_EQ(findings[0].line, 3);
	EXPECT_EQ(findings[1].line, 4);
	EXPECT_EQ(findings[2].line, 5);
}

TEST(ReviewHeuristics, NamingLocalLeavesCamelCaseConstantsCallsAndCommentsAlone)
{
	const ReviewFileInput file = FileOf({ "void Run(int in_value)",   // a parameter: not a local
		"{", "\tint lastTarget = 1;", "\tconstexpr int MAX_COUNT = 4;", "\treturn_value = Compute(some_call);", "\tDrive(last_target);", "\t// int old_value = 0;",
		"\tauto text = \"int quoted_name = 1;\";", "\tswitch (mode) { case MODE_ONE: break; }", "\treturn some_value;", "}" });
	EXPECT_TRUE(HeuristicNamingLocal(file).empty());
}

TEST(ReviewHeuristics, NamingLocalIgnoresLinesOutsideAChangedFunction)
{
	ReviewFileInput file = FileOf({ "void Run()", "{", "}" });
	file.lines[10] = "\tint old_name = 0;";   // an older function the branch did not touch
	EXPECT_TRUE(HeuristicNamingLocal(file).empty());
}

// ---- h-raw-new ----------------------------------------------------------------------------------------------------------------------

TEST(ReviewHeuristics, RawNewFlagsNewDeleteMallocAndFree)
{
	const ReviewFileInput file = FileOf({ "void LogTiming()", "{", "\tchar* text = new char[64];", "\tLog(text);", "\tdelete[] text;", "\tvoid* block = malloc(16);", "\tfree(block);", "\tdelete owner;", "}" });
	const std::vector<ReviewFinding> findings = HeuristicRawNew(file);
	ASSERT_EQ(findings.size(), 5u);
	EXPECT_EQ(findings[0].rule, "h-raw-new");
	EXPECT_EQ(findings[0].line, 3);
	EXPECT_EQ(findings[1].line, 5);
	EXPECT_EQ(findings[2].line, 6);
	EXPECT_EQ(findings[3].line, 7);
	EXPECT_EQ(findings[4].line, 8);
	EXPECT_NE(findings[0].reason.find("raw"), std::string::npos);
}

TEST(ReviewHeuristics, RawNewLeavesSmartPointersDeletedFunctionsCommentsAndMembersAlone)
{
	const ReviewFileInput file = FileOf({ "void Run()", "{", "\tauto owner = std::make_unique<Thing>();", "\tThing(const Thing&) = delete;", "\t// new char[64] would leak",
		"\tconst char* text = \"delete this and free(it)\";", "\tbuffer.free();", "\tpool->free(block);", "\tvoid* place = ::operator new(8);", "\tint renewed = 1;", "\tnew (storage) Thing();", "}" });
	EXPECT_TRUE(HeuristicRawNew(file).empty());
}

TEST(ReviewHeuristics, RawNewKeepsStdMallocButNotAnotherScope)
{
	const ReviewFileInput file = FileOf({ "void Run()", "{", "\tauto* block = std::malloc(8);", "\tPool::free(block);", "}" });
	const std::vector<ReviewFinding> findings = HeuristicRawNew(file);
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].line, 3);
}

TEST(ReviewHeuristics, TheNewAndTheDeleteOfOneFunctionDedupeToTheFirstLine)
{
	const ReviewFileInput file = FileOf({ "void LogTiming()", "{", "\tchar* text = new char[64];", "\tLog(text);", "\tdelete[] text;", "}" });
	const std::vector<ReviewFinding> merged = DedupeFindings(HeuristicRawNew(file));
	ASSERT_EQ(merged.size(), 1u);
	EXPECT_EQ(merged[0].line, 3);
	EXPECT_NE(merged[0].evidence.find("delete[] text;"), std::string::npos);   // the second line is kept as evidence
}

// ---- h-no-test and h-callers-changed-signature ----------------------------------------------------------------------------

namespace
{
	ReviewFunctionUse Use(const std::string& name, bool isNew = true)
	{
		ReviewFunctionUse use;
		use.path = "src/Path.cpp";
		use.function.name = name;
		use.function.qualifiedName = name;
		use.function.startLine = 1;
		use.function.endLine = 4;
		use.function.isNew = isNew;
		return use;
	}
}

TEST(ReviewHeuristics, NoTestFlagsANewFunctionWithoutATestCaller)
{
	ReviewFunctionUse use = Use("Cost");
	use.callers.push_back({ "Planner::Run", "src/Planner.cpp", 12, false, false });
	const std::vector<ReviewFinding> findings = HeuristicNoTest({ use }, {});
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].rule, "h-no-test");
	EXPECT_EQ(findings[0].severity, "note");
	EXPECT_EQ(findings[0].line, 1);
	EXPECT_NE(findings[0].evidence.find("called from Planner::Run"), std::string::npos);
	EXPECT_NE(findings[0].reason.find("new function Cost"), std::string::npos);
}

TEST(ReviewHeuristics, NoTestIsQuietWhenATestCallsItDirectlyOrThroughACaller)
{
	ReviewFunctionUse direct = Use("Twice");
	direct.callers.push_back({ "TEST(Calc, TwiceDoubles)", "tests/CalcTests.cpp", 3, true, false });
	ReviewFunctionUse indirect = Use("Helper");
	indirect.testsReaching = 1;
	ReviewFunctionUse inTest = Use("Fixture");
	inTest.inTestFile = true;
	EXPECT_TRUE(HeuristicNoTest({ direct, indirect, inTest, Use("main") }, {}).empty());
}

TEST(ReviewHeuristics, NoTestGivesOneNoteAtMostAndNoneWhereAFindingAlreadyStands)
{
	const std::vector<ReviewFunctionUse> uses = { Use("Cost"), Use("Start") };
	const std::set<std::string> flagged = { ReviewFunctionKey("src/Path.cpp", "Start") };
	const std::vector<ReviewFinding> findings = HeuristicNoTest(uses, flagged);
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_NE(findings[0].reason.find("Cost"), std::string::npos);
}

TEST(ReviewHeuristics, AChangedSignatureWhoseCallerWasNotChangedIsFlagged)
{
	ReviewFunctionUse use = Use("Move", false);
	use.function.signatureChanged = true;
	use.callers.push_back({ "Axis::Home", "src/Axis.cpp", 40, false, false });
	const std::vector<ReviewFinding> findings = HeuristicChangedSignature({ use });
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].rule, "h-callers-changed-signature");
	EXPECT_NE(findings[0].reason.find("Axis::Home"), std::string::npos);
}

TEST(ReviewHeuristics, AChangedSignatureIsQuietWhenCallersChangedToo)
{
	ReviewFunctionUse changedToo = Use("Move", false);
	changedToo.function.signatureChanged = true;
	changedToo.callers.push_back({ "Axis::Home", "src/Axis.cpp", 40, false, true });
	ReviewFunctionUse onlyTests = Use("Stop", false);
	onlyTests.function.signatureChanged = true;
	onlyTests.callers.push_back({ "TEST(A, B)", "tests/A.cpp", 3, true, false });
	ReviewFunctionUse same = Use("Run", false);
	same.callers.push_back({ "Axis::Home", "src/Axis.cpp", 40, false, false });   // signature not changed
	const std::vector<ReviewFinding> findings = HeuristicChangedSignature({ changedToo, onlyTests, same });
	EXPECT_TRUE(findings.empty()) << (findings.empty() ? std::string() : findings[0].reason);
}

TEST(ReviewHeuristics, ChangedFunctionsAreTheOnesWithAnAddedLine)
{
	ReviewFunctionSpan old;
	old.name = old.qualifiedName = "Old";
	old.startLine = 1;
	old.endLine = 3;
	ReviewFunctionSpan edited;
	edited.name = edited.qualifiedName = "Edited";
	edited.startLine = 5;
	edited.endLine = 9;
	ReviewFunctionSpan fresh;
	fresh.name = fresh.qualifiedName = "Fresh";
	fresh.startLine = 11;
	fresh.endLine = 13;
	const std::set<int> added = { 7, 11, 12, 13 };
	const std::vector<ReviewFunctionSpan> changed = ReviewChangedFunctions({ old, edited, fresh }, added, {}, {});
	ASSERT_EQ(changed.size(), 2u);
	EXPECT_EQ(changed[0].name, "Edited");
	EXPECT_FALSE(changed[0].isNew);
	EXPECT_EQ(changed[1].name, "Fresh");
	EXPECT_TRUE(changed[1].isNew);
}

TEST(ReviewHeuristics, ASignatureLineThatChangedTextIsASignatureChange)
{
	ReviewFunctionSpan move;
	move.name = move.qualifiedName = "Move";
	move.startLine = 1;
	move.endLine = 4;
	const std::set<int> added = { 1 };
	const std::map<int, std::string> now = { { 1, "void Move(int target, double speed)" } };
	const std::vector<ReviewFunctionSpan> changed = ReviewChangedFunctions({ move }, added, { "void Move(int target)" }, now);
	ASSERT_EQ(changed.size(), 1u);
	EXPECT_TRUE(changed[0].signatureChanged);
	// A removed line of another function does not count.
	EXPECT_FALSE(ReviewChangedFunctions({ move }, added, { "void Stop()" }, now)[0].signatureChanged);
}

TEST(ReviewHeuristics, CodeOnlyDropsCommentsStringsAndBlockComments)
{
	bool block = false;
	EXPECT_EQ(ReviewCodeOnly("int a = 1; // delete x", block), "int a = 1; ");
	EXPECT_EQ(ReviewCodeOnly("Log(\"new thing\");", block), "Log(\"\");");
	EXPECT_FALSE(block);
	EXPECT_EQ(ReviewCodeOnly("int b; /* start", block), "int b; ");
	EXPECT_TRUE(block);
	EXPECT_EQ(ReviewCodeOnly("still comment delete y */ int c;", block), " int c;");
	EXPECT_FALSE(block);
}

// ---- findings: dedupe, rank, the diff -------------------------------------------------------------------------------------------

TEST(ReviewFindings, DedupeMergesTheSameRuleOnTheSameFileWithinTwoLines)
{
	const std::vector<ReviewFinding> merged = DedupeFindings({ Finding("h-raw-new", "src/T.cpp", 6), Finding("h-raw-new", "src/T.cpp", 8), Finding("h-raw-new", "src/T.cpp", 9) });
	ASSERT_EQ(merged.size(), 2u);   // 6 and 8 are one, 9 is more than two lines from the first (6)
	EXPECT_EQ(merged[0].line, 6);
	EXPECT_EQ(merged[0].id, "h-raw-new@src/T.cpp:6");
	EXPECT_EQ(merged[1].line, 9);
}

TEST(ReviewFindings, DedupeKeepsDifferentRulesFilesAndFarLines)
{
	const std::vector<ReviewFinding> merged = DedupeFindings({ Finding("h-raw-new", "src/T.cpp", 6), Finding("h-naming-local", "src/T.cpp", 6), Finding("h-raw-new", "src/U.cpp", 6), Finding("h-raw-new", "src/T.cpp", 30) });
	EXPECT_EQ(merged.size(), 4u);
}

TEST(ReviewFindings, TheSameDefectFromTwoToolsIsOneFindingWithBothListed)
{
	ReviewFinding team = Finding("h-raw-new", "src/T.cpp", 6, "warning", "rules");
	ReviewFinding analyser = Finding("msvc:C26409", "src/T.cpp", 6, "error", "rules");
	analyser.evidence = "msvc says: avoid new";
	const std::vector<ReviewFinding> merged = DedupeFindings({ analyser, team });
	ASSERT_EQ(merged.size(), 1u);
	EXPECT_EQ(merged[0].rule, "h-raw-new");        // the more specific (team) rule wins
	EXPECT_EQ(merged[0].severity, "error");        // the higher severity wins
	ASSERT_FALSE(merged[0].alsoSeenBy.empty());
	EXPECT_EQ(merged[0].alsoSeenBy[0], "msvc:C26409");
	EXPECT_NE(merged[0].evidence.find("msvc says"), std::string::npos);
}

TEST(ReviewFindings, TwoNamingFindingsOnOneLineAreOneThingToRename)
{
	const std::vector<ReviewFinding> merged = DedupeFindings({ Finding("naming-class", "src/R.h", 2), Finding("naming-member", "src/R.h", 2) });
	ASSERT_EQ(merged.size(), 1u);
	EXPECT_EQ(merged[0].rule, "naming-class");
	// ... but naming findings on different lines stay apart.
	EXPECT_EQ(DedupeFindings({ Finding("naming-class", "src/R.h", 2), Finding("naming-member", "src/R.h", 3) }).size(), 2u);
}

TEST(ReviewFindings, RuleMeaningMapsAnalyserIdsToTheTeamRule)
{
	EXPECT_EQ(ReviewRuleMeaning("clang-tidy:cppcoreguidelines-owning-memory"), "h-raw-new");
	EXPECT_EQ(ReviewRuleMeaning("msvc:C9999"), "C9999");
	EXPECT_EQ(ReviewRuleMeaning("thread-never-joined"), "thread-never-joined");
}

TEST(ReviewFindings, RankOrdersBySeverityThenConfidenceThenGroupThenPath)
{
	ReviewFinding naming = Finding("naming-class", "src/A.h", 2);
	ReviewFinding thread = Finding("thread-unlocked-member", "src/W.cpp", 9);
	ReviewFinding heuristic = Finding("h-naming-local", "src/Axis.cpp", 7);
	heuristic.confidence = "medium";
	ReviewFinding note = Finding("h-no-test", "src/Path.cpp", 1, "note");
	note.confidence = "medium";
	ReviewFinding error = Finding("detached-thread", "src/Z.cpp", 4, "error");
	std::vector<ReviewFinding> list = { note, heuristic, naming, thread, error };
	RankFindings(list);
	ASSERT_EQ(list.size(), 5u);
	EXPECT_EQ(list[0].rule, "detached-thread");              // the error first
	EXPECT_EQ(list[1].rule, "thread-unlocked-member");       // warnings: high confidence before medium, concurrency before naming
	EXPECT_EQ(list[2].rule, "naming-class");
	EXPECT_EQ(list[3].rule, "h-naming-local");
	EXPECT_EQ(list[4].rule, "h-no-test");
	for (std::size_t index = 0; index < list.size(); ++index)
		EXPECT_EQ(list[index].rank, static_cast<int>(index) + 1);
}

TEST(ReviewFindings, ModelPriorityOnlyMovesOtherwiseEqualFindings)
{
	ReviewFinding first = Finding("naming-class", "src/A.h", 2);
	ReviewFinding second = Finding("naming-class", "src/B.h", 2);
	second.modelPriority = 1;
	first.modelPriority = 3;
	std::vector<ReviewFinding> list = { first, second };
	RankFindings(list);
	EXPECT_EQ(list[0].path, "src/B.h");
	// A warning never goes below a note because of the model.
	ReviewFinding note = Finding("h-no-test", "src/A.h", 1, "note");
	note.modelPriority = 1;
	ReviewFinding warning = Finding("naming-class", "src/A.h", 5);
	warning.modelPriority = 3;
	list = { note, warning };
	RankFindings(list);
	EXPECT_EQ(list[0].rule, "naming-class");
}

TEST(ReviewFindings, JsonRoundTripKeepsEveryField)
{
	ReviewFinding finding = Finding("h-raw-new", "src/T.cpp", 6);
	finding.explainedBy = "local";
	finding.confidence = "medium";
	finding.rank = 3;
	finding.modelPriority = 2;
	finding.symbol = "LogTiming";
	finding.alsoSeenBy = { "msvc:C26409" };
	const ReviewFinding back = ReviewFindingFromJson(ReviewFindingToJson(finding));
	EXPECT_EQ(back.id, finding.id);
	EXPECT_EQ(back.explainedBy, "local");
	EXPECT_EQ(back.rank, 3);
	EXPECT_EQ(back.modelPriority, 2);
	EXPECT_EQ(back.symbol, "LogTiming");
	EXPECT_EQ(back.alsoSeenBy, finding.alsoSeenBy);
	EXPECT_TRUE(ReviewFindingComplete(back));
	ReviewFinding bare;
	EXPECT_FALSE(ReviewFindingComplete(bare));
	EXPECT_EQ(ReviewFindingPlace(back), "src/T.cpp:6");
}

TEST(ReviewFindings, TheDiffTellsWhichLinesWereAddedAndRemoved)
{
	const std::string diff =
		"diff --git a/src/Axis.cpp b/src/Axis.cpp\n"
		"index 111..222 100644\n"
		"--- a/src/Axis.cpp\n"
		"+++ b/src/Axis.cpp\n"
		"@@ -3,2 +3,5 @@ void Move(int target)\n"
		" {\n"
		"-\tOld();\n"
		"+\tint last_target = target;\n"
		"+\tDrive(last_target);\n"
		"+\tNew();\n"
		" }\n"
		"diff --git a/src/New.cpp b/src/New.cpp\n"
		"new file mode 100644\n"
		"--- /dev/null\n"
		"+++ b/src/New.cpp\n"
		"@@ -0,0 +1,2 @@\n"
		"+int a;\n"
		"+int b;\n"
		"diff --git a/src/Gone.cpp b/src/Gone.cpp\n"
		"deleted file mode 100644\n"
		"--- a/src/Gone.cpp\n"
		"+++ /dev/null\n"
		"@@ -1,2 +0,0 @@\n"
		"-int c;\n"
		"-int d;\n";
	const std::map<std::string, std::set<int>> added = DiffAddedLines(diff);
	ASSERT_EQ(added.count("src/Axis.cpp"), 1u);
	EXPECT_EQ(added.at("src/Axis.cpp"), (std::set<int>{ 4, 5, 6 }));
	EXPECT_EQ(added.at("src/New.cpp"), (std::set<int>{ 1, 2 }));
	EXPECT_EQ(added.count("src/Gone.cpp"), 0u);
	EXPECT_EQ(DiffNewPaths(diff), (std::vector<std::string>{ "src/Axis.cpp", "src/New.cpp" }));
	const std::map<std::string, std::vector<std::string>> removed = DiffRemovedLines(diff);
	EXPECT_EQ(removed.at("src/Axis.cpp"), (std::vector<std::string>{ "\tOld();" }));
	EXPECT_EQ(removed.count("src/Gone.cpp"), 0u);   // a deleted file has no new path
}
