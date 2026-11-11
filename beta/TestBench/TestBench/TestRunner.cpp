#include "TestRunner.h"

#include "AppControl.h"
#include "ApaceLog.h"
#include "Evidence.h"
#include "ProcessCatalog.h"
#include "Support.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <memory>
#include <regex>
#include <set>
#include <sstream>
#include <thread>

namespace redsquirrel::testbench
{
    namespace
    {
        constexpr std::size_t kOutputTail = 4000;

        std::string Tail(const std::string& text, std::size_t most = kOutputTail)
        {
            return (text.size() <= most ? text : "…" + text.substr(text.size() - most));
        }

        std::string Trim(std::string text)
        {
            while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
                text.pop_back();
            return text;
        }

        bool Matches(const std::string& text, const std::string& pattern)
        {
            try
            {
                return std::regex_search(text, std::regex(pattern));
            }
            catch (const std::regex_error&)
            {
                return false;
            }
        }

        std::string ReadText(const std::filesystem::path& file, std::uintmax_t from = 0)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
                return {};
            stream.seekg(static_cast<std::streamoff>(from));
            std::ostringstream text;
            text << stream.rdbuf();
            return text.str();
        }

        std::filesystem::path Resolve(const std::string& path, const std::filesystem::path& base)
        {
            std::filesystem::path file(path);
            return (file.is_relative() ? base / file : file);
        }

        // Output expectations shared by run, script and APACE replies.
        bool CheckText(const Step& step, const std::string& text, std::string& why)
        {
            if (!step.expect.empty() && !Matches(text, step.expect))
            {
                why = "expected to find /" + step.expect + "/";
                return false;
            }
            if (!step.reject.empty() && Matches(text, step.reject))
            {
                why = "found /" + step.reject + "/, which must not appear";
                return false;
            }
            return true;
        }

        std::string HostName()
        {
            for (const char* name : { "COMPUTERNAME", "HOSTNAME" })
            {
#ifdef _WIN32
                char* value = nullptr;
                std::size_t length = 0;
                if (_dupenv_s(&value, &length, name) == 0 && value != nullptr)
                {
                    const std::string found(value);
                    std::free(value);
                    if (!found.empty())
                        return found;
                }
#else
                if (const char* value = std::getenv(name))
                    return value;
#endif
            }
            return "this PC";
        }

        std::string SafeFileName(std::string text)
        {
            for (char& letter : text)
                if (!std::isalnum(static_cast<unsigned char>(letter)) && letter != '-' && letter != '_')
                    letter = '_';
            return text.substr(0, 60);
        }

        // Everything one run carries from step to step.
        struct RunState
        {
            const TestSuite& suite;
            ApaceLink* link;
            const RunOptions& options;
            const bool approved;
            std::map<std::string, std::string> variables;
            std::map<std::string, std::pair<std::filesystem::path, std::uintmax_t>> marks;
            std::filesystem::file_time_type started;
            int screenshotCount = 0;
            bool aborted = false;
            std::string abortReason;
            RunRecord& record;
            AppControl* apps = nullptr;
        };

        std::string RegexEscape(const std::string& text)
        {
            std::string escaped;
            for (const char letter : text)
            {
                if (std::string("\\^$.|?*+()[]{}").find(letter) != std::string::npos)
                    escaped += '\\';
                escaped += letter;
            }
            return escaped;
        }

        // An existing APACE process, run as the bench's settings say; the log since its start tells how it ended.
        void RunApaceProcess(const std::string& name, const Step& step, RunState& run, StepRecord& record,
                             const std::function<void(const std::string&)>& fail)
        {
            ApaceLink& link = *run.link;
            const BenchSettings& settings = link.Settings();
            const BenchSettings::Processes& processes = settings.processes;
            const std::map<std::string, std::string> named = { { "process", name } };

            // Only a process that exists: in the catalog (its files), and in what APACE lists now.
            std::vector<std::string> problems;
            const std::vector<ApaceProcess> catalog = LoadProcessCatalog(processes.folder, problems);
            if (!processes.folder.empty() &&
                std::none_of(catalog.begin(), catalog.end(), [&name](const ApaceProcess& process) { return process.name == name; }))
            {
                fail("\"" + name + "\" is not an existing process (not among the " + std::to_string(catalog.size()) + " in " + processes.folder.string() + ")");
                return;
            }
            if (processes.folder.empty() && processes.listLine.empty())
            {
                fail("bench.json names neither a process folder nor a list line, so no process can be checked to exist");
                return;
            }
            if (!processes.listLine.empty())
            {
                const ApaceOutcome listed = link.Send(processes.listLine, false, run.record.folder);
                const std::vector<std::string> names = ParseProcessList(listed.reply);
                if (listed.failed || std::find(names.begin(), names.end(), name) == names.end())
                {
                    fail(listed.failed ? "APACE could not list its processes: " + listed.why : "APACE does not list \"" + name + "\"");
                    return;
                }
            }

            // The log by time stamp from here on.
            std::filesystem::path logFile = settings.log.file;
            if (logFile.empty() && !settings.log.fileLine.empty())
            {
                const ApaceOutcome asked = link.Send(settings.log.fileLine, false, run.record.folder);
                std::string answer = asked.failed ? std::string() : Trim(asked.reply);
                if (answer.rfind("ok", 0) == 0)
                    answer = Trim(answer.substr(2));
                logFile = answer;
            }
            const std::string since = LocalStamp();
            const std::string safeName = std::to_string(++run.screenshotCount) + "-" + SafeFileName(name);

            std::unique_ptr<AxisTrace> trace;
            if (!settings.evidence.traceLines.empty())
            {
                trace = std::make_unique<AxisTrace>(link, settings.evidence.traceLines, settings.evidence.traceHz, run.record.folder);
                trace->Start();
            }
            std::string steps;
            const auto send = [&](const std::string& line) {
                const ApaceOutcome outcome = link.Send(Substitute(line, named), false, run.record.folder);
                steps += Substitute(line, named) + " -> " + (outcome.failed ? outcome.why : Trim(outcome.reply).substr(0, 80)) + "\n";
                if (outcome.simulationLost)
                {
                    run.aborted     = true;
                    run.abortReason = outcome.why;
                }
                return outcome;
            };

            std::string outcome;
            if (send(processes.openLine).failed || send(processes.startLine).failed)
                outcome = "not started";
            else
            {
                std::regex done;
                std::regex error;
                try
                {
                    done  = std::regex(Substitute(processes.doneLog, { { "process", RegexEscape(name) } }), std::regex::icase);
                    error = std::regex(Substitute(processes.errorLog, { { "process", RegexEscape(name) } }), std::regex::icase);
                }
                catch (const std::regex_error&)
                {
                    outcome = "bench.json's doneLog or errorLog is not a valid regular expression";
                }
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(step.timeoutSeconds * 1000.0));
                while (outcome.empty() && !run.aborted)
                {
                    for (const LogLine& line : ReadLogSince(logFile, since, settings.log))
                    {
                        if (std::regex_search(line.raw, error))
                        {
                            outcome = "error: " + line.raw.substr(0, 200);
                            break;
                        }
                        if (std::regex_search(line.raw, done))
                        {
                            outcome = "done";
                            break;
                        }
                    }
                    if (outcome.empty() && std::chrono::steady_clock::now() >= deadline)
                        outcome = "timed out after " + std::to_string(static_cast<int>(step.timeoutSeconds)) + " s";
                    if (outcome.empty())
                        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(processes.pollSeconds * 1000.0)));
                }
            }
            if (outcome != "done" && outcome != "not started")
            {
                send(processes.pauseLine);   // a running process is left paused and reset, not running on
                send(processes.resetLine);
            }
            if (trace)
            {
                trace->Stop();
                if (trace->Write(run.record.folder / (safeName + "-trace.csv"), run.record.folder / (safeName + "-trace.svg")))
                    record.artifact = safeName + "-trace.svg";
            }
            const std::vector<LogLine> written = ReadLogSince(logFile, since, settings.log);
            if (!written.empty())
            {
                std::ofstream(run.record.folder / (safeName + ".log"), std::ios::binary) << LogText(written);
                if (record.artifact.empty())
                    record.artifact = safeName + ".log";
            }
            record.output = Tail(steps + LogText(written), 2000);
            if (outcome == "done")
                record.detail = name + " done; " + std::to_string(written.size()) + " log lines" +
                                (trace ? ", " + std::to_string(trace->Samples()) + " trace samples" : std::string());
            else if (outcome == "not started")
                fail(name + " was not started: " + steps);
            else
                fail(name + " " + outcome);
        }

        StepRecord RunStep(const Step& step, RunState& run, const std::map<std::string, std::string>& testVariables)
        {
            std::map<std::string, std::string> variables = run.variables;
            for (const auto& [name, value] : testVariables)
                variables[name] = value;
            const auto expand = [&variables](const std::string& text) { return Substitute(text, variables); };

            StepRecord record;
            record.kind   = StepKindName(step.kind);
            record.title  = step.title.empty() ? std::string(StepKindName(step.kind)) + " " + expand(step.text.empty() && !step.arguments.empty() ? step.arguments[0] : step.text)
                                                : expand(step.title);
            record.status = "passed";
            const auto started = std::chrono::steady_clock::now();
            const auto fail = [&record](const std::string& why) {
                record.status = "failed";
                record.detail = why;
            };
            const std::filesystem::path folder = step.workingFolder.empty() ? run.options.repositoryRoot
                                                                             : Resolve(expand(step.workingFolder), run.options.repositoryRoot);

            switch (step.kind)
            {
            case StepKind::Run:
            case StepKind::Script:
            {
                std::vector<std::string> arguments;
                if (step.kind == StepKind::Run)
                {
                    for (const std::string& argument : step.arguments)
                        arguments.push_back(expand(argument));
                }
                else
                {
                    std::string why;
                    const std::filesystem::path script = Approvals::ScriptPath(expand(step.text), run.options.repositoryRoot, why);
                    if (script.empty())
                    {
                        fail(why);
                        break;
                    }
                    arguments = { "powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script.string() };
                    for (const std::string& argument : step.arguments)
                        arguments.push_back(expand(argument));
                }
                const ProcessOutput output = RunProgram(arguments, folder, std::chrono::milliseconds(static_cast<long long>(step.timeoutSeconds * 1000.0)));
                record.output = Tail(output.output);
                std::string why;
                if (!output.started)
                    fail(output.output.empty() ? "could not start " + arguments[0] : output.output);
                else if (output.timedOut)
                    fail("stopped after " + std::to_string(static_cast<int>(step.timeoutSeconds)) + " s");
                else if (step.exitCode && output.exitCode != *step.exitCode)
                    fail("exit code " + std::to_string(output.exitCode) + ", expected " + std::to_string(*step.exitCode));
                else if (!CheckText(step, output.output, why))
                    fail(why);
                if (!step.saveOutputAs.empty())
                    run.variables[step.saveOutputAs] = Trim(Tail(output.output));
                break;
            }
            case StepKind::App:
            {
                // The app clicks through the script and writes report.json with its screenshots; the report decides,
                // so a dead button fails the step with the line that found it.
                std::string why;
                const std::filesystem::path script = Approvals::ScriptPath(expand(step.text), run.options.repositoryRoot, why);
                if (script.empty())
                {
                    fail(why);
                    break;
                }
                const std::string shotsName = "ui-" + std::to_string(++run.screenshotCount) + "-" + SafeFileName(script.stem().string());
                const std::filesystem::path shots = run.record.folder / shotsName;
                const std::string program = step.arguments.empty() ? std::string("RedSquirrelApp") : expand(step.arguments[0]);
                const ProcessOutput output = RunProgram({ program, "--script", script.string(), "--shots", shots.string() }, folder,
                    std::chrono::milliseconds(static_cast<long long>(step.timeoutSeconds * 1000.0)));
                record.output = Tail(output.output);
                if (!output.started)
                {
                    fail(output.output.empty() ? "could not start " + program : output.output);
                    break;
                }
                if (output.timedOut)
                {
                    fail("stopped after " + std::to_string(static_cast<int>(step.timeoutSeconds)) + " s");
                    break;
                }
                nlohmann::json report;
                try
                {
                    report = nlohmann::json::parse(ReadText(shots / "report.json"));
                }
                catch (const std::exception&)
                {
                    fail("the app wrote no report (exit code " + std::to_string(output.exitCode) + ")");
                    break;
                }
                record.artifact = shotsName + "/report.md";
                const int failed = report.value("failed", 0);
                const int passed = report.value("passed", 0);
                if (failed == 0)
                {
                    record.detail = std::to_string(passed) + " steps passed";
                    break;
                }
                std::string lines;
                int listed = 0;
                for (const nlohmann::json& outcome : report.value("steps", nlohmann::json::array()))
                    if (!outcome.value("passed", false) && listed++ < 3)
                        lines += "; line " + std::to_string(outcome.value("line", 0)) + ": " + outcome.value("step", std::string()) + " (" + outcome.value("detail", std::string()) + ")";
                fail(std::to_string(failed) + " of " + std::to_string(failed + passed) + " steps failed" + lines);
                break;
            }
            case StepKind::ExpectFile:
            {
                const std::filesystem::path file = Resolve(expand(step.text), run.options.repositoryRoot);
                std::error_code error;
                if (!std::filesystem::exists(file, error))
                {
                    fail("no file " + file.string());
                    break;
                }
                // File systems stamp with a coarse clock (and NTFS or a share coarser still): 2 s of slack.
                if (step.newerThanRun && std::filesystem::last_write_time(file, error) < run.started - std::chrono::seconds(2))
                {
                    fail(file.filename().string() + " was not written during this run");
                    break;
                }
                std::string why;
                if ((!step.expect.empty() || !step.reject.empty()) && !CheckText(step, ReadText(file), why))
                    fail(file.filename().string() + ": " + why);
                break;
            }
            case StepKind::Wait:
                std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(step.seconds * 1000.0)));
                break;
            case StepKind::WaitFor:
            {
                const std::filesystem::path file = Resolve(expand(step.text), run.options.repositoryRoot);
                const auto mark = run.marks.find(step.name);
                const std::uintmax_t from = mark != run.marks.end() && mark->second.first == file ? mark->second.second : 0;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(step.seconds * 1000.0));
                bool found = false;
                while (!found && std::chrono::steady_clock::now() < deadline)
                {
                    found = Matches(ReadText(file, from), step.expect);
                    if (!found)
                        std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(step.pollSeconds * 1000.0)));
                }
                if (!found)
                    fail("/" + step.expect + "/ did not appear in " + file.filename().string() + " within " +
                         std::to_string(static_cast<int>(step.seconds)) + " s");
                break;
            }
            case StepKind::LogMark:
            {
                const std::filesystem::path file = Resolve(expand(step.text), run.options.repositoryRoot);
                std::error_code error;
                const std::uintmax_t size = std::filesystem::exists(file, error) ? std::filesystem::file_size(file, error) : 0;
                run.marks[step.name] = { file, size };
                record.detail = "mark \"" + step.name + "\" at byte " + std::to_string(size);
                break;
            }
            case StepKind::ExpectLog:
            {
                const std::filesystem::path file = Resolve(expand(step.text), run.options.repositoryRoot);
                const auto mark = run.marks.find(step.name);
                const std::uintmax_t from = mark != run.marks.end() && mark->second.first == file ? mark->second.second : 0;
                const std::string written = ReadText(file, from);
                record.output = Tail(written, 1500);
                std::string why;
                if (!CheckText(step, written, why))
                    fail("since mark \"" + step.name + "\": " + why);
                break;
            }
            case StepKind::Screenshot:
            {
                const std::string name = std::to_string(++run.screenshotCount) + "-" + SafeFileName(record.title) + ".png";
                std::string why;
                if (CaptureDesktop(run.record.folder / name, why))
                    record.artifact = name;
                else
                {
                    record.status = "skipped";   // no desktop is not the product's failure
                    record.detail = why;
                }
                break;
            }
            case StepKind::Set:
                run.variables[step.name] = expand(step.text);
                record.detail = step.name + " = " + run.variables[step.name];
                break;
            case StepKind::Note:
                record.detail = expand(step.text);
                break;
            case StepKind::Apace:
            case StepKind::ApaceExpect:
            case StepKind::ApaceWait:
            {
                if (run.link == nullptr)
                {
                    fail("no APACE link");
                    break;
                }
                const std::string line = expand(step.text);
                const bool approvedLiteral = run.approved && step.text.find("${") == std::string::npos;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(step.seconds * 1000.0));
                while (true)
                {
                    const ApaceOutcome outcome = run.link->Send(line, approvedLiteral, run.record.folder);
                    record.output = Tail(outcome.reply, 1500);
                    if (outcome.simulationLost)
                    {
                        run.aborted     = true;
                        run.abortReason = outcome.why;
                    }
                    std::string why;
                    if (outcome.failed)
                        fail(outcome.why);
                    else if (!CheckText(step, outcome.reply, why))
                        fail(why);
                    else
                        record.status = "passed", record.detail = outcome.verbClass;
                    if (step.kind != StepKind::ApaceWait || record.status == "passed" || !outcome.sent || std::chrono::steady_clock::now() >= deadline)
                        break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(static_cast<long long>(step.pollSeconds * 1000.0)));
                }
                if (!step.saveOutputAs.empty())
                    run.variables[step.saveOutputAs] = Trim(record.output);
                break;
            }
            case StepKind::AppStart:
            case StepKind::AppStop:
            {
                if (run.apps == nullptr)
                {
                    fail("no APACE link, so no bench programs");
                    break;
                }
                std::string detail;
                const bool done = step.kind == StepKind::AppStart ? run.apps->Start(expand(step.name), detail) : run.apps->Stop(expand(step.name), detail);
                record.detail = detail;
                if (!done)
                    fail(detail);
                break;
            }
            case StepKind::ApaceProcess:
                if (run.link == nullptr)
                {
                    fail("no APACE link");
                    break;
                }
                RunApaceProcess(expand(step.text), step, run, record, fail);
                break;
            }

            record.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
            if (record.status == "passed" && step.maxSeconds > 0.0 && record.durationMs > static_cast<long long>(step.maxSeconds * 1000.0))
                fail("took " + std::to_string(record.durationMs) + " ms, over its budget of " + std::to_string(static_cast<int>(step.maxSeconds * 1000.0)) + " ms");
            if (record.status == "failed" && step.continueOnFailure)
                record.status = "soft-failed";
            return record;
        }

        // Runs steps until one fails hard (or the run aborts). True when none failed hard.
        bool RunSteps(const std::vector<Step>& steps, RunState& run, const std::map<std::string, std::string>& testVariables,
                      std::vector<StepRecord>& records, std::string& failure, std::chrono::steady_clock::time_point deadline, bool keepGoing = false)
        {
            bool allPassed = true;
            for (const Step& step : steps)
            {
                if ((run.aborted || (!allPassed && !keepGoing)) || std::chrono::steady_clock::now() > deadline)
                {
                    StepRecord skipped{ StepKindName(step.kind), step.title.empty() ? StepKindName(step.kind) : step.title, "skipped", "", "", "", 0 };
                    if (std::chrono::steady_clock::now() > deadline && failure.empty())
                    {
                        failure   = "the test ran past its time limit";
                        allPassed = false;
                    }
                    records.push_back(std::move(skipped));
                    continue;
                }
                StepRecord record = RunStep(step, run, testVariables);
                if (record.status == "failed")
                {
                    allPassed = false;
                    if (failure.empty())
                        failure = record.title + ": " + record.detail;
                }
                records.push_back(std::move(record));
            }
            return (allPassed && !run.aborted);
        }

        std::string GitCommit(const std::filesystem::path& root)
        {
            const ProcessOutput output = RunProgram({ "git", "rev-parse", "--short", "HEAD" }, root, std::chrono::seconds(10));
            return (output.exitCode == 0 ? Trim(output.output) : std::string());
        }
    }

    // ---- approvals ---------------------------------------------------------------------------------------

    const char* TrustName(Trust trust)
    {
        switch (trust)
        {
        case Trust::Approved: return "approved";
        case Trust::Changed: return "changed";
        case Trust::Draft: return "draft";
        }
        return "draft";
    }

    Approvals::Approvals(std::filesystem::path file)
        : m_file(std::move(file))
    {
        const std::string text = ReadText(m_file);
        const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
        if (document.is_object())
            m_records = document;
    }

    std::filesystem::path Approvals::ScriptPath(const std::string& relative, const std::filesystem::path& repositoryRoot, std::string& why)
    {
        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(repositoryRoot, error);
        const std::filesystem::path file = std::filesystem::weakly_canonical(root / relative, error);
        const std::string rootText = root.generic_string() + "/";
        if (error || file.generic_string().rfind(rootText, 0) != 0)
        {
            why = "a script must be a file inside the repository: " + relative;
            return {};
        }
        if (!std::filesystem::is_regular_file(file, error))
        {
            why = "no script " + relative;
            return {};
        }
        return file;
    }

    std::map<std::string, std::string> Approvals::ScriptHashes(const TestSuite& suite, const std::filesystem::path& repositoryRoot) const
    {
        std::map<std::string, std::string> hashes;
        const auto collect = [&](const std::vector<Step>& steps) {
            for (const Step& step : steps)
                if (step.kind == StepKind::Script || step.kind == StepKind::App)
                {
                    std::string why;
                    const std::filesystem::path file = ScriptPath(Substitute(step.text, suite.variables), repositoryRoot, why);
                    hashes[step.text] = file.empty() ? "missing" : Sha256Hex(ReadText(file));
                }
        };
        collect(suite.setup);
        collect(suite.teardown);
        collect(suite.onFailure);
        for (const TestCase& test : suite.tests)
        {
            collect(test.steps);
            collect(test.onFailure);
        }
        return hashes;
    }

    Trust Approvals::TrustOf(const TestSuite& suite, const std::filesystem::path& repositoryRoot) const
    {
        const std::string key = std::filesystem::weakly_canonical(suite.path).generic_string();
        if (!m_records.contains(key))
            return Trust::Draft;
        const nlohmann::json& record = m_records[key];
        if (record.value("sha256", "") != Sha256Hex(suite.sourceText))
            return Trust::Changed;
        const nlohmann::json scripts = record.value("scripts", nlohmann::json::object());
        for (const auto& [script, hash] : ScriptHashes(suite, repositoryRoot))
            if (scripts.value(script, "") != hash || hash == "missing")
                return Trust::Changed;
        return Trust::Approved;
    }

    bool Approvals::Approve(const TestSuite& suite, const std::filesystem::path& repositoryRoot, const std::string& person, std::string& problem)
    {
        nlohmann::json scripts = nlohmann::json::object();
        for (const auto& [script, hash] : ScriptHashes(suite, repositoryRoot))
        {
            if (hash == "missing")
            {
                problem = "the script " + script + " is missing; nothing was approved";
                return false;
            }
            scripts[script] = hash;
        }
        const std::string key = std::filesystem::weakly_canonical(suite.path).generic_string();
        m_records[key] = { { "sha256", Sha256Hex(suite.sourceText) }, { "scripts", scripts }, { "by", person }, { "at", NowUtc() } };
        std::filesystem::create_directories(m_file.parent_path());
        std::ofstream stream(m_file, std::ios::binary);
        stream << m_records.dump(2) << "\n";
        if (!stream)
        {
            problem = "could not write " + m_file.string();
            return false;
        }
        return true;
    }

    // ---- the run ---------------------------------------------------------------------------------------------

    int RunRecord::Count(const std::string& wanted) const
    {
        return static_cast<int>(std::count_if(tests.begin(), tests.end(), [&wanted](const TestRecord& test) { return test.status == wanted; }));
    }

    StepRecord RunSingleStep(const Step& step, SingleStep& context)
    {
        static const TestSuite none;
        RunOptions options;
        options.repositoryRoot = context.repositoryRoot;
        options.trigger        = "flow";
        RunRecord record;
        record.folder = context.runFolder;
        std::error_code ignored;
        if (!context.runFolder.empty())
            std::filesystem::create_directories(context.runFolder, ignored);
        RunState run{ none, context.link, options, context.approved, context.variables, {}, std::filesystem::file_time_type::clock::now(), 0, false, "", record };
        run.apps = context.apps;
        const StepRecord result = RunStep(step, run, {});
        context.variables   = run.variables;
        context.aborted     = run.aborted;
        context.abortReason = run.abortReason;
        return result;
    }

    RunRecord RunSuite(const TestSuite& suite, const Approvals& approvals, ApaceLink* link, const RunOptions& options)
    {
        RunRecord record;
        record.suite      = suite.name;
        record.session    = suite.session;
        record.suitePath  = suite.path;
        record.trigger    = options.trigger;
        record.host       = HostName();
        record.commit     = GitCommit(options.repositoryRoot);
        record.startedUtc = NowUtc();
        record.folder     = options.runsFolder / (SafeFileName(suite.name) + "-" + FileStamp());
        std::filesystem::create_directories(record.folder);
        const auto runStarted = std::chrono::steady_clock::now();

        const auto finish = [&]() -> RunRecord& {
            record.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - runStarted).count();
            std::ofstream(record.folder / "run.json", std::ios::binary) << RunToJson(record).dump(2) << "\n";
            std::ofstream(record.folder / "report.md", std::ios::binary) << RunToMarkdown(record);
            std::ofstream(record.folder / "junit.xml", std::ios::binary) << RunToJUnit(record);
            return record;
        };

        // Refusals before anything runs.
        const Trust trust = approvals.TrustOf(suite, options.repositoryRoot);
        if (trust != Trust::Approved)
        {
            record.status = "refused";
            record.reason = trust == Trust::Draft ? "the suite is a draft: a person approves it first (rstest approve)"
                                                  : "the suite or one of its scripts changed since it was approved: a person approves it again";
            return finish();
        }
        if (suite.usesApace)
        {
            if (link == nullptr)
            {
                record.status = "refused";
                record.reason = "the suite talks to APACE, but no APACE link is set up";
                return finish();
            }
            record.environment = link->Environment();
            if (std::find(suite.environments.begin(), suite.environments.end(), record.environment) == suite.environments.end())
            {
                record.status = "refused";
                record.reason = "this bench is \"" + record.environment + "\"; the suite runs only on: " + [&suite] {
                    std::string list;
                    for (const std::string& environment : suite.environments)
                        list += (list.empty() ? "" : ", ") + environment;
                    return list;
                }();
                return finish();
            }
            link->AddFileFolder(record.folder);
        }
        for (const auto& [name, value] : options.variables)
            if (!suite.variables.contains(name))
            {
                record.status = "refused";
                record.reason = "--var " + name + " is not a variable of this suite";
                return finish();
            }

        RunState run{ suite, link, options, true, suite.variables, {}, std::filesystem::file_time_type::clock::now(), 0, false, "", record };
        std::unique_ptr<AppControl> apps;
        if (link != nullptr)
        {
            apps = std::make_unique<AppControl>(link->Settings(), link, record.folder);
            run.apps = apps.get();
        }
        for (const auto& [name, value] : options.variables)
            run.variables[name] = value;
        run.variables["repo"]  = options.repositoryRoot.string();
        run.variables["run"]   = record.folder.string();
        run.variables["stamp"] = FileStamp();
        run.variables["environment"] = record.environment;

        const auto forever = std::chrono::steady_clock::now() + std::chrono::hours(24 * 365);
        std::string setupFailure;
        const bool setupPassed = RunSteps(suite.setup, run, {}, record.setup, setupFailure, forever);

        for (const TestCase& test : suite.tests)
        {
            TestRecord result;
            result.name = test.name;
            result.tags = test.tags;
            const bool wanted = options.tags.empty() || std::any_of(test.tags.begin(), test.tags.end(), [&options](const std::string& tag) {
                return std::find(options.tags.begin(), options.tags.end(), tag) != options.tags.end();
            });
            if (!wanted || !setupPassed || run.aborted)
            {
                result.status  = "skipped";
                result.failure = !wanted ? "not in the chosen tags" : !setupPassed ? "setup failed: " + setupFailure : "the run stopped: " + run.abortReason;
                record.tests.push_back(std::move(result));
                continue;
            }
            const auto testStarted = std::chrono::steady_clock::now();
            // The dashcam keeps the last seconds in memory; they are written only if the test fails.
            std::unique_ptr<Dashcam> dashcam;
            if (link != nullptr && link->Settings().evidence.dashcamFps > 0.0)
            {
                dashcam = std::make_unique<Dashcam>(link->Settings().evidence.dashcamFps, link->Settings().evidence.dashcamSeconds);
                dashcam->Start();
            }
            for (int attempt = 0; attempt <= test.retries; ++attempt)
            {
                result.attempts = attempt + 1;
                result.steps.clear();
                result.failure.clear();
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(static_cast<long long>(test.timeoutSeconds * 1000.0));
                if (RunSteps(test.steps, run, test.variables, result.steps, result.failure, deadline))
                {
                    result.status = "passed";
                    break;
                }
                result.status = "failed";
                if (run.aborted)
                    break;
            }
            if (dashcam)
                dashcam->Stop();
            if (result.status == "failed" && dashcam)
            {
                const std::string folderName = SafeFileName(test.name) + "-dashcam";
                std::string why;
                const std::size_t frames = dashcam->Save(record.folder / folderName, why);
                StepRecord saved{ "dashcam", "the last seconds before the failure", frames > 0 ? "passed" : "skipped",
                                  frames > 0 ? std::to_string(frames) + " frames" : (why.empty() ? std::string("no frames") : why), "",
                                  frames > 0 ? folderName : "", 0 };
                result.evidence.push_back(std::move(saved));
            }
            if (result.status == "failed")
            {
                // A moving test failed on a real machine: stop it before anything else.
                if (link != nullptr && link->Environment() == "testbench" && link->MovedSinceStop())
                    for (std::string& answer : link->StopAll())
                        record.stopAnswers.push_back(std::move(answer));
                std::string ignored;
                RunSteps(test.onFailure.empty() ? suite.onFailure : test.onFailure, run, test.variables, result.evidence, ignored, forever, true);
            }
            result.durationMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - testStarted).count();
            record.tests.push_back(std::move(result));
        }

        if (run.aborted && link != nullptr && link->Environment() == "testbench")
            for (std::string& answer : link->StopAll())
                record.stopAnswers.push_back(std::move(answer));

        // Teardown always runs, every step of it.
        const bool wasAborted = run.aborted;
        run.aborted = false;
        std::string teardownFailure;
        RunSteps(suite.teardown, run, {}, record.teardown, teardownFailure, forever, true);
        run.aborted = wasAborted;
        // Programs this run started and teardown did not stop: closed now, failed run or not.
        if (apps)
            for (std::string& detail : apps->StopAll())
                record.teardown.push_back({ "app_stop", "close what the run started", "passed", std::move(detail), "", "", 0 });

        record.status = wasAborted ? "aborted" : (!setupPassed || record.Count("failed") > 0) ? "failed" : "passed";
        record.reason = wasAborted ? run.abortReason : !setupPassed ? "setup failed: " + setupFailure : "";
        return finish();
    }

    // ---- reports -----------------------------------------------------------------------------------------------

    namespace
    {
        nlohmann::json StepsToJson(const std::vector<StepRecord>& steps)
        {
            nlohmann::json list = nlohmann::json::array();
            for (const StepRecord& step : steps)
                list.push_back({ { "kind", step.kind }, { "title", step.title }, { "status", step.status }, { "detail", step.detail },
                                 { "output", step.output }, { "artifact", step.artifact }, { "ms", step.durationMs } });
            return list;
        }

        std::string XmlEscape(const std::string& text)
        {
            std::string escaped;
            for (const char letter : text)
            {
                switch (letter)
                {
                case '<': escaped += "&lt;"; break;
                case '>': escaped += "&gt;"; break;
                case '&': escaped += "&amp;"; break;
                case '"': escaped += "&quot;"; break;
                default:
                    if (static_cast<unsigned char>(letter) >= 0x20 || letter == '\n' || letter == '\t')
                        escaped += letter;
                }
            }
            return escaped;
        }

        std::string Seconds(long long milliseconds)
        {
            std::ostringstream text;
            text.setf(std::ios::fixed);
            text.precision(3);
            text << static_cast<double>(milliseconds) / 1000.0;
            return text.str();
        }
    }

    nlohmann::json RunToJson(const RunRecord& run)
    {
        nlohmann::json tests = nlohmann::json::array();
        for (const TestRecord& test : run.tests)
            tests.push_back({ { "name", test.name }, { "tags", test.tags }, { "status", test.status }, { "failure", test.failure },
                              { "attempts", test.attempts }, { "ms", test.durationMs }, { "steps", StepsToJson(test.steps) },
                              { "evidence", StepsToJson(test.evidence) } });
        return {
            { "format", "rs-testrun/1" }, { "suite", run.suite }, { "session", run.session }, { "suitePath", run.suitePath },
            { "environment", run.environment }, { "trigger", run.trigger }, { "host", run.host }, { "commit", run.commit },
            { "started", run.startedUtc }, { "ms", run.durationMs }, { "status", run.status }, { "reason", run.reason },
            { "counts", { { "passed", run.Count("passed") }, { "failed", run.Count("failed") }, { "skipped", run.Count("skipped") } } },
            { "setup", StepsToJson(run.setup) }, { "tests", tests }, { "teardown", StepsToJson(run.teardown) },
            { "stopAnswers", run.stopAnswers }, { "folder", run.folder.string() },
        };
    }

    std::string RunToMarkdown(const RunRecord& run)
    {
        std::ostringstream out;
        out << "# " << run.suite << ": " << run.status << "\n\n";
        out << run.session << " · " << (run.environment.empty() ? "no APACE" : run.environment) << " · " << run.host << " · "
            << (run.commit.empty() ? "no commit" : run.commit) << " · " << run.startedUtc << " · " << Seconds(run.durationMs) << " s · "
            << run.trigger << "\n\n";
        if (!run.reason.empty())
            out << "**" << run.reason << "**\n\n";
        out << run.Count("passed") << " passed, " << run.Count("failed") << " failed, " << run.Count("skipped") << " skipped.\n\n";
        if (!run.tests.empty())
        {
            out << "| Test | Result | Tries | Time |\n|---|---|---|---|\n";
            for (const TestRecord& test : run.tests)
                out << "| " << test.name << " | " << test.status << " | " << test.attempts << " | " << Seconds(test.durationMs) << " s |\n";
        }
        for (const TestRecord& test : run.tests)
        {
            if (test.status != "failed")
                continue;
            out << "\n## " << test.name << "\n\n" << test.failure << "\n";
            for (const StepRecord& step : test.steps)
                if (step.status != "passed")
                    out << "\n- " << step.status << ": " << step.title << (step.detail.empty() ? "" : " — " + step.detail)
                        << (step.output.empty() ? "" : "\n\n```\n" + Tail(step.output, 1200) + "\n```");
            for (const StepRecord& step : test.evidence)
                if (!step.artifact.empty() || step.kind == "dashcam")
                    out << "\n- evidence: " << (step.artifact.empty() ? step.title + " — " + step.detail
                                                                     : "[" + step.artifact + "](" + step.artifact + ")" + (step.detail.empty() ? "" : " (" + step.detail + ")"));
            out << "\n";
        }
        // What every step left behind: traces as pictures, logs and screenshots as links.
        std::string evidence;
        for (const TestRecord& test : run.tests)
            for (const StepRecord& step : test.steps)
            {
                if (step.artifact.empty())
                    continue;
                const bool picture = step.artifact.ends_with(".svg") || step.artifact.ends_with(".png");
                evidence += "- **" + test.name + "** · " + step.title + ": " + (picture ? "\n\n  ![" + step.title + "](" + step.artifact + ")\n" : "[" + step.artifact + "](" + step.artifact + ")\n");
            }
        if (!evidence.empty())
            out << "\n## Evidence\n\n" << evidence;
        if (!run.stopAnswers.empty())
        {
            out << "\n## Stopped\n\n";
            for (const std::string& answer : run.stopAnswers)
                out << "- " << answer << "\n";
        }
        return out.str();
    }

    std::string RunToJUnit(const RunRecord& run)
    {
        std::ostringstream out;
        const int failures = run.Count("failed");
        const int skipped = run.Count("skipped");
        const int errors = (run.status == "refused" || run.status == "aborted") ? 1 : 0;
        out << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        out << "<testsuites name=\"" << XmlEscape(run.session) << "\" tests=\"" << run.tests.size() << "\" failures=\"" << failures
            << "\" errors=\"" << errors << "\" skipped=\"" << skipped << "\" time=\"" << Seconds(run.durationMs) << "\">\n";
        out << "  <testsuite name=\"" << XmlEscape(run.suite) << "\" tests=\"" << run.tests.size() << "\" failures=\"" << failures
            << "\" errors=\"" << errors << "\" skipped=\"" << skipped << "\" time=\"" << Seconds(run.durationMs) << "\" timestamp=\""
            << run.startedUtc << "\" hostname=\"" << XmlEscape(run.host) << "\">\n";
        if (errors > 0)
            out << "    <testcase classname=\"" << XmlEscape(run.session + "." + run.suite) << "\" name=\"run\"><error message=\""
                << XmlEscape(run.reason) << "\"/></testcase>\n";
        for (const TestRecord& test : run.tests)
        {
            out << "    <testcase classname=\"" << XmlEscape(run.session + "." + run.suite) << "\" name=\"" << XmlEscape(test.name)
                << "\" time=\"" << Seconds(test.durationMs) << "\">";
            if (test.status == "failed")
            {
                std::string output;
                for (const StepRecord& step : test.steps)
                    if (step.status != "passed" && !step.output.empty())
                        output += step.title + ":\n" + Tail(step.output, 2000) + "\n";
                out << "\n      <failure message=\"" << XmlEscape(test.failure) << "\">" << XmlEscape(output) << "</failure>\n    ";
            }
            else if (test.status == "skipped")
                out << "<skipped message=\"" << XmlEscape(test.failure) << "\"/>";
            out << "</testcase>\n";
        }
        out << "  </testsuite>\n</testsuites>\n";
        return out.str();
    }

    void AppendHistory(const std::filesystem::path& historyFile, const RunRecord& run)
    {
        nlohmann::json tests = nlohmann::json::array();
        for (const TestRecord& test : run.tests)
            tests.push_back({ { "name", test.name }, { "status", test.status }, { "attempts", test.attempts }, { "ms", test.durationMs } });
        const nlohmann::json line = { { "suite", run.suite }, { "session", run.session }, { "environment", run.environment },
                                      { "commit", run.commit }, { "started", run.startedUtc }, { "ms", run.durationMs },
                                      { "status", run.status }, { "trigger", run.trigger }, { "tests", tests },
                                      { "folder", run.folder.string() } };
        std::filesystem::create_directories(historyFile.parent_path());
        std::ofstream(historyFile, std::ios::binary | std::ios::app) << line.dump() << "\n";
    }

    std::vector<TestStatistics> Statistics(const std::filesystem::path& historyFile, const std::string& suiteFilter, int window)
    {
        // Runs in file order (oldest first), per suite.
        std::map<std::string, std::vector<nlohmann::json>> runs;
        std::istringstream lines(ReadText(historyFile));
        for (std::string text; std::getline(lines, text);)
        {
            const nlohmann::json line = nlohmann::json::parse(text, nullptr, false);
            if (line.is_discarded() || !line.is_object())
                continue;
            const std::string suite = line.value("suite", "");
            if (suiteFilter.empty() || suite == suiteFilter)
                runs[suite].push_back(line);
        }
        std::vector<TestStatistics> statistics;
        for (auto& [suite, list] : runs)
        {
            if (static_cast<int>(list.size()) > window)
                list.erase(list.begin(), list.end() - window);
            std::map<std::string, TestStatistics> perTest;
            std::map<std::string, std::vector<long long>> times;
            std::map<std::string, std::vector<std::string>> outcomes;
            for (const nlohmann::json& run : list)
                for (const nlohmann::json& test : run.value("tests", nlohmann::json::array()))
                {
                    const std::string name = test.value("name", "");
                    const std::string status = test.value("status", "");
                    if (status == "skipped")
                        continue;
                    TestStatistics& entry = perTest[name];
                    entry.suite = suite;
                    entry.test = name;
                    ++entry.runs;
                    entry.passed += status == "passed" ? 1 : 0;
                    entry.flaky = entry.flaky || (status == "passed" && test.value("attempts", 1) > 1);
                    entry.lastStatus = status;
                    times[name].push_back(test.value("ms", 0LL));
                    outcomes[name].push_back(status);
                }
            for (auto& [name, entry] : perTest)
            {
                const std::vector<std::string>& seen = outcomes[name];
                entry.passRate = entry.runs == 0 ? 0.0 : static_cast<double>(entry.passed) / entry.runs;
                entry.flaky = entry.flaky || (entry.passed > 0 && entry.passed < entry.runs);
                entry.newFailure = seen.size() >= 2 && seen.back() == "failed" && seen[seen.size() - 2] == "passed";
                std::vector<long long>& sorted = times[name];
                std::sort(sorted.begin(), sorted.end());
                long long total = 0;
                for (const long long value : sorted)
                    total += value;
                entry.meanMs = sorted.empty() ? 0 : total / static_cast<long long>(sorted.size());
                entry.p95Ms = sorted.empty() ? 0 : sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(0.95 * static_cast<double>(sorted.size())))];
                statistics.push_back(entry);
            }
        }
        return statistics;
    }

    namespace
    {
        // The first line of a reason, cut so one failure stays one short line.
        std::string ShortReason(const std::string& reason, std::size_t maxLength = 120)
        {
            std::string firstLine = reason.substr(0, reason.find_first_of("\r\n"));
            if (firstLine.size() > maxLength)
                firstLine = firstLine.substr(0, maxLength - 3) + "...";
            return firstLine;
        }
    }

    std::vector<std::string> FailureLines(const std::vector<RunRecord>& runs)
    {
        std::vector<std::string> lines;
        for (const RunRecord& run : runs)
        {
            if (run.status == "refused" || run.status == "aborted")
                lines.push_back(run.suite + " " + run.status + " — " + ShortReason(run.reason));
            for (const TestRecord& test : run.tests)
                if (test.status == "failed")
                    lines.push_back(run.suite + " / " + test.name + " — " + ShortReason(test.failure));
        }
        return lines;
    }

    std::string RunsToSummary(const std::vector<RunRecord>& runs)
    {
        int passedTests = 0;
        int failedTests = 0;
        int skippedTests = 0;
        int allTests = 0;
        for (const RunRecord& run : runs)
        {
            passedTests += run.Count("passed");
            failedTests += run.Count("failed");
            skippedTests += run.Count("skipped");
            allTests += static_cast<int>(run.tests.size());
        }
        std::ostringstream out;
        out << "## " << passedTests << "/" << allTests << " passed";
        if (failedTests > 0)
            out << " · " << failedTests << " failed";
        if (skippedTests > 0)
            out << " · " << skippedTests << " skipped";
        out << "\n\n";
        for (const std::string& line : FailureLines(runs))
            out << "- " << line << "\n";
        return out.str();
    }

    std::string StatisticsToMarkdown(const std::vector<TestStatistics>& statistics)
    {
        std::ostringstream out;
        out << "| Suite | Test | Runs | Pass rate | Last | Flaky | New failure | Mean | p95 |\n|---|---|---|---|---|---|---|---|---|\n";
        for (const TestStatistics& entry : statistics)
            out << "| " << entry.suite << " | " << entry.test << " | " << entry.runs << " | " << static_cast<int>(entry.passRate * 100.0 + 0.5)
                << "% | " << entry.lastStatus << " | " << (entry.flaky ? "yes" : "") << " | " << (entry.newFailure ? "yes" : "") << " | "
                << Seconds(entry.meanMs) << " s | " << Seconds(entry.p95Ms) << " s |\n";
        return out.str();
    }
}
