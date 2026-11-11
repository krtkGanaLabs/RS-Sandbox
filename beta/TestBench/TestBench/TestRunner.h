#pragma once

// TestBench: approvals, the run, and what a run leaves behind (rs-testrun/1 JSON, Markdown, JUnit XML, history).

#include "ApaceLink.h"
#include "AppControl.h"
#include "TestSuite.h"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    // ---- approvals: a suite runs only as a person approved it -----------------------------------------

    enum class Trust { Draft, Approved, Changed };
    const char* TrustName(Trust trust);

    class Approvals
    {
    public:
        explicit Approvals(std::filesystem::path file);   // <data>/TestBench/approvals.json; read at once

        // Approved: the suite's text and every script it runs hash as they did when a person approved them.
        Trust TrustOf(const TestSuite& suite, const std::filesystem::path& repositoryRoot) const;
        // Records the suite and its scripts as they are now. The caller made sure a person decided.
        bool Approve(const TestSuite& suite, const std::filesystem::path& repositoryRoot, const std::string& person, std::string& problem);

        // A script step's file, inside the repository, or empty with why.
        static std::filesystem::path ScriptPath(const std::string& relative, const std::filesystem::path& repositoryRoot, std::string& why);

    private:
        std::map<std::string, std::string> ScriptHashes(const TestSuite& suite, const std::filesystem::path& repositoryRoot) const;
        std::filesystem::path m_file;
        nlohmann::json m_records = nlohmann::json::object();
    };

    // ---- the run ---------------------------------------------------------------------------------------

    struct StepRecord
    {
        std::string kind;
        std::string title;
        std::string status;      // passed, failed, soft-failed, skipped
        std::string detail;      // why it failed, what it measured
        std::string output;      // the last part of what it printed or answered
        std::string artifact;    // a file it made (screenshot), relative to the run folder
        long long durationMs = 0;
    };

    struct TestRecord
    {
        std::string name;
        std::vector<std::string> tags;
        std::string status;      // passed, failed, skipped
        std::string failure;
        int attempts = 0;
        long long durationMs = 0;
        std::vector<StepRecord> steps;      // of the last attempt
        std::vector<StepRecord> evidence;   // onFailure steps
    };

    struct RunRecord
    {
        std::string suite;
        std::string session;
        std::string suitePath;
        std::string environment;   // where APACE steps ran; empty when the suite has none
        std::string trigger;       // cli, scheduled, app, agent
        std::string host;
        std::string commit;
        std::string startedUtc;
        long long durationMs = 0;
        std::string status;        // passed, failed, aborted, refused
        std::string reason;        // refused or aborted: why
        std::vector<StepRecord> setup;
        std::vector<TestRecord> tests;
        std::vector<StepRecord> teardown;
        std::vector<std::string> stopAnswers;   // test bench: what the stop lines answered
        std::filesystem::path folder;           // artifacts: run.json, report.md, junit.xml, screenshots
        int Count(const std::string& status) const;
    };

    struct RunOptions
    {
        std::filesystem::path repositoryRoot;
        std::filesystem::path runsFolder;                  // a folder per run is made inside
        std::map<std::string, std::string> variables;      // a person's overrides at the terminal (declared variables only)
        std::vector<std::string> tags;                     // run only tests with one of these
        std::string trigger = "cli";
    };

    // Runs setup, every test (with retries), and teardown; teardown always runs. link may be null when the suite has
    // no APACE steps. Writes run.json, report.md and junit.xml into the run's folder.
    RunRecord RunSuite(const TestSuite& suite, const Approvals& approvals, ApaceLink* link, const RunOptions& options);

    // One step on its own, through the same code RunSuite runs it with (RunStep): used by flow nodes (APACE/AppStart,
    // AppStop, Process, HookLine). `approved` has the meaning it has in an approved suite: a line written as is may
    // ask a person at the machine. The variables are the step's ${name}s and take what the step saves.
    struct SingleStep
    {
        ApaceLink* link = nullptr;                  // null: steps that need APACE fail with "no APACE link"
        AppControl* apps = nullptr;                 // from the same link; what it started, it stops
        bool approved = false;
        std::filesystem::path repositoryRoot;
        std::filesystem::path runFolder;            // artifacts (logs, traces, screenshots) go here; made if missing
        std::map<std::string, std::string> variables;
        bool aborted = false;                       // out: the machine is not simulated any more
        std::string abortReason;
    };
    StepRecord RunSingleStep(const Step& step, SingleStep& context);

    // ---- reports and statistics ---------------------------------------------------------------------------

    nlohmann::json RunToJson(const RunRecord& run);    // rs-testrun/1: what the panel and agents read
    std::string RunToMarkdown(const RunRecord& run);
    std::string RunToJUnit(const RunRecord& run);       // for Azure DevOps and other pipelines
    // One short line per failed test or refused/aborted run: "suite / test — reason" (first line, at most 120 characters).
    std::vector<std::string> FailureLines(const std::vector<RunRecord>& runs);
    // A pipeline summary over all runs of one call: totals, then the failure lines.
    std::string RunsToSummary(const std::vector<RunRecord>& runs);

    void AppendHistory(const std::filesystem::path& historyFile, const RunRecord& run);

    struct TestStatistics
    {
        std::string suite;
        std::string test;
        int runs = 0;
        int passed = 0;
        double passRate = 0.0;
        bool flaky = false;          // passed and failed in the window, or passed only after a retry
        bool newFailure = false;     // failed in the latest run after passing in the one before
        std::string lastStatus;
        long long meanMs = 0;
        long long p95Ms = 0;
    };

    // The last `window` runs of each suite (or of one suite), test by test.
    std::vector<TestStatistics> Statistics(const std::filesystem::path& historyFile, const std::string& suiteFilter, int window = 20);
    std::string StatisticsToMarkdown(const std::vector<TestStatistics>& statistics);
}
