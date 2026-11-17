---
source: RSCore/Nightly/RedSquirrelNightly.cpp
sha256: ae763e6c8a2ee36e3e3580c8c54912376ebd2e6e6a1a121b13b91e3cd232795d
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelNightly.cpp
**In one line:** Works out when the nightly run is due, runs its steps in order, and saves and reads its reports.

## How it works
- Schedule helpers parse and format times and weekdays (`ParseNightlyTime()`, `ParseNightlyDays()`, `FormatNightlyTime()`). `NightlyNextRun()` gives the next run time.
- `NightlyCatchUp()` decides whether a missed run should run now. It says no when the schedule was switched on after the due time, or when a run has happened since.
- `NightlyRunner` runs the steps in order through `RunStep()`. The steps are build, suites, static analysis and scale. A step is marked `off`, `skipped` or run, and a cancel flag stops the rest.
- `NightlyIsSlower()` flags a step as slower when it is more than 20 percent and more than 0.04 s over the baseline. `NightlyBaseline()` picks the baseline from earlier reports.
- `RunNightly()` runs the whole plan and returns a `NightlyReport`. `NightlyReportToJson()`, `NightlyReportFromJson()` and `NightlyReportToMarkdown()` save and show it.

## Who uses it
- `ui/imgui/RedSquirrel/GUI/GUI_RedSquirrelNightly.cpp` -> `NightlyCatchUp()`, `RunNightly()`, `NightlyNextRun()`.
- `RSCore/Tests/RedSquirrelNightlyTests.cpp` -> schedule and runner checks.
- `RSCore/Tests/RedSquirrelNightlySummaryTests.cpp` -> report summaries.
- `RSCore/Tests/RedSquirrelTriageTests.cpp` -> the nightly report types.

## Watch out for
- `RunStep()` runs the steps before it first, so a step can never run out of order.
- The step list is fixed by `kStepCount` and `kStepTitles`. Changing the order changes the report format.
- Keep `NightlyCatchUp()` strict. Without the "since" and "last run" checks, a missed night could run again and again.
- `RunNightly()` runs on the calling thread. The UI calls it from a background task, so keep it off the UI thread.
