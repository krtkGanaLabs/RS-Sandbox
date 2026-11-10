#pragma once

// APACE's log, read by time stamp: every line written since a moment, lines without a stamp kept with the one above.

#include "ApaceLink.h"

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    struct LogLine
    {
        std::string time;     // as written
        std::string level;    // with BenchSettings::Log::line: its groups 2, 3 and 4
        std::string source;
        std::string text;
        std::string raw;      // the whole line, continuation lines included
    };

    // "10.11.2026 01:30:05,25" and "2026-11-10T01:30:05.25" both become "2026-11-10 01:30:05.25", which sorts as time does.
    std::string NormalizeStamp(const std::string& stamp);

    // The lines stamped at or after `since` (LocalStamp()); compared to the precision both sides have.
    std::vector<LogLine> ReadLogSince(const std::filesystem::path& file, const std::string& since, const BenchSettings::Log& format);

    std::string LogText(const std::vector<LogLine>& lines);
}
