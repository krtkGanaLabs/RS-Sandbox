#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// Nightly flows (docs/plans/nightly.md): the schedule arithmetic, the run model that turns suite results into a Morning
	// report (new failures, flaky tests, slow steps), and the report files. Pure C++: no clock of its own, no network, no UI.

	// ---- Schedule ------------------------------------------------------------------------------------------------------
	// A local wall-clock time to the minute. The arithmetic is on the calendar only (no time zones, no daylight saving): a
	// due time is "02:30 on that day", whatever the clock did overnight.
	struct NightlyTime
	{
		int year = 1970;
		int month = 1;
		int day = 1;
		int hour = 0;
		int minute = 0;
	};

	std::int64_t NightlyMinutes(const NightlyTime& time);       // minutes since 1970-01-01 00:00
	NightlyTime NightlyFromMinutes(std::int64_t minutes);
	int NightlyWeekday(const NightlyTime& time);                // 0 = Monday ... 6 = Sunday
	std::optional<NightlyTime> ParseNightlyTime(const std::string& text);   // "2026-11-15T21:00" or "2026-11-15 21:00"
	std::string FormatNightlyTime(const NightlyTime& time);     // "2026-11-16 02:30"
	std::string FormatNightlyDay(const NightlyTime& time);      // "Mon 16 Nov 02:30"
	NightlyTime NightlyNow();                                   // the machine's local time

	inline bool operator<(const NightlyTime& a, const NightlyTime& b) { return NightlyMinutes(a) < NightlyMinutes(b); }
	inline bool operator==(const NightlyTime& a, const NightlyTime& b) { return NightlyMinutes(a) == NightlyMinutes(b); }

	struct NightlySchedule
	{
		bool enabled = false;
		int minuteOfDay = 2 * 60 + 30;          // 02:30
		unsigned days = 0x1F;                   // bit 0 Monday ... bit 6 Sunday; default Monday to Friday
		std::optional<NightlyTime> since;       // when it was switched on: due times before it are not missed
	};

	std::optional<int> ParseTimeOfDay(const std::string& text);            // "02:30" or "2:30" -> minutes; nothing when not a time
	std::string FormatTimeOfDay(int minuteOfDay);                          // "02:30"
	std::optional<unsigned> ParseNightlyDays(const std::string& text);     // "Mon,Tue,Wed" -> mask; nothing for an unknown name or no day
	std::string FormatNightlyDays(unsigned days);                          // "Mon,Tue,Wed,Thu,Fri"
	const char* NightlyDayName(int weekday);                               // "Mon" ...

	// The first due time after `now`; nothing when off or no day is picked.
	std::optional<NightlyTime> NightlyNextRun(const NightlySchedule& schedule, const NightlyTime& now);
	// The latest due time at or before `now` (looking back eight days).
	std::optional<NightlyTime> NightlyLastDue(const NightlySchedule& schedule, const NightlyTime& now);
	// The missed due time to catch up on once, or nothing: the last due time is after the last run (and after `since`).
	// Several missed nights give one catch-up, never several.
	std::optional<NightlyTime> NightlyCatchUp(const NightlySchedule& schedule, const NightlyTime& now, const std::optional<NightlyTime>& lastRun);

	// ---- Run model -----------------------------------------------------------------------------------------------------
	enum class NightlyTestState { Passed, Failed, Skipped };
	struct NightlyTest
	{
		std::string name;
		NightlyTestState state = NightlyTestState::Passed;
		double seconds = 0.0;
	};
	// Runs a suite: every test when `only` is empty, else just the named ones (the rerun). Looks at `cancel` between tests.
	using NightlySuiteRun = std::function<std::vector<NightlyTest>(const std::vector<std::string>& only, const std::atomic<bool>& cancel)>;
	struct NightlySuite
	{
		std::string name;
		std::string tier;                 // fast, merge, full, nightly
		bool approved = true;             // a suite that is not approved is listed as waiting and does not run
		NightlySuiteRun run;
		// The real run (RedSquirrelNightlyReal.h). part: unit, ui or testbench (the sub-step it belongs to; empty: none). log: the
		// file the suite wrote, relative to the report folder. skipBefore: a reason it cannot run (checked first); skipAfter: a
		// reason found while it ran, e.g. a fixture maker that is not available ("waiting for approval ..." marks it as waiting).
		std::string part;
		std::string log;
		std::function<std::string()> skipBefore;
		std::function<std::string()> skipAfter;
		std::string rerunLog;             // the log of the rerun when the whole suite is rerun (click scripts), relative to the report folder
	};
	struct NightlyStepOutcome
	{
		bool ok = true;
		std::string note;
		std::string log;                  // relative to the report folder
		bool skipped = false;             // not run, and the note says why: neither a pass nor a failure
		std::vector<std::string> details;   // lines under the note in the report, e.g. the new static findings
	};
	using NightlyStepRun = std::function<NightlyStepOutcome(const std::atomic<bool>& cancel)>;

	struct NightlyPlan
	{
		NightlyStepRun build;             // empty: the step is off (the installed build is used)
		NightlyStepRun staticAnalysis;
		NightlyStepRun scale;
		std::vector<NightlySuite> suites;
		std::function<std::vector<std::string>()> freezes;       // "step: what froze", read for the report
		std::function<std::vector<std::string>()> screenshots;   // golden pictures awaiting approval
	};

	struct NightlyTestRef
	{
		std::string suite;
		std::string name;
	};
	struct NightlySuiteReport
	{
		std::string name;
		std::string tier;
		int passed = 0;
		int failed = 0;
		int flaky = 0;
		int skipped = 0;
		double seconds = 0.0;
		bool waiting = false;             // not approved: did not run
		std::string part;
		std::string log;
		std::string rerunLog;             // set when the suite was rerun as a whole: the rerun's log, next to log
		std::string skipReason;           // why it did not run (skipped counts 1)
		std::vector<std::string> failedNames;
		std::vector<std::string> flakyNames;
	};
	struct NightlyStepReport
	{
		std::string id;                   // build, suites, static, scale, report
		std::string title;
		std::string state;                // off, passed, failed, stopped, skipped
		double seconds = 0.0;
		std::string note;
		std::string log;                  // relative to the report folder
		std::vector<std::string> details; // lines under the note (the new static findings)
		std::vector<NightlyStepReport> parts;   // the sub-steps of Run suites: Unit tests, Click-through tests, TestBench suites
	};
	struct NightlySlowStep
	{
		std::string name;
		double seconds = 0.0;
		double baseline = 0.0;
	};

	inline constexpr const char* kNightlyPassed = "Passed";
	inline constexpr const char* kNightlyFailed = "Failed";
	inline constexpr const char* kNightlyStopped = "Stopped by you";

	struct NightlyReport
	{
		int seq = 0;                      // 1, 2, 3 ... in the order the reports were kept
		std::string folder;               // its folder under the reports root
		std::string started;              // "2026-11-15 21:00"
		double seconds = 0.0;
		std::string overall;              // Passed, Failed or Stopped by you
		bool manual = false;              // Run now
		bool caughtUp = false;            // started by the catch-up at launch
		std::string kind;                 // empty: the Nightly check; "bench": a Bench run (docs/plans/bench.md). Same format otherwise.
		std::string commit;               // the revision that was tested (HEAD of the tested repository); empty when not known. Failure triage reads it.
		std::vector<NightlyStepReport> steps;
		std::vector<NightlySuiteReport> suites;
		std::vector<NightlyTestRef> failed;        // failed on the run and on the rerun
		std::vector<NightlyTestRef> newFailures;   // failed now, did not fail in the previous report
		std::vector<NightlyTestRef> flaky;         // failed, then passed on rerun
		std::vector<std::string> freezes;
		std::vector<std::string> screenshots;
		std::vector<NightlySlowStep> slowSteps;
		int FailedCount() const { return static_cast<int>(failed.size()); }
		int FlakyCount() const { return static_cast<int>(flaky.size()); }
	};

	// Called as each step starts: 1-based step, how many steps there are (5), its title.
	using NightlyProgress = std::function<void(int step, int total, const std::string& title)>;

	// Runs the plan. Steps in order: Build, Run suites, Static analysis, Scale benchmark, Morning report. A step that is off is
	// listed as off; after `cancel` is set the rest are skipped except the Morning report, which always runs. `previous` is the
	// baseline report (the night before), or null. Blocks; run it on a background task. The report is built, not yet written.
	NightlyReport RunNightly(const NightlyPlan& plan, const NightlyReport* previous, const std::atomic<bool>& cancel, const NightlyProgress& progress);

	// The same run, one step at a time, for a flow whose nodes are the steps (the "Nightly check" preset). RunStep(0..3) runs Build, Run
	// suites, Static analysis and Scale benchmark (the steps before it first, a step already run is not run again); Finish runs the
	// Morning report, and everything not run yet is run first. After Finish the report is final: more calls return it.
	class NightlyRunner
	{
	public:
		NightlyRunner(NightlyPlan plan, const NightlyReport* previous, const std::atomic<bool>& cancel, NightlyProgress progress);
		void RunStep(int index);
		NightlyReport Finish();
		bool Finished() const { return finished; }
		const NightlyReport& Report() const { return report; }   // so far: the steps run until now

	private:
		NightlyPlan plan;
		std::optional<NightlyReport> baseline;
		const std::atomic<bool>& cancel;
		NightlyProgress progress;
		std::chrono::steady_clock::time_point start;
		NightlyReport report;
		int next = 0;
		bool stepFailed = false;
		bool stopped = false;
		bool finished = false;
	};

	// The newest report that was not stopped: what the next report is compared with.
	const NightlyReport* NightlyBaseline(const std::vector<NightlyReport>& newestFirst);
	// A step or suite is slow against the baseline when more than 20% and 40 ms slower (the scale run's rule).
	bool NightlyIsSlower(double seconds, double baseline);

	// ---- Files ---------------------------------------------------------------------------------------------------------
	nlohmann::json NightlyReportToJson(const NightlyReport& report);
	NightlyReport NightlyReportFromJson(const nlohmann::json& json);
	std::string NightlyReportToMarkdown(const NightlyReport& report);

	// Reports kept under a root as <root>/<name>/report.md and report.json. The newest ones stay; older folders go.
	class NightlyStore
	{
	public:
		explicit NightlyStore(std::filesystem::path root, int keep = 30) : root(std::move(root)), keep(keep) {}
		// Newest first. Unreadable folders are skipped.
		std::vector<NightlyReport> Load() const;
		// Gives the report its seq and folder, writes both files, trims old folders; the folder written, or empty on failure.
		std::filesystem::path Save(NightlyReport& report) const;
		const std::filesystem::path& Root() const { return root; }
		// The folder a report started at that time gets (its logs may be written there before the report is saved).
		std::filesystem::path FolderFor(const std::string& started) const;
	private:
		std::filesystem::path root;
		int keep = 30;
	};
}
