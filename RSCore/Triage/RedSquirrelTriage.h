#pragma once

// Failure triage (Phase 3, step 6a; docs/plans/triage.md): a failed Nightly report in, one group per distinct failure out, each with its evidence, a
// known-flaky label, the ranked suspect commits and a draft bug report. Pure C++: no clock, no git process, no UI, no network. What needs the disk
// (a suite log, the screenshots of a report) and git (the commits in a range) comes in through the readers, so the same code runs in the job, in the
// tests and in the evaluation set. Rules only; nothing here writes anywhere.

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelNightly.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	struct TriageFrame
	{
		std::string file;
		int line = 0;
		std::string function;
	};

	// One block of a gtest style log: from "[ RUN      ] <test>" to "[  FAILED  ] <test>".
	struct TriageLogBlock
	{
		std::string test;
		std::string file;                    // the assert location ("<file>:<line>: Failure")
		int line = 0;
		std::string message;                 // the lines under the location, without the stack lines, joined with newlines
		std::vector<TriageFrame> stack;      // "at <file>:<line> in <function>" lines, top frame first
		std::vector<std::string> lines;      // the block (at most 12 lines) and up to 2 lines before it
	};
	std::vector<TriageLogBlock> TriageParseLog(const std::string& text);

	// A failed test of the report, with the evidence found for it.
	struct TriageFailure
	{
		std::string suite;
		std::string test;
		std::string part;                    // unit, ui, testbench or empty (the suite's part: how to rerun)
		std::string file;                    // the assert location; empty when the log has no block of the test
		int line = 0;
		std::string message;
		std::vector<TriageFrame> stack;
		std::vector<std::string> logLines;
		std::vector<std::string> screenshots;   // relative to the report folder
		std::string Location() const;        // "tests/AxisTests.cpp:12", or empty
	};

	// The text of a file of a report (a suite log, relative to the report's folder), or empty; and the fail screenshots of a test (relative paths).
	struct TriageReaders
	{
		std::function<std::string(const NightlyReport& report, const std::string& relative)> readLog;
		std::function<std::vector<std::string>(const NightlyReport& report, const std::string& test)> screenshots;
	};

	// ---- signature -------------------------------------------------------------------------------------------------------------
	// Numbers become #, hex addresses <hex>, paths <path>, dates and clock times <time>; spaces and line ends collapse to one space.
	std::string TriageNormalizeMessage(const std::string& message);
	// "Foo/Bar.Test/3" -> "Foo/Bar.Test/#": the instance number of a parameterized test is not part of its name.
	std::string TriageNormalizeTest(const std::string& test);
	// test | assert file:line | normalized message
	std::string TriageSignature(const std::string& test, const std::string& file, int line, const std::string& message);
	std::string TriageSignature(const TriageFailure& failure);

	// ---- commits and suspects -------------------------------------------------------------------------------------------------
	struct TriageCommit
	{
		std::string sha;
		std::string subject;
		std::string author;
		std::vector<std::string> files;
	};
	struct TriageSuspect
	{
		std::string sha;
		std::string subject;
		int score = 0;
		std::string reason;                  // "changes src/Watcher.cpp, the top stack frame"
		std::vector<std::string> files;      // the files of the commit that matched
	};

	// ---- groups ------------------------------------------------------------------------------------------------------------------
	struct TriageGroup
	{
		std::string signature;
		std::string test;
		std::string part;
		std::string file;
		int line = 0;
		std::string message;
		std::vector<TriageFrame> stack;
		std::vector<std::string> suites;     // the suites that failed it, in report order
		std::vector<std::string> logLines;
		std::vector<std::string> screenshots;
		bool flaky = false;
		int flakySeen = 0;                   // reports of the window in which it failed (this one included)
		int flakyOf = 0;                     // reports of the window in which it ran (this one included)
		std::vector<TriageSuspect> suspects;
		std::string rerun;                   // the command that runs the one test
		std::string draft;                   // the bug report, markdown
		int Failures() const { return static_cast<int>(suites.size()); }
		std::string Location() const;        // "tests/AxisTests.cpp:12", or empty
		std::string FlakyLabel() const;      // "flaky, seen 2 of 5", or empty
		std::string Title() const;           // "Axis.RetriggerKeepsTarget fails in tests/AxisTests.cpp:12"
	};

	// What an older report says about a test: its suite did not run, it ran and passed, it failed with this signature, or it failed with another one.
	enum class TriageOutcome { NotRun, Passed, Failed, OtherFailure };   // OtherFailure: it failed with another signature

	// One older report, reduced to what the flaky check reads.
	struct TriageHistoryRun
	{
		int seq = 0;
		std::string started;
		std::string commit;
		bool green = false;                  // overall Passed
		std::vector<std::string> suitesRan;
		// suite|test -> signature of that failure ("" when the old log has no block of it: matches any signature of the test)
		std::map<std::string, std::string> failures;
		TriageOutcome OutcomeOf(const std::string& suite, const std::string& test, const std::string& signature) const;
	};

	// ---- the steps ---------------------------------------------------------------------------------------------------------------
	// Step 2: the failed tests of the report with their evidence (log lines around the failure, assert, stack, screenshots).
	std::vector<TriageFailure> TriageCollect(const NightlyReport& report, const TriageReaders& readers);
	// Step 3: failures with one signature are one group. Order: not flaky first (set by the flaky check), more failures first, then test name.
	std::vector<TriageGroup> TriageGroupFailures(const std::vector<TriageFailure>& failures);
	void TriageSortGroups(std::vector<TriageGroup>& groups);
	// Step 4: the last `window` reports (this one included) are the history; olderNewestFirst are the reports before this one.
	std::vector<TriageHistoryRun> TriageHistory(const std::vector<NightlyReport>& olderNewestFirst, const TriageReaders& readers);
	void TriageMarkFlaky(std::vector<TriageGroup>& groups, const std::vector<TriageHistoryRun>& olderNewestFirst, int window = 10);
	// The newest older report that passed and has a commit; null when there is none.
	const TriageHistoryRun* TriageLastGreen(const std::vector<TriageHistoryRun>& olderNewestFirst);
	// Step 5: scores (assert file 5, top stack frame 4, other frame 2, a test file named like the fixture 3), best first, at most `limit`.
	std::vector<TriageSuspect> TriageRankSuspects(const TriageGroup& group, const std::vector<TriageCommit>& commits, int limit = 3);
	void TriageAddSuspects(std::vector<TriageGroup>& groups, const std::vector<TriageCommit>& commits, int limit = 3);
	// Step 6: the draft of one group (after the flaky check and the suspects).
	struct TriageContext
	{
		std::string reportStarted;
		std::string commit;
		std::string greenStarted;
		std::string greenCommit;
	};
	std::string TriageRerunCommand(const TriageGroup& group);
	std::string TriageBugReport(const TriageGroup& group, const TriageContext& context);
	void TriageDraftAll(std::vector<TriageGroup>& groups, const TriageContext& context);

	// ---- the whole run -----------------------------------------------------------------------------------------------------------
	struct TriageInput
	{
		NightlyReport report;
		std::vector<NightlyReport> olderNewestFirst;
		TriageReaders readers;
		// The commits after `from` up to `to` (git log --name-only from..to), newest first; empty `from`: none are asked for.
		std::function<std::vector<TriageCommit>(const std::string& from, const std::string& to)> commits;
		int window = 10;
		int maxSuspects = 3;
	};
	struct TriageResult
	{
		std::string reportStarted;
		int reportSeq = 0;
		std::string commit;
		std::string greenStarted;
		std::string greenCommit;
		int failures = 0;
		int commitsScanned = 0;
		std::vector<TriageGroup> groups;
		int FlakyCount() const;
		std::string Summary() const;         // "4 failures in 3 groups, 1 known flaky"
	};
	TriageResult RunTriage(const TriageInput& input);

	nlohmann::json TriageResultToJson(const TriageResult& result);
	TriageResult TriageResultFromJson(const nlohmann::json& json);
}
