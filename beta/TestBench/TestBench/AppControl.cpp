#include "AppControl.h"

#include "ApaceLog.h"

#include <chrono>
#include <fstream>
#include <regex>
#include <sstream>
#include <thread>

namespace redsquirrel::testbench
{
    namespace
    {
        std::string Tail(const std::filesystem::path& file, std::size_t most = 400)
        {
            std::ifstream stream(file, std::ios::binary);
            std::ostringstream text;
            text << stream.rdbuf();
            const std::string all = text.str();
            return (all.size() > most ? all.substr(all.size() - most) : all);
        }
    }

    AppControl::AppControl(const BenchSettings& settings, ApaceLink* link, std::filesystem::path runFolder)
        : m_settings(settings)
        , m_link(link)
        , m_runFolder(std::move(runFolder))
    {
    }

    AppControl::~AppControl()
    {
        StopAll();
    }

    bool AppControl::HookAnswers()
    {
        return (m_link != nullptr && !m_link->Send("ping", false, m_runFolder).failed);
    }

    bool AppControl::Start(const std::string& name, std::string& detail)
    {
        const auto found = m_settings.programs.find(name);
        if (found == m_settings.programs.end())
        {
            detail = "bench.json has no program \"" + name + "\" (programs: the person at this PC lists them)";
            return false;
        }
        const BenchSettings::Program& program = found->second;
        if (m_running.contains(name) && m_running[name]->Running())
        {
            detail = name + " is already running (started by this run)";
            return true;
        }
        if (program.ready == "hook" && HookAnswers())
        {
            detail = "APACE already answers on the hook: used as it is, not started again, and not stopped by this run";
            return true;
        }
        std::error_code error;
        if (!std::filesystem::exists(program.path, error))
        {
            detail = "no program at " + program.path.string();
            return false;
        }

        std::vector<std::string> arguments = { program.path.string() };
        arguments.insert(arguments.end(), program.arguments.begin(), program.arguments.end());
        const std::filesystem::path output = m_runFolder / (name + ".output.txt");
        auto started = std::make_unique<StartedProgram>();
        std::string why;
        const std::string since = LocalStamp();
        if (!started->Start(arguments, program.workingFolder.empty() ? program.path.parent_path() : program.workingFolder, output, why))
        {
            detail = why;
            return false;
        }
        StartedProgram& running = *started;
        m_running[name] = std::move(started);

        const auto begun = std::chrono::steady_clock::now();
        const auto deadline = begun + std::chrono::milliseconds(static_cast<long long>(program.readySeconds * 1000.0));
        while (true)
        {
            if (!running.Running())
            {
                detail = name + " ended while starting (exit code " + std::to_string(running.ExitCode()) + "): " + Tail(output);
                return false;
            }
            bool ready = program.ready == "none";
            if (program.ready == "hook")
                ready = HookAnswers();
            else if (program.ready == "log" && !program.readyLog.empty() && !m_settings.log.file.empty())
            {
                const std::string written = LogText(ReadLogSince(m_settings.log.file, since, m_settings.log));
                try
                {
                    ready = std::regex_search(written, std::regex(program.readyLog));
                }
                catch (const std::regex_error&)
                {
                    detail = "programs." + name + ".readyLog is not a valid regular expression";
                    return false;
                }
            }
            if (ready)
            {
                const long long took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begun).count();
                detail = name + " started and ready (" + program.ready + ") after " + std::to_string(took) + " ms";
                return true;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                detail = name + " was not ready (" + program.ready + ") within " + std::to_string(static_cast<int>(program.readySeconds)) + " s";
                return false;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    bool AppControl::Stop(const std::string& name, std::string& detail)
    {
        const auto found = m_running.find(name);
        if (found == m_running.end())
        {
            detail = name + " was not started by this run; it is left as it is";
            return true;
        }
        const auto program = m_settings.programs.find(name);
        const double grace = program == m_settings.programs.end() ? 10.0 : program->second.stopSeconds;
        const bool closed = found->second->Stop(grace);
        detail = name + (closed ? " closed when asked" : " did not close within " + std::to_string(static_cast<int>(grace)) + " s and was ended");
        m_running.erase(found);
        return true;
    }

    std::vector<std::string> AppControl::StopAll()
    {
        std::vector<std::string> answers;
        std::vector<std::string> names;
        for (const auto& [name, program] : m_running)
            names.push_back(name);
        for (const std::string& name : names)
        {
            std::string detail;
            Stop(name, detail);
            answers.push_back(detail);
        }
        return answers;
    }
}
