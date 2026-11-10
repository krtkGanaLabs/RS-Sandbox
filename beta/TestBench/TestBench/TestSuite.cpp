#include "TestSuite.h"

#include <fstream>
#include <regex>
#include <set>
#include <sstream>

namespace redsquirrel::testbench
{
    namespace
    {
        const std::map<std::string, StepKind> kKinds = {
            { "run", StepKind::Run },           { "script", StepKind::Script },         { "expect_file", StepKind::ExpectFile },
            { "wait", StepKind::Wait },         { "wait_for", StepKind::WaitFor },      { "log_mark", StepKind::LogMark },
            { "expect_log", StepKind::ExpectLog }, { "screenshot", StepKind::Screenshot }, { "set", StepKind::Set },
            { "note", StepKind::Note },         { "apace", StepKind::Apace },           { "apace_expect", StepKind::ApaceExpect },
            { "apace_wait", StepKind::ApaceWait }, { "app", StepKind::App },
            { "app_start", StepKind::AppStart },  { "app_stop", StepKind::AppStop },        { "apace_process", StepKind::ApaceProcess },
        };

        bool ValidPattern(const std::string& pattern)
        {
            try
            {
                std::regex check(pattern);
                return true;
            }
            catch (const std::regex_error&)
            {
                return false;
            }
        }

        std::vector<std::string> Strings(const Json& value)
        {
            std::vector<std::string> list;
            if (value.is_array())
                for (const Json& item : value)
                    if (item.is_string())
                        list.push_back(item.get<std::string>());
            return list;
        }

        std::optional<Step> ReadStep(const Json& item, const std::string& where, std::vector<std::string>& problems, bool& usesApace)
        {
            if (!item.is_object() || !item.contains("do") || !item["do"].is_string())
            {
                problems.push_back(where + ": a step needs \"do\" (run, script, expect_file, wait, wait_for, log_mark, expect_log, "
                                           "screenshot, set, note, apace, apace_expect, apace_wait, app, app_start, app_stop, apace_process)");
                return std::nullopt;
            }
            const auto kind = StepKindFrom(item["do"].get<std::string>());
            if (!kind)
            {
                problems.push_back(where + ": unknown step \"" + item["do"].get<std::string>() + "\"");
                return std::nullopt;
            }
            Step step;
            step.kind              = *kind;
            step.title             = item.value("title", "");
            step.arguments         = Strings(item.value("args", Json::array()));
            step.text              = item.value("line", item.value("path", item.value("text", item.value("value", std::string()))));
            step.name              = item.value("name", item.value("mark", item.value("program", std::string())));
            if (item.contains("process") && item["process"].is_string())
                step.text = item["process"].get<std::string>();
            step.workingFolder     = item.value("cwd", "");
            step.expect            = item.value("expect", "");
            step.reject            = item.value("reject", "");
            step.saveOutputAs      = item.value("saveAs", "");
            step.seconds           = item.value("seconds", 0.0);
            step.timeoutSeconds    = item.value("timeout", 300.0);
            step.maxSeconds        = item.value("maxSeconds", 0.0);
            step.pollSeconds       = item.value("poll", 0.5);
            step.continueOnFailure = item.value("soft", false);
            step.newerThanRun      = item.value("newerThanRun", false);
            if (item.contains("exitCode"))
                step.exitCode = item["exitCode"].is_null() ? std::nullopt : std::optional<int>(item["exitCode"].get<int>());

            for (const std::string* pattern : { &step.expect, &step.reject })
                if (!pattern->empty() && !ValidPattern(*pattern))
                    problems.push_back(where + ": not a valid regular expression: " + *pattern);

            switch (step.kind)
            {
            case StepKind::Run:
                if (step.arguments.empty())
                    problems.push_back(where + ": run needs \"args\" (the program first)");
                break;
            case StepKind::Script:
                if (step.text.empty() || step.text.size() < 4 || step.text.substr(step.text.size() - 4) != ".ps1")
                    problems.push_back(where + ": script needs \"path\" to a .ps1 file inside the repository");
                break;
            case StepKind::App:
                if (step.text.size() < 5 || step.text.substr(step.text.size() - 5) != ".rsui")
                    problems.push_back(where + ": app needs \"path\" to a .rsui file inside the repository");
                break;
            case StepKind::ExpectFile:
            case StepKind::WaitFor:
            case StepKind::LogMark:
            case StepKind::ExpectLog:
                if (step.text.empty())
                    problems.push_back(where + ": " + item["do"].get<std::string>() + " needs \"path\"");
                if ((step.kind == StepKind::LogMark || step.kind == StepKind::ExpectLog) && step.name.empty())
                    step.name = "default";
                break;
            case StepKind::Set:
                if (step.name.empty())
                    problems.push_back(where + ": set needs \"name\"");
                break;
            case StepKind::Apace:
            case StepKind::ApaceExpect:
            case StepKind::ApaceWait:
                usesApace = true;
                if (step.text.empty())
                    problems.push_back(where + ": " + item["do"].get<std::string>() + " needs \"line\"");
                if (step.text.find_first_of(std::string("\r\n\0", 3)) != std::string::npos)
                    problems.push_back(where + ": an APACE line cannot hold a line break");
                if (step.kind != StepKind::Apace && step.expect.empty())
                    problems.push_back(where + ": " + item["do"].get<std::string>() + " needs \"expect\"");
                break;
            case StepKind::AppStart:
            case StepKind::AppStop:
                usesApace = true;   // the programs are the bench's: they come with its settings and its environment check
                if (step.name.empty())
                    problems.push_back(where + ": " + item["do"].get<std::string>() + " needs \"program\" (a name from bench.json)");
                break;
            case StepKind::ApaceProcess:
                usesApace = true;
                if (step.text.empty())
                    problems.push_back(where + ": apace_process needs \"process\" (an existing APACE process)");
                if (step.text.find_first_of(std::string("\r\n\"\0", 4)) != std::string::npos)
                    problems.push_back(where + ": a process name cannot hold quotes or line breaks");
                if (!item.contains("timeout"))
                    step.timeoutSeconds = 600.0;
                break;
            default:
                break;
            }
            if ((step.kind == StepKind::WaitFor || step.kind == StepKind::ApaceWait) && step.seconds <= 0)
                step.seconds = 30.0;
            return step;
        }

        std::vector<Step> ReadSteps(const Json& list, const std::string& where, std::vector<std::string>& problems, bool& usesApace)
        {
            std::vector<Step> steps;
            if (!list.is_array())
                return steps;
            for (std::size_t index = 0; index < list.size(); ++index)
                if (auto step = ReadStep(list[index], where + " step " + std::to_string(index + 1), problems, usesApace))
                    steps.push_back(std::move(*step));
            return steps;
        }
    }

    const char* StepKindName(StepKind kind)
    {
        for (const auto& [name, value] : kKinds)
            if (value == kind)
                return name.c_str();
        return "note";
    }

    std::optional<StepKind> StepKindFrom(const std::string& name)
    {
        const auto found = kKinds.find(name);
        return (found == kKinds.end() ? std::nullopt : std::optional<StepKind>(found->second));
    }

    std::string Substitute(const std::string& text, const std::map<std::string, std::string>& variables)
    {
        std::string result;
        std::size_t position = 0;
        while (position < text.size())
        {
            const std::size_t open = text.find("${", position);
            const std::size_t close = open == std::string::npos ? std::string::npos : text.find('}', open);
            if (open == std::string::npos || close == std::string::npos)
            {
                result.append(text, position, std::string::npos);
                break;
            }
            result.append(text, position, open - position);
            const auto found = variables.find(text.substr(open + 2, close - open - 2));
            result += found != variables.end() ? found->second : text.substr(open, close - open + 1);
            position = close + 1;
        }
        return result;
    }

    std::optional<TestSuite> ParseSuite(const std::string& text, const std::string& path, std::vector<std::string>& problems)
    {
        const Json document = Json::parse(text, nullptr, false);
        if (document.is_discarded() || !document.is_object())
        {
            problems.push_back(path + ": not a JSON object");
            return std::nullopt;
        }
        if (document.value("format", "") != "rs-testsuite/1")
            problems.push_back(path + ": \"format\" must be \"rs-testsuite/1\"");

        TestSuite suite;
        suite.path        = path;
        suite.sourceText  = text;
        suite.name        = document.value("name", "");
        suite.session     = document.value("session", "Default");
        suite.description = document.value("description", "");
        suite.tags        = Strings(document.value("tags", Json::array()));
        if (document.contains("environments"))
            suite.environments = Strings(document["environments"]);
        for (const std::string& environment : suite.environments)
            if (environment != "simulation" && environment != "testbench")
                problems.push_back(path + ": environments may be \"simulation\" and \"testbench\", not \"" + environment + "\"");
        if (suite.name.empty())
            problems.push_back(path + ": a suite needs \"name\"");
        const Json variables = document.value("variables", Json::object());   // items() needs a value that outlives the loop
        for (const auto& [name, value] : variables.items())
            suite.variables[name] = value.is_string() ? value.get<std::string>() : value.dump();

        suite.setup     = ReadSteps(document.value("setup", Json::array()), "setup", problems, suite.usesApace);
        suite.teardown  = ReadSteps(document.value("teardown", Json::array()), "teardown", problems, suite.usesApace);
        suite.onFailure = ReadSteps(document.value("onFailure", Json::array()), "onFailure", problems, suite.usesApace);

        std::set<std::string> names;
        for (const Json& item : document.value("tests", Json::array()))
        {
            TestCase base;
            base.name           = item.value("name", "");
            base.tags           = Strings(item.value("tags", Json::array()));
            base.retries        = std::max(0, item.value("retries", 0));
            base.timeoutSeconds = item.value("timeout", 1800.0);
            const std::string where = "test \"" + base.name + "\"";
            base.steps     = ReadSteps(item.value("steps", Json::array()), where, problems, suite.usesApace);
            base.onFailure = ReadSteps(item.value("onFailure", Json::array()), where + " onFailure", problems, suite.usesApace);
            if (base.name.empty() || base.steps.empty())
                problems.push_back(path + ": every test needs \"name\" and at least one step");

            // Data-driven: one test per matrix row, the row's values as variables and in the name.
            const Json matrix = item.value("matrix", Json::array());
            std::vector<TestCase> expanded;
            if (matrix.is_array() && !matrix.empty())
            {
                for (const Json& row : matrix)
                {
                    TestCase copy = base;
                    std::string label;
                    for (const auto& [name, value] : row.items())
                    {
                        copy.variables[name] = value.is_string() ? value.get<std::string>() : value.dump();
                        label += (label.empty() ? "" : ", ") + name + "=" + copy.variables[name];
                    }
                    copy.name += " [" + label + "]";
                    expanded.push_back(std::move(copy));
                }
            }
            else
                expanded.push_back(std::move(base));
            for (TestCase& test : expanded)
            {
                if (!names.insert(test.name).second)
                    problems.push_back(path + ": two tests are called \"" + test.name + "\"");
                suite.tests.push_back(std::move(test));
            }
        }
        if (suite.tests.empty())
            problems.push_back(path + ": a suite needs at least one test");
        if (!problems.empty())
            return std::nullopt;
        return suite;
    }

    std::optional<TestSuite> LoadSuite(const std::string& path, std::vector<std::string>& problems)
    {
        std::ifstream stream(path, std::ios::binary);
        if (!stream)
        {
            problems.push_back("cannot read " + path);
            return std::nullopt;
        }
        std::ostringstream text;
        text << stream.rdbuf();
        return ParseSuite(text.str(), path, problems);
    }

    std::string DraftProcessSuite(const std::vector<ApaceProcess>& processes, bool startApace, double timeoutSeconds)
    {
        Json tests = Json::array();
        for (const ApaceProcess& process : processes)
            tests.push_back({ { "name", process.name },
                              { "tags", { "apace-process" } },
                              { "steps", { { { "do", "apace_process" }, { "process", process.name }, { "timeout", timeoutSeconds } } } } });
        Json suite = { { "format", "rs-testsuite/1" },
                       { "name", "apace-processes" },
                       { "session", "APACE processes" },
                       { "description", "Every existing APACE process, run to its end in simulation (drafted from the process files; approve to run)." },
                       { "tags", { "apace" } },
                       { "environments", { "simulation" } },
                       { "tests", tests },
                       { "onFailure", { { { "do", "screenshot" }, { "title", "the desktop when it failed" } } } } };
        if (startApace)
            suite["setup"] = { { { "do", "app_start" }, { "program", "apace" } } };
        return (suite.dump(2) + "\n");
    }
}
