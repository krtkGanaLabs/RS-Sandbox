#pragma once

// TestBench: integration test suites as data (rs-testsuite/1). Written by people, drafted by agents, run by
// rstest, the app or a scheduled task. A suite runs only after a person approved its exact content.

#include <map>
#include "ProcessCatalog.h"

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace redsquirrel::testbench
{
    using Json = nlohmann::json;

    // The step kinds, as an integration engineer uses them.
    enum class StepKind
    {
        Run,          // start a program (argv, no shell); expect its exit code and output
        Script,       // run an approved .ps1 inside the repository (pinned by hash)
        ExpectFile,   // a file exists, is newer than the run's start, holds a pattern
        Wait,         // sleep
        WaitFor,      // poll a file or a log until a pattern appears
        LogMark,      // remember where a log file ends now
        ExpectLog,    // since the mark: a pattern appears (or does not: reject)
        Screenshot,   // the desktop, into the run's artifacts
        Set,          // a variable for later steps
        Note,         // a line in the report
        Apace,        // one line to APACE's remote control, checked by RS Guard first
        ApaceExpect,  // a read line whose reply must match a pattern
        ApaceWait,    // a read line repeated until its reply matches
        App,          // RedSquirrelApp --script: clicks through the app as a .rsui says (pinned by hash); its report decides
        AppStart,     // a program bench.json names (APACE, a helper), started and waited for until ready
        AppStop,      // asked to close, then ended; only one this run started
        ApaceProcess, // an existing APACE process: opened, started, followed in the log until done, error or time-out
    };

    const char* StepKindName(StepKind kind);
    std::optional<StepKind> StepKindFrom(const std::string& name);

    struct Step
    {
        StepKind kind = StepKind::Note;
        std::string title;                       // shown in the report; made from the step when empty
        std::vector<std::string> arguments;      // run: argv; script: extra arguments
        std::string text;                        // apace: the line; note: the text; set: the value; script/file: the path
        std::string name;                        // set: the variable; log_mark/expect_log: the mark's name
        std::string workingFolder;
        std::string expect;                      // a regular expression the output, reply or file must match
        std::string reject;                      // a regular expression that must not match
        std::optional<int> exitCode = 0;         // run/script; nullopt: any
        std::string saveOutputAs;                // a variable that gets the output (trimmed, at most 4,000 characters)
        double seconds = 0.0;                    // wait: how long; wait_for/apace_wait: the time limit
        double timeoutSeconds = 300.0;           // run/script: stopped after this
        double maxSeconds = 0.0;                 // a time budget: slower fails the step (0: none)
        double pollSeconds = 0.5;
        bool continueOnFailure = false;          // a soft check: recorded, the test goes on
        bool newerThanRun = false;               // expect_file
    };

    struct TestCase
    {
        std::string name;
        std::vector<std::string> tags;
        std::vector<Step> steps;
        std::vector<Step> onFailure;             // collects evidence; the suite's default when empty
        int retries = 0;
        double timeoutSeconds = 1800.0;
        std::map<std::string, std::string> variables;   // from the matrix row
    };

    struct TestSuite
    {
        std::string name;
        std::string session;                     // the group it is shown and run under ("Nightly", "Before release")
        std::string description;
        std::vector<std::string> tags;
        std::vector<std::string> environments = { "simulation" };   // where its APACE steps may run: simulation, testbench
        std::map<std::string, std::string> variables;
        std::vector<Step> setup;
        std::vector<TestCase> tests;             // matrix rows already expanded
        std::vector<Step> teardown;              // always runs
        std::vector<Step> onFailure;             // default evidence for every test
        bool usesApace = false;
        std::string sourceText;                  // the file as read: what an approval pins
        std::string path;
    };

    // Reads and checks a suite. Problems are listed; a suite with problems is not run.
    std::optional<TestSuite> ParseSuite(const std::string& text, const std::string& path, std::vector<std::string>& problems);
    std::optional<TestSuite> LoadSuite(const std::string& path, std::vector<std::string>& problems);

    // ${name} replaced from variables; unknown names stay as written so the report shows them.
    std::string Substitute(const std::string& text, const std::map<std::string, std::string>& variables);

    // A draft suite with one test per existing APACE process (rs-testsuite/1 text). It starts APACE first when the
    // bench has a program called "apace". A draft runs only after a person approves it.
    std::string DraftProcessSuite(const std::vector<ApaceProcess>& processes, bool startApace, double timeoutSeconds = 600.0);
}
