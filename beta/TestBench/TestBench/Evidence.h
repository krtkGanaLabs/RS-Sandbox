#pragma once

// Evidence beside screenshots and logs:
//   Dashcam   - the desktop a few times a second, kept in memory for the last seconds, written only when a test fails;
//   AxisTrace - read lines (axis positions, states) a few times a second while an APACE process runs: a CSV and a chart.

#include "ApaceLink.h"

#include <atomic>
#include <chrono>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace redsquirrel::testbench
{
    class Dashcam
    {
    public:
        Dashcam(double framesPerSecond, double seconds);
        ~Dashcam();
        void Start();
        void Stop();
        // Writes the kept frames as 001.png, 002.png, ...; how many. Empty `why` when it simply had nothing.
        std::size_t Save(const std::filesystem::path& folder, std::string& why);

    private:
        void Loop();
        struct Frame
        {
            std::chrono::steady_clock::time_point taken;
            std::vector<unsigned char> png;
        };
        double m_framesPerSecond;
        std::size_t m_most;
        std::deque<Frame> m_frames;
        std::string m_why;   // why no frame could be taken
        std::mutex m_mutex;
        std::atomic<bool> m_running{ false };
        std::thread m_thread;
    };

    class AxisTrace
    {
    public:
        AxisTrace(ApaceLink& link, std::vector<std::string> lines, double hz, std::filesystem::path workingFolder);
        ~AxisTrace();
        void Start();
        void Stop();
        std::size_t Samples();
        // trace.csv (milliseconds, then one column per line) and a chart, one band per line.
        bool Write(const std::filesystem::path& csvFile, const std::filesystem::path& svgFile);

    private:
        void Loop();
        ApaceLink& m_link;
        std::vector<std::string> m_lines;
        double m_hz;
        std::filesystem::path m_workingFolder;
        std::vector<std::pair<long long, std::vector<double>>> m_samples;
        std::mutex m_mutex;
        std::atomic<bool> m_running{ false };
        std::thread m_thread;
    };

    // The first number in a reply ("ok 12.5 mm" -> 12.5); NaN when there is none.
    double FirstNumber(const std::string& reply);
    std::string TraceToSvg(const std::vector<std::string>& lines, const std::vector<std::pair<long long, std::vector<double>>>& samples);
}
