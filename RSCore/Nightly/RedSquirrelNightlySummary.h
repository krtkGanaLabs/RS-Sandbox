#pragma once

// The Nightly summary (Phase 3, step 6d; docs/plans/nightlysummary.md): one Nightly report and the ones before it in, one card out: the headline, what changed since
// the previous night (new, fixed, still failing for N nights), the flaky tests, the slowest suites and the timing changes, and the commits in range. Pure C++: no clock, no
// git process, no UI, no network. What needs the disk (suite logs) and git (the commits in a range) comes in through the Triage readers, so the same code runs in the job
// and in the tests. The grouping, the flaky check and the last-green range are Triage's (RedSquirrelTriage.h), not copies of it. Rules only; nothing here writes anywhere.

#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelNightly.h"
#include "RedSquirrelTriage.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	enum class NightlySummaryState { Green, Failed, DidNotRun };

	// One test in the "what changed" lists.
	struct NightlySummaryTest
	{
		std::string test;
		std::vector<std::string> suites;     // the suites that failed it (tonight; for a fixed test: last time)
		std::string location;                // "tests/AxisTests.cpp:12" when tonight's log has it
		std::string flakyLabel;              // "flaky, seen 2 of 5" when the Triage flaky check marks it
		int nights = 0;                      // still failing: consecutive reports it failed in, tonight included; fixed: how many it had failed before tonight
	};

	struct NightlySummaryFlaky
	{
		std::string test;
		int seen = 0;                        // reports of the window in which it failed (tonight included)
		int of = 0;                          // reports of the window in which it ran (tonight included)
		std::string Label() const;           // "flaky, seen 2 of 5"
	};

	struct NightlySummaryTiming
	{
		std::string suite;
		double seconds = 0.0;
		double median = 0.0;                 // of the same suite in the last reports; 0 when there are too few
		double percent = 0.0;                // (seconds - median) / median * 100, signed
		int samples = 0;
		std::string Text() const;            // "unit-merge 0.9 s, +125 % against 0.4 s"
	};

	struct NightlySummary
	{
		int reportSeq = 0;
		std::string reportStarted;
		std::string commit;
		std::string overall;
		NightlySummaryState state = NightlySummaryState::Green;
		int failures = 0;                    // failed tests of the report (a test failing in two suites counts twice, like the triage)
		int groups = 0;                      // Triage groups: failures with one signature are one group

		bool hasPrevious = false;            // an earlier report that ran to compare with
		int previousSeq = 0;
		std::string previousStarted;
		std::vector<NightlySummaryTest> newFailures;   // sorted by test name
		std::vector<NightlySummaryTest> fixed;
		std::vector<NightlySummaryTest> stillFailing;
		std::vector<NightlySummaryFlaky> flaky;

		bool hasTimings = false;             // the report holds suite durations
		std::vector<NightlySummaryTiming> slowest;     // at most 3, slowest first
		std::vector<NightlySummaryTiming> changes;     // more than 20 % (and 40 ms) away from the median, biggest change first
		int timingReports = 0;               // how many older reports the medians may read (5)

		int commitsInRange = -1;             // -1: not known (no commit recorded, no repository)
		std::string rangeBase;               // "last green night" or "previous night"
		std::string rangeStarted;            // the report that starts the range
		std::string rangeCommit;

		std::string Headline() const;        // "Green", "4 failures in 3 groups", "Didn't run"
		std::string CommitsText() const;     // "3 commits since the last green night (2026-11-15 02:30)", or why not known
		std::string ChangeLine(const NightlySummaryTest& item, const char* kind) const;   // kind: "new", "fixed" or "still"
		std::string Markdown() const;
		int FlakyCount() const { return static_cast<int>(flaky.size()); }
	};

	// Did the night run: it was not stopped and at least one suite ran.
	bool NightlyReportRan(const NightlyReport& report);
	NightlySummaryState NightlySummaryStateOf(const NightlyReport& report);
	// The failed test names of a report (suite stripped), with the suites that failed each, sorted by name.
	std::vector<std::pair<std::string, std::vector<std::string>>> NightlyFailedTestNames(const NightlyReport& report);
	// The median of the values (0 for none).
	double NightlyMedian(std::vector<double> values);

	// What the stages share (the job keeps it between its steps).
	struct NightlySummaryWork
	{
		std::vector<TriageGroup> groups;
		std::vector<TriageHistoryRun> history;
	};

	// ---- the stages (the job runs them one per step; RunNightlySummary runs all) -----------------------------------------------------
	// 1. The header and the failures of the report, grouped like the triage (collect + group).
	void NightlySummaryGroup(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const TriageReaders& readers);
	// 2. New, fixed and still failing against the previous report that ran; the flaky list (Triage's check over the last `window` reports).
	void NightlySummaryCompare(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst,
		const TriageReaders& readers, int window = 10);
	// 3. The slowest suites and the changes against the median of the last `reports` older reports.
	void NightlySummaryTimings(NightlySummary& summary, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst, int reports = 5);
	// 4. The commits in the range: after the last green report for a failed night, after the previous report otherwise. `commits` is the Triage git reader (may be empty).
	void NightlySummaryCommits(NightlySummary& summary, NightlySummaryWork& work, const NightlyReport& report, const std::vector<NightlyReport>& olderNewestFirst,
		const std::function<std::vector<TriageCommit>(const std::string& from, const std::string& to)>& commits);

	struct NightlySummaryInput
	{
		NightlyReport report;
		std::vector<NightlyReport> olderNewestFirst;
		TriageReaders readers;
		std::function<std::vector<TriageCommit>(const std::string& from, const std::string& to)> commits;
		int window = 10;
		int timingReports = 5;
	};
	NightlySummary RunNightlySummary(const NightlySummaryInput& input);

	nlohmann::json NightlySummaryToJson(const NightlySummary& summary);
	NightlySummary NightlySummaryFromJson(const nlohmann::json& json);
}
