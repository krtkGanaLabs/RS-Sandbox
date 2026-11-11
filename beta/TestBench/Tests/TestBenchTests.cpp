// TestBench: suites, approvals, runs, the APACE link behind RS Guard, reports and statistics.
// The run tests start POSIX programs (sh, echo, sleep); the Windows build runs the others.

#include "TestBench/ApaceLog.h"
#include "TestBench/Evidence.h"
#include "TestBench/ProcessCatalog.h"
#include "TestBench/Support.h"
#include "TestBench/TestRunner.h"

#include <gtest/gtest.h>

#include <cmath>
#include <fstream>
#include <sstream>

using namespace redsquirrel::testbench;
namespace fs = std::filesystem;

namespace
{
    fs::path Fresh(const char* name)
    {
        const fs::path folder = fs::temp_directory_path() / name;
        fs::remove_all(folder);
        fs::create_directories(folder);
        return folder;
    }

    // Writes, loads and approves a suite, as a person would.
    TestSuite Approved(const fs::path& folder, const std::string& text, Approvals& approvals)
    {
        const fs::path file = folder / "suite.json";
        std::ofstream(file, std::ios::binary) << text;
        std::vector<std::string> problems;
        auto suite = LoadSuite(file.string(), problems);
        EXPECT_TRUE(suite.has_value()) << (problems.empty() ? "" : problems.front());
        std::string problem;
        EXPECT_TRUE(approvals.Approve(*suite, folder, "tester", problem)) << problem;
        return *suite;
    }

    RunOptions OptionsFor(const fs::path& folder)
    {
        RunOptions options;
        options.repositoryRoot = folder;
        options.runsFolder = folder / "runs";
        return options;
    }

    // A pretend APACE: answers by line, counts what was sent.
    struct FakeApace
    {
        std::map<std::string, std::string> replies;
        std::vector<std::string> sent;
        std::function<std::string(const std::string&, std::string&)> Transport()
        {
            return [this](const std::string& line, std::string&) {
                sent.push_back(line);
                const auto found = replies.find(line);
                return (found == replies.end() ? std::string("ok") : found->second);
            };
        }
    };

    BenchSettings SimulationBench()
    {
        BenchSettings bench;
        bench.environment = "simulation";
        bench.simulationProbeLine = "get \"Settings/Global simulation\"";
        bench.simulationProbeExpect = "true";
        return bench;
    }
}

// ---- suites --------------------------------------------------------------------------------------------

TEST(TestSuite, ReadsStepsMatrixAndVariables)
{
    std::vector<std::string> problems;
    const auto suite = ParseSuite(R"({ "format": "rs-testsuite/1", "name": "axes", "session": "Nightly", "environments": ["simulation", "testbench"],
        "variables": { "speed": "0.2" },
        "tests": [ { "name": "move", "matrix": [ { "axis": "X" }, { "axis": "Z" } ],
                     "steps": [ { "do": "apace_expect", "line": "axes.move ${axis} 10 ${speed}", "expect": "^ok" } ] } ] })",
                                  "axes.json", problems);
    ASSERT_TRUE(suite.has_value()) << problems.front();
    ASSERT_EQ(suite->tests.size(), 2u);
    EXPECT_EQ(suite->tests[1].name, "move [axis=Z]");
    EXPECT_EQ(suite->tests[1].variables.at("axis"), "Z");
    EXPECT_TRUE(suite->usesApace);
    EXPECT_EQ(Substitute("axes.move ${axis} 10 ${speed} ${unknown}", { { "axis", "Z" }, { "speed", "0.2" } }), "axes.move Z 10 0.2 ${unknown}");
}

TEST(TestSuite, NamesEveryProblem)
{
    std::vector<std::string> problems;
    // The raw string stays outside the macro: MSVC misreads a raw string inside a macro argument that spans lines.
    const std::string badSuite = R"({ "format": "rs-testsuite/1", "name": "bad", "environments": ["production"],
        "tests": [ { "name": "a", "steps": [ { "do": "fly" }, { "do": "run" }, { "do": "apace", "line": "click A\nquit" },
                                            { "do": "run", "args": ["x"], "expect": "(" }, { "do": "script", "path": "a.sh" } ] },
                   { "name": "a", "steps": [ { "do": "note", "text": "twice" } ] } ] })";
    EXPECT_FALSE(ParseSuite(badSuite, "bad.json", problems));
    const std::string all = [&problems] { std::string text; for (const auto& problem : problems) text += problem + "\n"; return text; }();
    for (const char* expected : { "production", "unknown step \"fly\"", "run needs \"args\"", "line break", "regular expression",
                                  ".ps1", "two tests are called" })
        EXPECT_NE(all.find(expected), std::string::npos) << expected << "\n" << all;
}

// ---- approvals ------------------------------------------------------------------------------------------

TEST(Approvals, ASuiteRunsOnlyAsAPersonApprovedIt)
{
    EXPECT_EQ(Sha256Hex("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const fs::path folder = Fresh("testbench_approvals");
    std::ofstream(folder / "setup.ps1") << "Write-Output ok";
    const std::string text = R"({ "format": "rs-testsuite/1", "name": "s", "tests": [ { "name": "t", "steps": [ { "do": "script", "path": "setup.ps1" } ] } ] })";
    std::ofstream(folder / "suite.json") << text;
    std::vector<std::string> problems;
    auto suite = LoadSuite((folder / "suite.json").string(), problems);
    ASSERT_TRUE(suite);

    Approvals approvals(folder / "approvals.json");
    EXPECT_EQ(approvals.TrustOf(*suite, folder), Trust::Draft);
    std::string problem;
    ASSERT_TRUE(approvals.Approve(*suite, folder, "karthik", problem));
    EXPECT_EQ(Approvals(folder / "approvals.json").TrustOf(*suite, folder), Trust::Approved) << "kept in the file";

    std::ofstream(folder / "setup.ps1") << "Remove-Item -Recurse C:\\";
    EXPECT_EQ(approvals.TrustOf(*suite, folder), Trust::Changed) << "a changed script needs a new approval";

    std::string why;
    EXPECT_TRUE(Approvals::ScriptPath("../outside.ps1", folder, why).empty());
    EXPECT_NE(why.find("inside the repository"), std::string::npos);
}

// ---- runs ---------------------------------------------------------------------------------------------------

TEST(TestRun, RefusesDraftsAndUndeclaredVariables)
{
    const fs::path folder = Fresh("testbench_refuse");
    std::ofstream(folder / "suite.json") << R"({ "format": "rs-testsuite/1", "name": "s", "tests": [ { "name": "t", "steps": [ { "do": "note", "text": "x" } ] } ] })";
    std::vector<std::string> problems;
    const auto suite = LoadSuite((folder / "suite.json").string(), problems);
    Approvals approvals(folder / "approvals.json");
    EXPECT_EQ(RunSuite(*suite, approvals, nullptr, OptionsFor(folder)).status, "refused");

    std::string problem;
    approvals.Approve(*suite, folder, "tester", problem);
    RunOptions options = OptionsFor(folder);
    options.variables["program"] = "evil.exe";
    const RunRecord run = RunSuite(*suite, approvals, nullptr, options);
    EXPECT_EQ(run.status, "refused");
    EXPECT_NE(run.reason.find("not a variable of this suite"), std::string::npos);
}

#ifndef _WIN32
TEST(TestRun, ProgramsOutputsRetriesBudgetsAndTeardown)
{
    const fs::path folder = Fresh("testbench_run");
    std::ofstream(folder / "app.log") << "start\n";
    Approvals approvals(folder / "approvals.json");
    const TestSuite suite = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "Windows check", "session": "Build",
        "variables": { "greeting": "hello" },
        "setup": [ { "do": "run", "args": ["echo", "${greeting} bench"], "expect": "hello bench", "saveAs": "said" } ],
        "tests": [
          { "name": "passes", "tags": ["quick"], "steps": [
              { "do": "run", "args": ["sh", "-c", "echo built > out.txt"] },
              { "do": "expect_file", "path": "out.txt", "expect": "built", "newerThanRun": true },
              { "do": "note", "text": "said: ${said}" } ] },
          { "name": "flaky", "retries": 2, "steps": [
              { "do": "run", "args": ["sh", "-c", "n=$(cat count 2>/dev/null || echo 0); n=$((n+1)); echo $n > count; [ $n -ge 2 ]"] } ] },
          { "name": "fails softly then hard", "steps": [
              { "do": "run", "args": ["sh", "-c", "exit 3"], "soft": true },
              { "do": "run", "args": ["sleep", "2"], "maxSeconds": 0.5 },
              { "do": "note", "text": "never reached" } ] },
          { "name": "log", "steps": [
              { "do": "log_mark", "path": "app.log" },
              { "do": "run", "args": ["sh", "-c", "echo 'ERROR axis lost' >> app.log"] },
              { "do": "expect_log", "path": "app.log", "reject": "ERROR" } ] },
          { "name": "times out", "steps": [ { "do": "run", "args": ["sleep", "5"], "timeout": 0.5 } ] } ],
        "teardown": [ { "do": "run", "args": ["sh", "-c", "echo cleaned > teardown.txt"] } ] })", approvals);

    const RunRecord run = RunSuite(suite, approvals, nullptr, OptionsFor(folder));
    ASSERT_EQ(run.tests.size(), 5u);
    EXPECT_EQ(run.status, "failed");
    EXPECT_EQ(run.tests[0].status, "passed");
    EXPECT_EQ(run.tests[0].steps[2].detail, "said: hello bench") << "an output kept for later steps";
    EXPECT_EQ(run.tests[1].status, "passed");
    EXPECT_EQ(run.tests[1].attempts, 2) << "passed on its retry";
    EXPECT_EQ(run.tests[2].status, "failed");
    EXPECT_EQ(run.tests[2].steps[0].status, "soft-failed");
    EXPECT_NE(run.tests[2].failure.find("over its budget"), std::string::npos);
    EXPECT_EQ(run.tests[2].steps[2].status, "skipped");
    EXPECT_NE(run.tests[3].failure.find("must not appear"), std::string::npos) << "the error written after the mark";
    EXPECT_NE(run.tests[4].failure.find("stopped after"), std::string::npos);
    EXPECT_TRUE(fs::exists(folder / "teardown.txt")) << "teardown always runs";
    for (const char* file : { "run.json", "report.md", "junit.xml" })
        EXPECT_TRUE(fs::exists(run.folder / file)) << file;

    RunOptions quick = OptionsFor(folder);
    quick.tags = { "quick" };
    const RunRecord tagged = RunSuite(suite, approvals, nullptr, quick);
    EXPECT_EQ(tagged.status, "passed");
    EXPECT_EQ(tagged.Count("skipped"), 4);
}

TEST(TestRun, AnAppStepPassesOrFailsOnTheClickReport)
{
    // A stand-in for RedSquirrelApp --script <file> --shots <folder>: writes the report the real runner writes.
    const fs::path folder = Fresh("testbench_app");
    std::ofstream(folder / "fakeapp.sh") << "#!/bin/sh\nmkdir -p \"$4\"\ncase \"$2\" in\n"
        "*broken*) echo '{\"passed\":3,\"failed\":1,\"steps\":[{\"line\":7,\"step\":\"click \\\"Export\\\"\",\"passed\":false,\"detail\":\"no Export on the screen\"}]}' > \"$4/report.json\" ;;\n"
        "*silent*) ;;\n"
        "*) echo '{\"passed\":5,\"failed\":0,\"steps\":[]}' > \"$4/report.json\" ;;\nesac\necho > \"$4/report.md\"\nexit 0\n";
    fs::permissions(folder / "fakeapp.sh", fs::perms::owner_all);
    for (const char* script : { "smoke.rsui", "broken.rsui", "silent.rsui" })
        std::ofstream(folder / script) << "click \"Atlas\"\n";
    Approvals approvals(folder / "approvals.json");
    const TestSuite suite = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "App", "session": "Build",
        "tests": [
          { "name": "smoke", "steps": [ { "do": "app", "path": "smoke.rsui", "args": ["${repo}/fakeapp.sh"] } ] },
          { "name": "broken", "steps": [ { "do": "app", "path": "broken.rsui", "args": ["${repo}/fakeapp.sh"] } ] },
          { "name": "silent", "steps": [ { "do": "app", "path": "silent.rsui", "args": ["${repo}/fakeapp.sh"] } ] } ] })", approvals);

    const RunRecord run = RunSuite(suite, approvals, nullptr, OptionsFor(folder));
    ASSERT_EQ(run.tests.size(), 3u);
    EXPECT_EQ(run.tests[0].status, "passed");
    EXPECT_EQ(run.tests[0].steps[0].detail, "5 steps passed");
    EXPECT_NE(run.tests[0].steps[0].artifact.find("report.md"), std::string::npos);
    EXPECT_EQ(run.tests[1].status, "failed");
    EXPECT_NE(run.tests[1].failure.find("line 7"), std::string::npos) << run.tests[1].failure;
    EXPECT_NE(run.tests[2].failure.find("no report"), std::string::npos) << run.tests[2].failure;

    std::vector<std::string> problems;
    std::ofstream(folder / "bad.json") << R"({ "format": "rs-testsuite/1", "name": "Bad", "tests": [ { "name": "t", "steps": [ { "do": "app", "path": "x.ps1" } ] } ] })";
    EXPECT_FALSE(LoadSuite((folder / "bad.json").string(), problems).has_value());
}
#endif

// ---- APACE behind RS Guard ------------------------------------------------------------------------------------

TEST(ApaceLink, SimulationMustBeConfirmedBeforeAnythingMovesOrClicks)
{
    FakeApace apace;
    apace.replies["get \"Settings/Global simulation\""] = "false";
    ApaceLink link(SimulationBench(), apace.Transport());

    EXPECT_FALSE(link.Send("list Resource Manager", false, {}).failed) << "reading needs nothing";
    const ApaceOutcome click = link.Send("click Power", true, {});
    EXPECT_TRUE(click.failed);
    EXPECT_NE(click.why.find("not simulated"), std::string::npos);
    EXPECT_TRUE(link.Send("axes.cmd Z StartAbs 10", true, {}).failed);

    apace.replies["get \"Settings/Global simulation\""] = "true";
    EXPECT_FALSE(link.Send("click Power", false, {}).failed) << "GUI input runs in simulation";
    EXPECT_FALSE(link.Send("axes.cmd Z StartAbs 10", false, {}).failed);
    EXPECT_TRUE(link.Send("log.level None", true, {}).failed) << "refused lines never run";
    EXPECT_TRUE(link.Send("format.disk", true, {}).failed);
    EXPECT_EQ(std::count(apace.sent.begin(), apace.sent.end(), "format.disk"), 0);
}

TEST(ApaceLink, LinesThatAskAPersonRunOnlyFromAnApprovedSuiteAndAreCheckedAfter)
{
    FakeApace apace;
    apace.replies["get \"Settings/Global simulation\""] = "true";
    ApaceLink link(SimulationBench(), apace.Transport());

    EXPECT_TRUE(link.Send("config.reload", false, {}).failed) << "not written as is in an approved suite";
    EXPECT_FALSE(link.Send("config.reload", true, {}).failed);

    // The reload swapped to hardware: the next probe says so and the run must stop.
    apace.replies["config.reload"] = "ok";
    int probes = 0;
    ApaceLink swapping(SimulationBench(), [&probes](const std::string& line, std::string&) {
        if (line.rfind("get", 0) == 0)
            return std::string(++probes == 1 ? "true" : "false");
        return std::string("ok");
    });
    const ApaceOutcome reload = swapping.Send("config.reload", true, {});
    EXPECT_TRUE(reload.simulationLost);
}

TEST(ApaceLink, TheTestBenchMovesOnlyWhenItIsTheDeclaredMachine)
{
    BenchSettings bench;
    bench.environment = "testbench";
    bench.machineProbeLine = "sysinfo";
    bench.machineProbeExpect = "BENCH-07";
    bench.stopLines = { "axes.cmd Z Stop" };
    FakeApace apace;
    apace.replies["sysinfo"] = "host=OPERATOR-PC";
    ApaceLink link(bench, apace.Transport());

    const ApaceOutcome wrongMachine = link.Send("axes.cmd Z StartAbs 10", true, {});
    EXPECT_TRUE(wrongMachine.failed);
    EXPECT_NE(wrongMachine.why.find("not the declared test bench"), std::string::npos);

    apace.replies["sysinfo"] = "host=BENCH-07 rtc=connected";
    EXPECT_FALSE(link.Send("axes.cmd Z StartAbs 10", false, {}).failed) << "a real machine its owner set up for tests";
    EXPECT_TRUE(link.MovedSinceStop());
    EXPECT_EQ(link.StopAll().size(), 1u);
    EXPECT_EQ(apace.sent.back(), "axes.cmd Z Stop");
    EXPECT_TRUE(link.Send("axes.cmd Z BrakeRel", false, {}).failed) << "a brake still needs a person's approval";
}

TEST(ApaceLink, BenchSettingsCannotBeLoosened)
{
    const fs::path folder = Fresh("testbench_bench");
    std::ofstream(folder / "bench.json") << R"({ "environment": "testbench", "apaceHost": "10.0.0.5",
        "machineProbeLine": "click Power", "machineProbeExpect": ".*", "stopLines": ["axes.cmd Z Stop", "axes.cmd Z StartAbs 0"] })";
    std::string problem;
    const BenchSettings bench = LoadBenchSettings(folder / "bench.json", problem);
    EXPECT_EQ(bench.apaceHost, "127.0.0.1") << "the port has no sign-in: this PC only";
    EXPECT_TRUE(bench.machineProbeLine.empty()) << "a probe that clicks is dropped";
    EXPECT_EQ(bench.stopLines, std::vector<std::string>{ "axes.cmd Z Stop" }) << "only stops are stop lines";
    EXPECT_FALSE(problem.empty());
}

TEST(TestRun, AnApaceSuiteRunsOnlyWhereItSaysAndStopsTheBenchWhenAMovingTestFails)
{
    const fs::path folder = Fresh("testbench_apace");
    Approvals approvals(folder / "approvals.json");
    const TestSuite simulationOnly = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "sim", "tests": [
        { "name": "t", "steps": [ { "do": "apace", "line": "ping" } ] } ] })", approvals);
    BenchSettings bench;
    bench.environment = "testbench";
    bench.machineProbeLine = "sysinfo";
    bench.machineProbeExpect = "BENCH-07";
    bench.stopLines = { "axes.cmd X Stop" };
    FakeApace apace;
    apace.replies["sysinfo"] = "BENCH-07";
    ApaceLink link(bench, apace.Transport());
    EXPECT_EQ(RunSuite(simulationOnly, approvals, &link, OptionsFor(folder)).status, "refused");

    const TestSuite onBench = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "bench", "environments": ["testbench"], "tests": [
        { "name": "move and check", "steps": [ { "do": "apace", "line": "axes.cmd X StartAbs 5" },
                                               { "do": "apace_expect", "line": "get \"Axis X/Position\"", "expect": "^5" } ] },
        { "name": "after", "steps": [ { "do": "apace", "line": "ping" } ] } ] })", approvals);
    apace.replies["get \"Axis X/Position\""] = "4.2";
    const RunRecord run = RunSuite(onBench, approvals, &link, OptionsFor(folder));
    EXPECT_EQ(run.environment, "testbench");
    EXPECT_EQ(run.tests[0].status, "failed");
    ASSERT_EQ(run.stopAnswers.size(), 1u) << "the moving test failed: the bench was stopped";
    EXPECT_NE(run.stopAnswers[0].find("axes.cmd X Stop"), std::string::npos);
    EXPECT_EQ(run.tests[1].status, "passed");
}

// ---- reports and statistics --------------------------------------------------------------------------------------

TEST(Reports, JUnitHistoryAndStatistics)
{
    const fs::path folder = Fresh("testbench_reports");
    const auto runWith = [](const std::vector<std::pair<std::string, int>>& tests) {
        RunRecord run;
        run.suite = "nightly";
        run.session = "Nightly";
        run.status = "passed";
        for (const auto& [status, attempts] : tests)
        {
            TestRecord test;
            test.name = "t" + std::to_string(run.tests.size());
            test.status = status;
            test.attempts = attempts;
            test.durationMs = 1000 * static_cast<long long>(run.tests.size() + 1);
            if (status == "failed")
            {
                test.failure = "expected <ok> & \"done\"";
                run.status = "failed";
            }
            run.tests.push_back(test);
        }
        return run;
    };
    const RunRecord first = runWith({ { "passed", 1 }, { "passed", 1 }, { "passed", 2 } });
    const RunRecord second = runWith({ { "passed", 1 }, { "failed", 1 }, { "passed", 1 } });
    AppendHistory(folder / "history.jsonl", first);
    AppendHistory(folder / "history.jsonl", second);

    const std::string junit = RunToJUnit(second);
    EXPECT_NE(junit.find("failures=\"1\""), std::string::npos);
    EXPECT_NE(junit.find("expected &lt;ok&gt; &amp; &quot;done&quot;"), std::string::npos) << junit;
    EXPECT_EQ(RunToJson(second)["format"], "rs-testrun/1");

    const std::vector<TestStatistics> statistics = Statistics(folder / "history.jsonl", "nightly");
    ASSERT_EQ(statistics.size(), 3u);
    EXPECT_FALSE(statistics[0].flaky);
    EXPECT_TRUE(statistics[1].newFailure) << "passed, then failed";
    EXPECT_TRUE(statistics[1].flaky);
    EXPECT_DOUBLE_EQ(statistics[1].passRate, 0.5);
    EXPECT_TRUE(statistics[2].flaky) << "passed only after a retry";
    EXPECT_NE(StatisticsToMarkdown(statistics).find("| nightly | t1 | 2 | 50% | failed | yes | yes |"), std::string::npos);
}

// ---- APACE processes, programs, logs and evidence -------------------------------------------------------------

TEST(ApaceLog, LinesAreReadByTimeStampWithTheirContinuations)
{
    EXPECT_EQ(NormalizeStamp("10.11.2026 01:30:05,25"), "2026-11-10 01:30:05.25");
    EXPECT_EQ(NormalizeStamp("2026-11-10T01:30:05.250"), "2026-11-10 01:30:05.250");

    const fs::path folder = Fresh("testbench_log");
    std::ofstream(folder / "apace.log") << "2026-11-10 01:29:59.900 INFO Pm before\n"
                                           "2026-11-10 01:30:05 WARN Pm same second\n"
                                           "2026-11-10 01:30:06.100 ERROR Motion failed\n"
                                           "   at Axis::Move\n"
                                           "10.11.2026 01:30:07,000 INFO Pm German order\n";
    BenchSettings::Log format;
    format.line = R"(^(\S+ \S+) (\w+) (\w+) (.*)$)";
    const std::vector<LogLine> lines = ReadLogSince(folder / "apace.log", "2026-11-10 01:30:05.250", format);
    ASSERT_EQ(lines.size(), 3u) << LogText(lines);
    EXPECT_EQ(lines[0].text, "same second") << "a stamp without milliseconds counts from its second";
    EXPECT_EQ(lines[1].level, "ERROR");
    EXPECT_EQ(lines[1].source, "Motion");
    EXPECT_NE(lines[1].raw.find("at Axis::Move"), std::string::npos) << "a continuation line stays with its line";
    EXPECT_NE(lines[2].raw.find("German order"), std::string::npos);
}

TEST(ProcessCatalog, TheStandInParserFindsNamesNodesAndDoubles)
{
    const fs::path folder = Fresh("testbench_catalog");
    fs::create_directories(folder / "sub");
    std::ofstream(folder / "Calibrate.xml") << R"(<Process Name="Calibrate Head" Description="Head to camera"><Node Id="1"/><Node Id="2"/></Process>)";
    std::ofstream(folder / "sub" / "Plain.xml") << "<Process><Node/></Process>";
    std::ofstream(folder / "sub" / "Again.xml") << R"(<Process Name="Calibrate Head"/>)";
    std::ofstream(folder / "notes.txt") << "not a process";
    std::vector<std::string> problems;
    const std::vector<ApaceProcess> catalog = LoadProcessCatalog(folder, problems);
    ASSERT_EQ(catalog.size(), 2u);
    const auto calibrate = std::find_if(catalog.begin(), catalog.end(), [](const ApaceProcess& process) { return process.name == "Calibrate Head"; });
    ASSERT_NE(calibrate, catalog.end());
    EXPECT_EQ(calibrate->nodes, 2u);
    EXPECT_EQ(calibrate->description, "Head to camera");
    EXPECT_TRUE(std::any_of(catalog.begin(), catalog.end(), [](const ApaceProcess& process) { return process.name == "Plain"; })) << "no Name: the file's stem";
    EXPECT_EQ(problems.size(), 1u) << "two files with one name: the second is left out";
    EXPECT_EQ(ParseProcessList("ok\nCalibrate Head\nPlain, Other\n<<END>>"), (std::vector<std::string>{ "Calibrate Head", "Plain", "Other" }));
}

TEST(Evidence, NumbersFromRepliesAndAChartPerLine)
{
    EXPECT_DOUBLE_EQ(FirstNumber("ok -12.5 mm"), -12.5);
    EXPECT_TRUE(std::isnan(FirstNumber("ok homed")));
    const std::string svg = TraceToSvg({ "get \"Axis X/Position\"", "get \"Axis Y/Position\"" },
                                       { { 0, { 0.0, 1.0 } }, { 100, { 5.0, std::nan("") } }, { 200, { 2.0, 3.0 } } });
    EXPECT_NE(svg.find("&quot;Axis X/Position&quot;"), std::string::npos);
    std::size_t bands = 0;
    for (std::size_t at = svg.find("<polyline"); at != std::string::npos; at = svg.find("<polyline", at + 1))
        ++bands;
    EXPECT_EQ(bands, 2u) << "two lines, two bands";
}

namespace
{
    // A bench that starts the fake hook (Tools/fake_apace.cpp) as its "apace" program, on a port of its own.
    fs::path WriteFakeBench(const fs::path& folder, int port, const std::string& simulation)
    {
        fs::create_directories(folder / "processes");
        for (const char* name : { "Calibrate", "Fail_Check", "Hang_Wait" })
            std::ofstream(folder / "processes" / (std::string(name) + ".xml")) << "<Process Name=\"" << name << "\"><Node/></Process>";
        std::ostringstream bench;
        bench << R"({ "environment": "simulation", "apacePort": )" << port << R"(, "replySeconds": 5,
            "simulationProbeLine": "get \"Settings/Global simulation\"", "simulationProbeExpect": "true",
            "programs": { "apace": { "path": ")" << fs::path(TESTBENCH_FAKE_APACE).generic_string() << R"(",
                "args": ["--port", ")" << port << R"(", "--log", ")" << (folder / "apace.log").generic_string() << R"(",
                         "--simulation", ")" << simulation << R"(", "--process-seconds", "0.6"],
                "ready": "hook", "readySeconds": 20, "stopSeconds": 3 } },
            "processes": { "folder": ")" << (folder / "processes").generic_string() << R"(", "pollSeconds": 0.2 },
            "log": { "file": ")" << (folder / "apace.log").generic_string() << R"(" },
            "evidence": { "dashcamFps": 2, "dashcamSeconds": 5, "traceLines": ["get \"Axis X/Position\""], "traceHz": 10 } })";
        std::ofstream(folder / "bench.json") << bench.str();
        return folder / "bench.json";
    }

    int FreePort(int offset)
    {
        return 20000 + static_cast<int>(std::chrono::steady_clock::now().time_since_epoch().count() % 20000) + offset;
    }
}

TEST(ApaceProcess, ExistingProcessesRunToTheirEndWithLogTraceAndCleanUp)
{
    const fs::path folder = Fresh("testbench_process");
    const int port = FreePort(0);
    std::string problem;
    const BenchSettings bench = LoadBenchSettings(WriteFakeBench(folder, port, "on"), problem);
    ASSERT_EQ(problem, "");
    ASSERT_EQ(bench.programs.count("apace"), 1u);
    ApaceLink link(bench);
    Approvals approvals(folder / "approvals.json");
    const TestSuite suite = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "processes", "setup": [ { "do": "app_start", "program": "apace" } ],
        "tests": [
          { "name": "calibrate", "steps": [ { "do": "apace_process", "process": "Calibrate", "timeout": 20 } ] },
          { "name": "fails", "steps": [ { "do": "apace_process", "process": "Fail_Check", "timeout": 20 } ] },
          { "name": "hangs", "steps": [ { "do": "apace_process", "process": "Hang_Wait", "timeout": 1.5 } ] },
          { "name": "not a process", "steps": [ { "do": "apace_process", "process": "Made_Up", "timeout": 5 } ] },
          { "name": "unknown program", "steps": [ { "do": "app_start", "program": "notepad" } ] } ] })", approvals);

    const RunRecord run = RunSuite(suite, approvals, &link, OptionsFor(folder));
    ASSERT_EQ(run.setup.size(), 1u);
    EXPECT_EQ(run.setup[0].status, "passed") << run.setup[0].detail;
    ASSERT_EQ(run.tests.size(), 5u);

    EXPECT_EQ(run.tests[0].status, "passed") << run.tests[0].failure;
    const StepRecord& calibrate = run.tests[0].steps[0];
    EXPECT_NE(calibrate.detail.find("Calibrate done"), std::string::npos) << calibrate.detail;
    EXPECT_NE(calibrate.artifact.find("-trace.svg"), std::string::npos) << "the axis trace is the step's artifact";
    EXPECT_TRUE(fs::exists(run.folder / calibrate.artifact));
    EXPECT_NE(calibrate.output.find("Process Calibrate finished"), std::string::npos) << calibrate.output;

    EXPECT_EQ(run.tests[1].status, "failed");
    EXPECT_NE(run.tests[1].failure.find("error: "), std::string::npos) << run.tests[1].failure;
    EXPECT_NE(run.tests[1].failure.find("node 3"), std::string::npos) << "the log line that says why";

    EXPECT_EQ(run.tests[2].status, "failed");
    EXPECT_NE(run.tests[2].failure.find("timed out"), std::string::npos) << run.tests[2].failure;
    EXPECT_NE(run.tests[2].steps[0].output.find("process.pause -> ok"), std::string::npos) << "a process that hangs is paused and reset";

    EXPECT_EQ(run.tests[3].status, "failed");
    EXPECT_NE(run.tests[3].failure.find("not an existing process"), std::string::npos) << run.tests[3].failure;
    EXPECT_EQ(run.tests[4].status, "failed");
    EXPECT_NE(run.tests[4].failure.find("no program \"notepad\""), std::string::npos) << "a suite never names an .exe";

    // Failed tests carry the dashcam's verdict (frames on Windows, why not elsewhere).
    ASSERT_FALSE(run.tests[1].evidence.empty());
    EXPECT_EQ(run.tests[1].evidence[0].kind, "dashcam");

    // What the run started, it closed: the hook does not answer any more.
    ASSERT_FALSE(run.teardown.empty());
    EXPECT_NE(run.teardown.back().detail.find("apace"), std::string::npos) << run.teardown.back().detail;
    EXPECT_TRUE(link.Send("ping", false, folder).failed);
}

TEST(ApaceProcess, NothingStartsWhenTheMachineIsNotSimulated)
{
    const fs::path folder = Fresh("testbench_process_real");
    std::string problem;
    const BenchSettings bench = LoadBenchSettings(WriteFakeBench(folder, FreePort(1), "off"), problem);
    ApaceLink link(bench);
    Approvals approvals(folder / "approvals.json");
    const TestSuite suite = Approved(folder, R"({ "format": "rs-testsuite/1", "name": "real", "setup": [ { "do": "app_start", "program": "apace" } ],
        "tests": [ { "name": "calibrate", "steps": [ { "do": "apace_process", "process": "Calibrate", "timeout": 5 } ] } ] })", approvals);
    const RunRecord run = RunSuite(suite, approvals, &link, OptionsFor(folder));
    ASSERT_EQ(run.tests.size(), 1u);
    EXPECT_EQ(run.tests[0].status, "failed");
    EXPECT_NE(run.tests[0].failure.find("not simulated"), std::string::npos) << run.tests[0].failure;
    std::ifstream log(folder / "apace.log");
    const std::string written((std::istreambuf_iterator<char>(log)), std::istreambuf_iterator<char>());
    EXPECT_EQ(written.find("started"), std::string::npos) << "APACE was never asked to open or start it";
}

TEST(ApaceProcess, SingleStepsRunThroughTheSameCodeAsASuiteAndCheckTheEnvironment)
{
    const fs::path folder = Fresh("testbench_single");
    std::string problem;
    const BenchSettings bench = LoadBenchSettings(WriteFakeBench(folder, FreePort(7), "on"), problem);
    ApaceLink link(bench);
    AppControl apps(link.Settings(), &link, folder / "run");
    SingleStep context;
    context.link = &link;
    context.apps = &apps;
    context.runFolder = folder / "run";
    context.repositoryRoot = folder;

    Step start;
    start.kind = StepKind::AppStart;
    start.name = "apace";
    EXPECT_EQ(RunSingleStep(start, context).status, "passed");

    std::string why;
    EXPECT_TRUE(link.CheckEnvironment(why)) << why;
    EXPECT_TRUE(link.EnvironmentConfirmed());

    Step process;
    process.kind = StepKind::ApaceProcess;
    process.text = "Calibrate";
    process.timeoutSeconds = 20.0;
    const StepRecord done = RunSingleStep(process, context);
    EXPECT_EQ(done.status, "passed") << done.detail;
    EXPECT_NE(done.output.find("Process Calibrate finished"), std::string::npos);
    process.text = "Made_Up";
    EXPECT_NE(RunSingleStep(process, context).detail.find("not an existing process"), std::string::npos);

    Step line;
    line.kind = StepKind::Apace;
    line.text = "process.start";
    context.approved = false;
    EXPECT_EQ(RunSingleStep(line, context).status, "passed") << "a line RS Guard lets through in simulation";
    Step stop;
    stop.kind = StepKind::AppStop;
    stop.name = "apace";
    EXPECT_EQ(RunSingleStep(stop, context).status, "passed");
    EXPECT_FALSE(link.CheckEnvironment(why)) << "the hook is gone";
}

TEST(RunSummary, CountsAllRunsAndNamesEachFailureOnOneLine)
{
    TestRecord passedTest;
    passedTest.name = "Home";
    passedTest.status = "passed";
    TestRecord failedTest;
    failedTest.name = "MoveAbs";
    failedTest.status = "failed";
    failedTest.failure = "timeout waiting Done\nsecond line";
    RunRecord motion;
    motion.suite = "motion";
    motion.status = "failed";
    motion.tests = { passedTest, failedTest };
    RunRecord gem;
    gem.suite = "gem";
    gem.status = "refused";
    gem.reason = "not approved";

    const std::string summary = RunsToSummary({ motion, gem });
    EXPECT_NE(summary.find("## 1/2 passed · 1 failed\n"), std::string::npos);
    EXPECT_NE(summary.find("- motion / MoveAbs — timeout waiting Done\n"), std::string::npos);
    EXPECT_EQ(summary.find("second line"), std::string::npos);
    EXPECT_NE(summary.find("- gem refused — not approved\n"), std::string::npos);
}

TEST(RunSummary, AllPassedHasNoFailureLines)
{
    TestRecord passedTest;
    passedTest.name = "Home";
    passedTest.status = "passed";
    RunRecord run;
    run.suite = "motion";
    run.status = "passed";
    run.tests = { passedTest };
    EXPECT_EQ(RunsToSummary({ run }), "## 1/1 passed\n\n");
    EXPECT_TRUE(FailureLines({ run }).empty());
}

TEST(RunSummary, CutsLongReasons)
{
    TestRecord failedTest;
    failedTest.name = "t";
    failedTest.status = "failed";
    failedTest.failure = std::string(300, 'x');
    RunRecord run;
    run.suite = "s";
    run.tests = { failedTest };
    const std::vector<std::string> lines = FailureLines({ run });
    ASSERT_EQ(lines.size(), 1u);
    EXPECT_EQ(lines[0], "s / t — " + std::string(117, 'x') + "...");
}
