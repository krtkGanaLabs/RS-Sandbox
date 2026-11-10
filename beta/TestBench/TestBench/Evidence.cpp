#include "Evidence.h"

#include "Png.h"
#include "Support.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <limits>
#include <regex>
#include <sstream>

namespace redsquirrel::testbench
{
    // ---- dashcam ----------------------------------------------------------------------------------------

    Dashcam::Dashcam(double framesPerSecond, double seconds)
        : m_framesPerSecond(framesPerSecond)
        , m_most(static_cast<std::size_t>(std::max(1.0, framesPerSecond * seconds)))
    {
    }

    Dashcam::~Dashcam()
    {
        Stop();
    }

    void Dashcam::Start()
    {
        if (m_framesPerSecond <= 0.0 || m_running.exchange(true))
            return;
        m_thread = std::thread([this] { Loop(); });
    }

    void Dashcam::Stop()
    {
        m_running = false;
        if (m_thread.joinable())
            m_thread.join();
    }

    void Dashcam::Loop()
    {
        const auto period = std::chrono::milliseconds(static_cast<long long>(1000.0 / m_framesPerSecond));
        while (m_running)
        {
            const auto taken = std::chrono::steady_clock::now();
            int width = 0;
            int height = 0;
            std::vector<unsigned char> rgb;
            std::string why;
            if (!CaptureDesktopRgb(width, height, rgb, why))
            {
                std::scoped_lock lock(m_mutex);
                m_why = why;
                return;   // no desktop now means none later either
            }
            // Wide desktops at half size: a quarter of the bytes, still readable.
            if (width > 1600)
            {
                const int halfWidth = width / 2;
                const int halfHeight = height / 2;
                std::vector<unsigned char> half(static_cast<std::size_t>(halfWidth) * static_cast<std::size_t>(halfHeight) * 3);
                for (int row = 0; row < halfHeight; ++row)
                    for (int column = 0; column < halfWidth; ++column)
                        for (int channel = 0; channel < 3; ++channel)
                        {
                            const auto at = [&](int y, int x) {
                                return static_cast<unsigned int>(rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(channel)]);
                            };
                            const unsigned int sum = at(row * 2, column * 2) + at(row * 2, column * 2 + 1) + at(row * 2 + 1, column * 2) + at(row * 2 + 1, column * 2 + 1);
                            half[(static_cast<std::size_t>(row) * static_cast<std::size_t>(halfWidth) + static_cast<std::size_t>(column)) * 3 + static_cast<std::size_t>(channel)] =
                                static_cast<unsigned char>(sum / 4);
                        }
                rgb = std::move(half);
                width = halfWidth;
                height = halfHeight;
            }
            Frame frame{ taken, EncodePng(width, height, rgb) };
            {
                std::scoped_lock lock(m_mutex);
                m_frames.push_back(std::move(frame));
                while (m_frames.size() > m_most)
                    m_frames.pop_front();
            }
            const auto next = taken + period;
            while (m_running && std::chrono::steady_clock::now() < next)
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    std::size_t Dashcam::Save(const std::filesystem::path& folder, std::string& why)
    {
        std::scoped_lock lock(m_mutex);
        why = m_why;
        std::size_t written = 0;
        for (const Frame& frame : m_frames)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "%03zu.png", written + 1);
            if (WriteBytes(folder / name, frame.png))
                ++written;
        }
        return written;
    }

    // ---- axis trace ---------------------------------------------------------------------------------------

    double FirstNumber(const std::string& reply)
    {
        static const std::regex number(R"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)");
        std::smatch found;
        if (!std::regex_search(reply, found, number))
            return std::numeric_limits<double>::quiet_NaN();
        try
        {
            return std::stod(found[0].str());
        }
        catch (const std::exception&)
        {
            return std::numeric_limits<double>::quiet_NaN();
        }
    }

    AxisTrace::AxisTrace(ApaceLink& link, std::vector<std::string> lines, double hz, std::filesystem::path workingFolder)
        : m_link(link)
        , m_lines(std::move(lines))
        , m_hz(hz)
        , m_workingFolder(std::move(workingFolder))
    {
    }

    AxisTrace::~AxisTrace()
    {
        Stop();
    }

    void AxisTrace::Start()
    {
        if (m_lines.empty() || m_hz <= 0.0 || m_running.exchange(true))
            return;
        m_thread = std::thread([this] { Loop(); });
    }

    void AxisTrace::Stop()
    {
        m_running = false;
        if (m_thread.joinable())
            m_thread.join();
    }

    std::size_t AxisTrace::Samples()
    {
        std::scoped_lock lock(m_mutex);
        return m_samples.size();
    }

    void AxisTrace::Loop()
    {
        const auto started = std::chrono::steady_clock::now();
        const auto period = std::chrono::milliseconds(static_cast<long long>(1000.0 / m_hz));
        while (m_running)
        {
            const auto taken = std::chrono::steady_clock::now();
            std::vector<double> values;
            for (const std::string& line : m_lines)
            {
                // Read lines only (checked when bench.json is read); RS Guard checks each again in Send.
                const ApaceOutcome outcome = m_link.Send(line, false, m_workingFolder);
                values.push_back(outcome.failed ? std::numeric_limits<double>::quiet_NaN() : FirstNumber(outcome.reply.substr(outcome.reply.rfind("ok", 0) == 0 ? 2 : 0)));
            }
            {
                std::scoped_lock lock(m_mutex);
                m_samples.push_back({ std::chrono::duration_cast<std::chrono::milliseconds>(taken - started).count(), std::move(values) });
            }
            const auto next = taken + period;
            while (m_running && std::chrono::steady_clock::now() < next)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }

    std::string TraceToSvg(const std::vector<std::string>& lines, const std::vector<std::pair<long long, std::vector<double>>>& samples)
    {
        constexpr double kWidth = 760.0;
        constexpr double kBand = 110.0;
        constexpr double kLeft = 70.0;
        constexpr double kRight = 10.0;
        const double height = 20.0 + kBand * static_cast<double>(lines.size());
        const long long lastTime = samples.empty() ? 1 : std::max<long long>(1, samples.back().first);
        std::ostringstream svg;
        svg << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << kWidth << "\" height=\"" << height
            << "\" font-family=\"sans-serif\" font-size=\"11\"><rect width=\"100%\" height=\"100%\" fill=\"#ffffff\"/>\n";
        for (std::size_t column = 0; column < lines.size(); ++column)
        {
            double low = std::numeric_limits<double>::infinity();
            double high = -std::numeric_limits<double>::infinity();
            for (const auto& [time, values] : samples)
                if (column < values.size() && !std::isnan(values[column]))
                {
                    low = std::min(low, values[column]);
                    high = std::max(high, values[column]);
                }
            const double top = 10.0 + kBand * static_cast<double>(column);
            const double plotHeight = kBand - 30.0;
            std::string label;
            for (const char letter : lines[column])
                label += letter == '&' ? "&amp;" : letter == '<' ? "&lt;" : letter == '>' ? "&gt;" : letter == '"' ? "&quot;" : std::string(1, letter);
            svg << "<text x=\"" << kLeft << "\" y=\"" << top + 10.0 << "\" fill=\"#333333\">" << label << "</text>\n";
            svg << "<rect x=\"" << kLeft << "\" y=\"" << top + 14.0 << "\" width=\"" << kWidth - kLeft - kRight << "\" height=\"" << plotHeight
                << "\" fill=\"none\" stroke=\"#cccccc\"/>\n";
            if (!std::isfinite(low))
            {
                svg << "<text x=\"" << kLeft + 8.0 << "\" y=\"" << top + 14.0 + plotHeight / 2.0 << "\" fill=\"#999999\">no numbers</text>\n";
                continue;
            }
            const double span = high > low ? high - low : 1.0;
            svg << "<text x=\"" << kLeft - 6.0 << "\" y=\"" << top + 24.0 << "\" text-anchor=\"end\" fill=\"#666666\">" << high << "</text>\n";
            svg << "<text x=\"" << kLeft - 6.0 << "\" y=\"" << top + 14.0 + plotHeight << "\" text-anchor=\"end\" fill=\"#666666\">" << low << "</text>\n";
            svg << "<polyline fill=\"none\" stroke=\"#2f6fdf\" stroke-width=\"1.5\" points=\"";
            for (const auto& [time, values] : samples)
            {
                if (column >= values.size() || std::isnan(values[column]))
                    continue;
                const double x = kLeft + (kWidth - kLeft - kRight) * static_cast<double>(time) / static_cast<double>(lastTime);
                const double y = top + 14.0 + plotHeight - plotHeight * (values[column] - low) / span;
                svg << x << "," << y << " ";
            }
            svg << "\"/>\n";
        }
        svg << "<text x=\"" << kWidth - kRight << "\" y=\"" << height - 4.0 << "\" text-anchor=\"end\" fill=\"#666666\">"
            << static_cast<double>(lastTime) / 1000.0 << " s</text>\n</svg>\n";
        return svg.str();
    }

    bool AxisTrace::Write(const std::filesystem::path& csvFile, const std::filesystem::path& svgFile)
    {
        std::scoped_lock lock(m_mutex);
        if (m_samples.empty())
            return false;
        std::ofstream csv(csvFile, std::ios::binary);
        csv << "ms";
        for (const std::string& line : m_lines)
        {
            std::string quoted = line;
            for (std::size_t at = quoted.find('"'); at != std::string::npos; at = quoted.find('"', at + 2))
                quoted.insert(at, "\"");
            csv << ",\"" << quoted << "\"";
        }
        csv << "\n";
        for (const auto& [time, values] : m_samples)
        {
            csv << time;
            for (const double value : values)
            {
                csv << ",";
                if (!std::isnan(value))
                    csv << value;
            }
            csv << "\n";
        }
        std::ofstream(svgFile, std::ios::binary) << TraceToSvg(m_lines, m_samples);
        return static_cast<bool>(csv);
    }
}
