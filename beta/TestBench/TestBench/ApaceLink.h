#pragma once

// TestBench → APACE: one line at a time over APACE's remote-control port (127.0.0.1:8790, reply ends with <<END>>),
// straight from C++, no Python, no MCP. Every line passes RS Guard's rules first. Motion, GUI input and process edits
// run only after this bench's own probe confirms where it runs, checked again before each such line and after any
// line that may swap the configuration:
//   simulation: the simulation probe says the machine is simulated;
//   testbench:  the machine probe says this is the declared test bench (a real machine with its RTC), where the person
//               who set up bench.json allows motion; its stop lines are sent when a moving test fails or a run aborts.

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    // The bench's own settings, kept by the person in the data folder (TestBench/bench.json), never in a suite:
    // a suite cannot loosen them.
    struct BenchSettings
    {
        std::string environment = "simulation";   // "simulation" or "testbench"
        std::string apaceHost = "127.0.0.1";
        int         apacePort = 8790;
        double      replySeconds = 30.0;
        std::string simulationProbeLine;      // a read line, e.g. get "Settings/Global simulation"
        std::string simulationProbeExpect;    // a regular expression its reply matches only in simulation
        std::string machineProbeLine;         // testbench: a read line naming the machine, e.g. sysinfo
        std::string machineProbeExpect;       // testbench: matches only on this bench (its name, its RTC)
        std::vector<std::string> stopLines;   // testbench: sent when a moving test fails or a run aborts (Stop only)
        std::vector<std::filesystem::path> fileFolders;   // where APACE may write screenshots and exports
    };

    BenchSettings LoadBenchSettings(const std::filesystem::path& file, std::string& problem);

    struct ApaceOutcome
    {
        bool        sent = false;
        bool        failed = false;          // not sent, or APACE answered "err ..."
        bool        simulationLost = false;  // the machine is not simulated any more: stop the run
        std::string reply;
        std::string why;                     // refusal or failure, for the report
        std::string verbClass;               // RS Guard's class of the line
    };

    class ApaceLink
    {
    public:
        // sendLine is the transport; empty uses TCP to the bench settings' host and port (tests pass their own).
        explicit ApaceLink(BenchSettings settings, std::function<std::string(const std::string& line, std::string& error)> sendLine = nullptr);

        // approvedLiteral: the line is written as is (no variables) in a suite a person approved. Lines that would
        // ask a person at the machine (config.load, quit, ...) run only then, and only in the confirmed environment.
        ApaceOutcome Send(const std::string& line, bool approvedLiteral, const std::filesystem::path& workingFolder);

        // The run's own folder: APACE may write screenshots there.
        void AddFileFolder(const std::filesystem::path& folder) { m_settings.fileFolders.push_back(folder); }

        bool EnvironmentConfirmed() const { return m_environmentConfirmed; }
        const std::string& Environment() const { return m_settings.environment; }
        bool MovedSinceStop() const { return m_movedSinceStop; }

        // Sends the bench's stop lines (only Stop and Abort pass). What each answered, for the report.
        std::vector<std::string> StopAll();

    private:
        bool Probe(std::string& why);
        std::string Transmit(const std::string& line, std::string& error);

        BenchSettings m_settings;
        std::function<std::string(const std::string&, std::string&)> m_sendLine;
        bool m_environmentConfirmed = false;
        bool m_movedSinceStop = false;
    };
}
