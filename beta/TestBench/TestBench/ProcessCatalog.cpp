#include "ProcessCatalog.h"

// A STAND-IN PARSER until a real process file is at hand. Replace the bodies below for the real format; nothing else
// in TestBench reads process files. What it assumes now:
//   - a process file is an .xml file; its name is the first Name="..." attribute, or else the file's stem;
//   - its nodes are the elements whose tag starts with <Node;
//   - a Description="..." attribute, when there is one, is shown in the catalog;
//   - the list line answers one name per line (or names separated by commas), a leading "ok" line aside.

#include <fstream>
#include <regex>
#include <set>
#include <sstream>

namespace redsquirrel::testbench
{
    namespace
    {
        std::string Attribute(const std::string& text, const char* name)
        {
            const std::regex pattern(std::string("\\b") + name + "\\s*=\\s*\"([^\"]*)\"");
            std::smatch found;
            return (std::regex_search(text, found, pattern) ? found[1].str() : std::string());
        }

        std::string Trim(const std::string& text)
        {
            const std::size_t first = text.find_first_not_of(" \t\r\n\"");
            const std::size_t last = text.find_last_not_of(" \t\r\n\"");
            return (first == std::string::npos ? std::string() : text.substr(first, last - first + 1));
        }
    }

    std::vector<ApaceProcess> LoadProcessCatalog(const std::filesystem::path& folder, std::vector<std::string>& problems)
    {
        std::vector<ApaceProcess> processes;
        std::error_code error;
        if (folder.empty() || !std::filesystem::is_directory(folder, error))
        {
            if (!folder.empty())
                problems.push_back("no process folder " + folder.string());
            return processes;
        }
        std::set<std::string> names;
        auto entries = std::filesystem::recursive_directory_iterator(folder, std::filesystem::directory_options::skip_permission_denied, error);
        for (auto entry = std::filesystem::begin(entries); entry != std::filesystem::end(entries); entry.increment(error))
        {
            if (error)
                break;
            if (entry.depth() > 1)
            {
                entry.disable_recursion_pending();
                continue;
            }
            if (!entry->is_regular_file(error) || entry->path().extension() != ".xml")
                continue;
            std::ifstream stream(entry->path(), std::ios::binary);
            std::ostringstream text;
            text << stream.rdbuf();
            const std::string content = text.str();
            ApaceProcess process;
            process.file = entry->path();
            process.name = Attribute(content, "Name");
            if (process.name.empty())
                process.name = entry->path().stem().string();
            process.description = Attribute(content, "Description");
            for (std::size_t at = content.find("<Node"); at != std::string::npos; at = content.find("<Node", at + 5))
                ++process.nodes;
            if (!names.insert(process.name).second)
            {
                problems.push_back("two process files are called \"" + process.name + "\"; " + entry->path().string() + " is left out");
                continue;
            }
            processes.push_back(std::move(process));
        }
        return processes;
    }

    std::vector<std::string> ParseProcessList(const std::string& reply)
    {
        std::vector<std::string> names;
        std::istringstream lines(reply);
        for (std::string line; std::getline(lines, line);)
        {
            std::istringstream parts(line);
            for (std::string part; std::getline(parts, part, ',');)
            {
                const std::string name = Trim(part);
                if (!name.empty() && name != "ok" && name != "<<END>>")
                    names.push_back(name);
            }
        }
        return names;
    }
}
