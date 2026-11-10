#include "ApaceLog.h"

#include <fstream>
#include <regex>
#include <sstream>

namespace redsquirrel::testbench
{
    std::string NormalizeStamp(const std::string& stamp)
    {
        std::string text = stamp;
        // dd.mm.yyyy first: turned round so the year leads.
        if (text.size() >= 10 && text[2] == '.' && text[5] == '.')
            text = text.substr(6, 4) + "-" + text.substr(3, 2) + "-" + text.substr(0, 2) + text.substr(10);
        for (char& letter : text)
        {
            if (letter == 'T')
                letter = ' ';
            else if (letter == ',')
                letter = '.';
        }
        return text;
    }

    std::vector<LogLine> ReadLogSince(const std::filesystem::path& file, const std::string& since, const BenchSettings::Log& format)
    {
        std::vector<LogLine> lines;
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
            return lines;
        std::regex stampPattern;
        std::regex linePattern;
        try
        {
            stampPattern = std::regex(format.timestamp);
            if (!format.line.empty())
                linePattern = std::regex(format.line);
        }
        catch (const std::regex_error&)
        {
            return lines;
        }
        const std::string from = NormalizeStamp(since);
        bool keeping = false;
        for (std::string text; std::getline(stream, text);)
        {
            if (!text.empty() && text.back() == '\r')
                text.pop_back();
            std::smatch stamp;
            if (!std::regex_search(text, stamp, stampPattern) || stamp.position(0) != 0)
            {
                if (keeping && !lines.empty())
                    lines.back().raw += "\n" + text;   // a stack trace or a wrapped message: part of the line above
                continue;
            }
            const std::string when = NormalizeStamp(stamp.size() > 1 ? stamp[1].str() : stamp[0].str());
            const std::size_t common = std::min(when.size(), from.size());
            keeping = when.compare(0, common, from, 0, common) >= 0;
            if (!keeping)
                continue;
            LogLine line;
            line.time = stamp.size() > 1 ? stamp[1].str() : stamp[0].str();
            line.raw  = text;
            line.text = text.substr(static_cast<std::size_t>(stamp.length(0)));
            std::smatch parts;
            if (!format.line.empty() && std::regex_search(text, parts, linePattern))
            {
                line.level  = parts.size() > 2 ? parts[2].str() : "";
                line.source = parts.size() > 3 ? parts[3].str() : "";
                line.text   = parts.size() > 4 ? parts[4].str() : line.text;
            }
            lines.push_back(std::move(line));
        }
        return lines;
    }

    std::string LogText(const std::vector<LogLine>& lines)
    {
        std::string text;
        for (const LogLine& line : lines)
            text += line.raw + "\n";
        return text;
    }
}
