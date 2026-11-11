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
#include <map>
#include <mutex>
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

        // Programs a suite may start and stop by name (app_start, app_stop); a suite never names an .exe itself.
        struct Program
        {
            std::filesystem::path path;
            std::vector<std::string> arguments;
            std::filesystem::path workingFolder;
            std::string ready = "hook";     // hook: APACE answers ping; log: readyLog appears in the APACE log; none
            std::string readyLog;           // ready = log: a regular expression
            double readySeconds = 120.0;
            double stopSeconds = 30.0;      // after asking it to close, it is ended
        };
        std::map<std::string, Program> programs;

        // APACE's own processes (apace_process): only those that exist run, and nothing about them is changed.
        struct Processes
        {
            std::filesystem::path folder;                  // where the process files are; read by ProcessCatalog
            std::string listLine  = "process.list";        // read: the processes APACE has now
            std::string openLine  = "process.open ${process}";
            std::string startLine = "process.start";       // motion: global simulation, or the declared test bench
            std::string pauseLine = "process.pause";       // after a time-out or an error
            std::string resetLine = "process.reset";
            // Both are matched without regard to case, ${process} being the process's name.
            std::string doneLog   = "process\\s+\"?${process}\"?.*\\b(finished|done|completed)\\b";   // in the log since the start
            std::string errorLog  = "process\\s+\"?${process}\"?.*\\b(error|failed|aborted)\\b";
            double pollSeconds = 1.0;
        } processes;

        // APACE's log: read by time stamp from the start of a step, so a restart or a new file loses nothing.
        struct Log
        {
            std::filesystem::path file;        // empty: asked from APACE with fileLine
            std::string fileLine  = "log.file";
            std::string timestamp = "^(\\d{4}-\\d{2}-\\d{2}[ T]\\d{2}:\\d{2}:\\d{2}(?:[.,]\\d+)?|\\d{2}\\.\\d{2}\\.\\d{4} \\d{2}:\\d{2}:\\d{2}(?:[.,]\\d+)?)";
            std::string line;                  // optional: groups 1 time, 2 level, 3 source, 4 text
        } log;

        // Evidence beside the screenshots: frames kept in memory and written only when a test fails, and axis values.
        struct Evidence
        {
            double dashcamFps = 2.0;           // 0: off
            double dashcamSeconds = 30.0;      // how much is kept
            std::vector<std::string> traceLines;   // read lines, e.g. get "Axis X/Position"; one column each
            double traceHz = 10.0;
        } evidence;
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

        // Asks the bench's own probe now where this runs (simulation or the declared test bench). True when confirmed;
        // otherwise why not. The same check Send makes before a line that moves.
        bool CheckEnvironment(std::string& why);

        bool EnvironmentConfirmed() const { return m_environmentConfirmed; }
        const std::string& Environment() const { return m_settings.environment; }
        bool MovedSinceStop() const { return m_movedSinceStop; }

        // Sends the bench's stop lines (only Stop and Abort pass). What each answered, for the report.
        std::vector<std::string> StopAll();

        const BenchSettings& Settings() const { return m_settings; }

    private:
        bool Probe(std::string& why);
        std::string Transmit(const std::string& line, std::string& error);

        BenchSettings m_settings;
        std::function<std::string(const std::string&, std::string&)> m_sendLine;
        bool m_environmentConfirmed = false;
        bool m_movedSinceStop = false;
        std::recursive_mutex m_mutex;   // the trace reads while a step sends: one line at a time
    };
}
