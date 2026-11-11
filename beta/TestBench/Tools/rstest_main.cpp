// rstest: RedSquirrel's integration test bench at the command line.
//
//   rstest list                                   suites, their session, environments and whether a person approved them
//   rstest check <suite>                          problems, APACE lines with RS Guard's class, scripts, what is needed to run
//   rstest approve <suite>                        a person at this console approves the suite as it is now
//   rstest run <suite...> [--session S] [--tag T] [--var name=value] [--junit file] [--summary file] [--trigger scheduled]
//                                                 inside Azure DevOps (TF_BUILD set) failures are also printed as ##vso error lines
//   rstest history [suite] [--last N]
//   rstest stats [suite] [--last N]
//   rstest schedule <suite> --at HH:MM            prints the Windows Task Scheduler line to run it daily (you run it)
//   rstest processes                              APACE's existing processes (bench.json: processes.folder)
//   rstest draft-processes                        a draft suite, one test per existing process (a person approves it)
// Options for all: --repo <folder> (default: here), --data <folder> (default: the per-user data folder).
// Suites: <repo>/.redsquirrel/tests/*.json (team) and <data>/suites/*.json (yours). Bench: <data>/bench.json.
// Exit: 0 all passed, 1 a test failed, 2 refused, aborted or a bad call.

#include "RSGuard/RSGuard.h"
#include "TestBench/Support.h"
#include "TestBench/TestRunner.h"

#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>

#ifdef _WIN32
#include <io.h>
#define IsConsole() (_isatty(_fileno(stdin)) != 0)
#else
#include <unistd.h>
#define IsConsole() (isatty(0) != 0)
#endif

using namespace redsquirrel::testbench;
namespace fs = std::filesystem;

namespace
{
    struct Options
    {
        std::string command;
        std::vector<std::string> values;
        fs::path repository = fs::current_path();
        fs::path data;
        std::string session;
        std::vector<std::string> tags;
        std::map<std::string, std::string> variables;
        fs::path junit;
        fs::path summary;
        std::string trigger = "cli";
        std::string at;
        int last = 20;
        std::string error;
    };

    // An environment variable's value, empty when unset (MSVC warns on std::getenv, so _dupenv_s there).
    std::string EnvironmentValue(const char* name)
    {
#ifdef _WIN32
        char* value = nullptr;
        std::size_t length = 0;
        if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
            return {};
        const std::string found(value);
        std::free(value);
        return found;
#else
        const char* value = std::getenv(name);
        return (value != nullptr ? std::string(value) : std::string());
#endif
    }

    fs::path DefaultData()
    {
#ifdef _WIN32
        if (const std::string local = EnvironmentValue("LOCALAPPDATA"); !local.empty())
            return fs::path(local) / "RedSquirrel" / "TestBench";
#else
        if (const std::string home = EnvironmentValue("HOME"); !home.empty())
            return fs::path(home) / ".local" / "share" / "RedSquirrel" / "TestBench";
#endif
        return fs::current_path() / "TestBench";
    }

    Options Parse(int count, char** arguments)
    {
        Options options;
        for (int index = 1; index < count; ++index)
        {
            const std::string word = arguments[index];
            const auto next = [&]() -> std::string {
                if (index + 1 >= count)
                {
                    options.error = word + " needs a value";
                    return {};
                }
                return arguments[++index];
            };
            if (word == "--repo") options.repository = next();
            else if (word == "--data") options.data = next();
            else if (word == "--session") options.session = next();
            else if (word == "--tag") options.tags.push_back(next());
            else if (word == "--junit") options.junit = next();
            else if (word == "--summary") options.summary = next();
            else if (word == "--trigger") options.trigger = next();
            else if (word == "--at") options.at = next();
            else if (word == "--last") options.last = std::max(1, std::atoi(next().c_str()));
            else if (word == "--var")
            {
                const std::string pair = next();
                const std::size_t equals = pair.find('=');
                if (equals == std::string::npos)
                    options.error = "--var needs name=value";
                else
                    options.variables[pair.substr(0, equals)] = pair.substr(equals + 1);
            }
            else if (options.command.empty()) options.command = word;
            else options.values.push_back(word);
        }
        if (options.data.empty())
            options.data = DefaultData();
        return options;
    }

    std::vector<fs::path> SuiteFolders(const Options& options)
    {
        return { options.repository / ".redsquirrel" / "tests", options.data / "suites" };
    }

    // Every suite that loads; problems of the others go to stderr.
    std::vector<TestSuite> AllSuites(const Options& options)
    {
        std::vector<TestSuite> suites;
        for (const fs::path& folder : SuiteFolders(options))
        {
            std::error_code error;
            if (!fs::is_directory(folder, error))
                continue;
            for (const auto& entry : fs::directory_iterator(folder, error))
            {
                if (entry.path().extension() != ".json")
                    continue;
                std::vector<std::string> problems;
                if (auto suite = LoadSuite(entry.path().string(), problems))
                    suites.push_back(std::move(*suite));
                else
                    for (const std::string& problem : problems)
                        std::cerr << problem << "\n";
            }
        }
        return suites;
    }

    // A suite by name or by file.
    std::optional<TestSuite> FindSuite(const Options& options, const std::string& wanted)
    {
        std::error_code error;
        if (fs::is_regular_file(wanted, error))
        {
            std::vector<std::string> problems;
            auto suite = LoadSuite(wanted, problems);
            for (const std::string& problem : problems)
                std::cerr << problem << "\n";
            return suite;
        }
        for (TestSuite& suite : AllSuites(options))
            if (suite.name == wanted)
                return suite;
        std::cerr << "No suite \"" << wanted << "\" (rstest list shows them)\n";
        return std::nullopt;
    }

    void ForEachStep(const TestSuite& suite, const std::function<void(const Step&)>& visit)
    {
        for (const auto* steps : { &suite.setup, &suite.teardown, &suite.onFailure })
            for (const Step& step : *steps)
                visit(step);
        for (const TestCase& test : suite.tests)
        {
            for (const Step& step : test.steps)
                visit(step);
            for (const Step& step : test.onFailure)
                visit(step);
        }
    }

    void Describe(const TestSuite& suite, const Approvals& approvals, const Options& options)
    {
        std::cout << suite.name << " (" << suite.session << ") · " << suite.tests.size() << " tests · "
                  << TrustName(approvals.TrustOf(suite, options.repository)) << "\n  " << suite.path << "\n";
        if (!suite.description.empty())
            std::cout << "  " << suite.description << "\n";
        if (suite.usesApace)
        {
            std::cout << "  runs on: ";
            for (const std::string& environment : suite.environments)
                std::cout << environment << " ";
            std::cout << "\n  APACE lines (RS Guard's class):\n";
            std::string problem;
            const BenchSettings bench = LoadBenchSettings(options.data / "bench.json", problem);
            const auto show = [](const std::string& line) {
                const auto decision = redsquirrel::guard::Evaluate("testbench", line, {});
                std::cout << "    [" << redsquirrel::guard::ClassName(decision.verbClass) << "] " << line << "\n";
            };
            ForEachStep(suite, [&](const Step& step) {
                if (step.kind == StepKind::Apace || step.kind == StepKind::ApaceExpect || step.kind == StepKind::ApaceWait)
                    show(step.text);
                else if (step.kind == StepKind::ApaceProcess)
                {
                    // What the step will send, as the bench's settings spell it.
                    std::cout << "    process " << step.text << ":\n";
                    for (const std::string& line : { bench.processes.openLine, bench.processes.startLine })
                        show(Substitute(line, { { "process", step.text } }));
                }
                else if (step.kind == StepKind::AppStart || step.kind == StepKind::AppStop)
                {
                    const auto program = bench.programs.find(step.name);
                    std::cout << "    " << StepKindName(step.kind) << " " << step.name << ": "
                              << (program == bench.programs.end() ? std::string("not in bench.json") : program->second.path.string()) << "\n";
                }
            });
        }
        ForEachStep(suite, [](const Step& step) {
            if (step.kind == StepKind::Run)
                std::cout << "  runs: " << step.arguments.front() << "\n";
            else if (step.kind == StepKind::Script)
                std::cout << "  script: " << step.text << "\n";
        });
    }

    int Run(const Options& options)
    {
        std::vector<TestSuite> chosen;
        if (!options.session.empty())
            for (TestSuite& suite : AllSuites(options))
                if (suite.session == options.session)
                    chosen.push_back(std::move(suite));
        for (const std::string& wanted : options.values)
            if (auto suite = FindSuite(options, wanted))
                chosen.push_back(std::move(*suite));
        if (chosen.empty())
        {
            std::cerr << "Nothing to run: name a suite or --session\n";
            return 2;
        }

        const Approvals approvals(options.data / "approvals.json");
        std::string benchProblem;
        const BenchSettings bench = LoadBenchSettings(options.data / "bench.json", benchProblem);
        if (!benchProblem.empty())
            std::cerr << "bench.json: " << benchProblem << "\n";

        int exitCode = 0;
        std::vector<RunRecord> runs;
        for (const TestSuite& suite : chosen)
        {
            ApaceLink link(bench);
            RunOptions runOptions;
            runOptions.repositoryRoot = fs::absolute(options.repository);
            runOptions.runsFolder = options.data / "runs";
            runOptions.variables = options.variables;
            runOptions.tags = options.tags;
            runOptions.trigger = options.trigger;
            const RunRecord run = RunSuite(suite, approvals, suite.usesApace ? &link : nullptr, runOptions);
            AppendHistory(options.data / "history.jsonl", run);
            if (!options.junit.empty())
                std::ofstream(chosen.size() == 1 ? options.junit : options.junit.parent_path() / (run.suite + "-" + options.junit.filename().string()))
                    << RunToJUnit(run);
            std::cout << run.suite << ": " << run.status << " · " << run.Count("passed") << " passed, " << run.Count("failed") << " failed, "
                      << run.Count("skipped") << " skipped" << (run.reason.empty() ? "" : " · " + run.reason) << "\n  " << (run.folder / "report.md").string()
                      << "\n";
            exitCode = std::max(exitCode, run.status == "passed" ? 0 : run.status == "failed" ? 1 : 2);
            runs.push_back(run);
        }

        // Azure DevOps reads these lines from the output: each failure as an error, the summary on the run page.
        const bool insidePipeline = !EnvironmentValue("TF_BUILD").empty();
        if (insidePipeline)
            for (const std::string& line : FailureLines(runs))
                std::cout << "##vso[task.logissue type=error]" << line << "\n";
        if (!options.summary.empty())
        {
            std::ofstream(options.summary, std::ios::binary) << RunsToSummary(runs);
            if (insidePipeline)
                std::cout << "##vso[task.uploadsummary]" << fs::absolute(options.summary).string() << "\n";
        }
        return exitCode;
    }
}

int main(int count, char** arguments)
{
    const Options options = Parse(count, arguments);
    if (!options.error.empty())
    {
        std::cerr << options.error << "\n";
        return 2;
    }

    if (options.command == "list")
    {
        const Approvals approvals(options.data / "approvals.json");
        for (const TestSuite& suite : AllSuites(options))
            Describe(suite, approvals, options);
        return 0;
    }
    if (options.command == "check" && !options.values.empty())
    {
        const auto suite = FindSuite(options, options.values.front());
        if (!suite)
            return 2;
        Describe(*suite, Approvals(options.data / "approvals.json"), options);
        std::string problem;
        const BenchSettings bench = LoadBenchSettings(options.data / "bench.json", problem);
        std::cout << "  this bench: " << bench.environment << (problem.empty() ? "" : " (" + problem + ")") << "\n";
        return 0;
    }
    if (options.command == "approve" && !options.values.empty())
    {
        const auto suite = FindSuite(options, options.values.front());
        if (!suite)
            return 2;
        if (!IsConsole())
        {
            std::cerr << "Approving needs a person at this console; it cannot be done from a script or an agent.\n";
            return 2;
        }
        Approvals approvals(options.data / "approvals.json");
        Describe(*suite, approvals, options);
        std::cout << "\nApprove this suite as it is now (sha256 " << Sha256Hex(suite->sourceText).substr(0, 16)
                  << "...)? Every APACE line above that asks a person will then run without asking. Type yes: ";
        std::string answer;
        std::getline(std::cin, answer);
        if (answer != "yes")
        {
            std::cout << "Not approved.\n";
            return 1;
        }
        std::string person = EnvironmentValue("USERNAME");
        if (person.empty())
            person = EnvironmentValue("USER");
        std::string problem;
        if (!approvals.Approve(*suite, options.repository, person.empty() ? std::string("unknown") : person, problem))
        {
            std::cerr << problem << "\n";
            return 2;
        }
        std::cout << "Approved.\n";
        return 0;
    }
    if (options.command == "run")
        return Run(options);
    if (options.command == "history" || options.command == "stats")
    {
        const std::string suite = options.values.empty() ? std::string() : options.values.front();
        if (options.command == "stats")
        {
            std::cout << StatisticsToMarkdown(Statistics(options.data / "history.jsonl", suite, options.last));
            return 0;
        }
        std::ifstream stream(options.data / "history.jsonl");
        std::vector<std::string> lines;
        for (std::string line; std::getline(stream, line);)
        {
            const auto run = nlohmann::json::parse(line, nullptr, false);
            if (!run.is_discarded() && (suite.empty() || run.value("suite", "") == suite))
                lines.push_back(run.value("started", "") + "  " + run.value("suite", "") + "  " + run.value("status", "") + "  " +
                                run.value("environment", "") + "  " + run.value("commit", "") + "  " + run.value("trigger", ""));
        }
        for (std::size_t index = lines.size() > static_cast<std::size_t>(options.last) ? lines.size() - options.last : 0; index < lines.size(); ++index)
            std::cout << lines[index] << "\n";
        return 0;
    }
    if (options.command == "processes" || options.command == "draft-processes")
    {
        std::string problem;
        const BenchSettings bench = LoadBenchSettings(options.data / "bench.json", problem);
        std::vector<std::string> problems;
        const std::vector<ApaceProcess> catalog = LoadProcessCatalog(bench.processes.folder, problems);
        for (const std::string& line : problems)
            std::cerr << line << "\n";
        if (bench.processes.folder.empty())
        {
            std::cerr << "bench.json names no processes.folder\n";
            return 2;
        }
        if (options.command == "processes")
        {
            for (const ApaceProcess& process : catalog)
                std::cout << process.name << "  ·  " << process.nodes << " nodes" << (process.description.empty() ? "" : "  ·  " + process.description)
                          << "\n  " << process.file.string() << "\n";
            std::cout << catalog.size() << " processes in " << bench.processes.folder.string() << "\n";
            return 0;
        }
        fs::create_directories(options.data / "suites");
        fs::path file = options.data / "suites" / "apace-processes.json";
        if (fs::exists(file))
            file = options.data / "suites" / "apace-processes.new.json";   // a suite a person may have edited is kept
        std::ofstream(file, std::ios::binary) << DraftProcessSuite(catalog, bench.programs.contains("apace"));
        std::cout << "Drafted " << catalog.size() << " tests into " << file.string() << "\nA person approves it before it runs: rstest approve apace-processes\n";
        return 0;
    }
    if (options.command == "schedule" && !options.values.empty() && options.at.size() == 5)
    {
        const auto suite = FindSuite(options, options.values.front());
        if (!suite)
            return 2;
        const fs::path self = fs::absolute(arguments[0]);
        std::cout << "Run this once in a Command Prompt to run \"" << suite->name << "\" every day at " << options.at << ":\n\n"
                  << "schtasks /Create /TN \"RedSquirrel\\" << suite->name << "\" /SC DAILY /ST " << options.at << " /TR \"\\\"" << self.string()
                  << "\\\" run \\\"" << suite->name << "\\\" --trigger scheduled --repo \\\"" << fs::absolute(options.repository).string()
                  << "\\\"\"\n\nScreenshots need a signed-in desktop: choose \"Run only when user is logged on\" for those suites.\n";
        return 0;
    }

    std::cerr << "rstest list | check <suite> | approve <suite> | run <suite...> [--session S] [--tag T] [--var n=v] [--junit f] [--summary f]\n"
                 "       | history [suite] [--last N] | stats [suite] [--last N] | schedule <suite> --at HH:MM\n"
                 "       | processes | draft-processes   (APACE's existing processes, from bench.json's processes.folder)\n"
                 "       options: --repo <folder> --data <folder>\n";
    return 2;
}
