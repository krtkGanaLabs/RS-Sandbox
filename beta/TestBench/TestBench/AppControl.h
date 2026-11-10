#pragma once

// Programs a run starts and stops by the name bench.json gives them (app_start apace, app_stop apace).
// A suite never names an .exe. Whatever a run started is stopped when it ends, failed or not.

#include "ApaceLink.h"
#include "Support.h"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    class AppControl
    {
    public:
        AppControl(const BenchSettings& settings, ApaceLink* link, std::filesystem::path runFolder);
        ~AppControl();

        // Starts it and waits until it is ready (bench.json: hook, log or none). detail says what happened.
        bool Start(const std::string& name, std::string& detail);
        // Asks it to close, then ends it after its stopSeconds. Only a program this run started.
        bool Stop(const std::string& name, std::string& detail);
        // Every program still running that this run started; what happened to each.
        std::vector<std::string> StopAll();

    private:
        bool HookAnswers();
        const BenchSettings& m_settings;
        ApaceLink* m_link;
        std::filesystem::path m_runFolder;
        std::map<std::string, std::unique_ptr<StartedProgram>> m_running;
    };
}
