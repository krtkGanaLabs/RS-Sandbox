#include "VerbSets.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>

namespace redsquirrel::guard::tools
{
    namespace
    {
        using nlohmann::json;

        const std::set<std::string> KnownClasses = { "read", "view", "sim_else_ask", "process_edit",
                                                     "ask", "motion", "stop", "refuse" };

        const std::map<std::string, std::string> ClassEnums = {
            { "read", "Read" },         { "view", "View" },     { "sim_else_ask", "SimElseAsk" },
            { "process_edit", "ProcessEdit" }, { "ask", "Ask" }, { "motion", "Motion" },
            { "stop", "Stop" },         { "refuse", "Refuse" },
        };

        const std::map<std::string, std::string> SetEnums = {
            { "base", "Base" }, { "domain", "Domain" }, { "axis", "Axis" }, { "local", "Local" },
        };

        std::string ReadFile(const std::filesystem::path& file, std::vector<std::string>& errors)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
            {
                errors.push_back("cannot read " + file.generic_string());
                return {};
            }
            std::ostringstream text;
            text << stream.rdbuf();
            return text.str();
        }

        std::uint64_t Fnv1a(std::uint64_t hash, const std::string& text)
        {
            for (const unsigned char letter : text)
            {
                hash ^= letter;
                hash *= 1099511628211ull;
            }
            return hash;
        }

        // Each verb is a name, or an object with a name and options.
        struct VerbItem
        {
            std::string name;
            json        options = json::object();
        };

        std::vector<std::pair<std::string, std::pair<std::string, VerbItem>>> ReadGroups(const json& document,
                                                                                         const std::string& fileName,
                                                                                         std::vector<std::string>& errors)
        {
            // (group, (class, item))
            std::vector<std::pair<std::string, std::pair<std::string, VerbItem>>> items;
            if (!document.contains("groups") || !document["groups"].is_object())
            {
                errors.push_back(fileName + ": no \"groups\" object");
                return items;
            }
            for (const auto& [groupName, group] : document["groups"].items())
            {
                const std::string groupClass = group.value("class", std::string());
                if (!group.contains("verbs") || !group["verbs"].is_array())
                {
                    errors.push_back(fileName + ": group " + groupName + " has no verbs list");
                    continue;
                }
                for (const json& verb : group["verbs"])
                {
                    VerbItem item;
                    if (verb.is_string())
                    {
                        item.name = verb.get<std::string>();
                    }
                    else if (verb.is_object() && verb.contains("name"))
                    {
                        item.name    = verb["name"].get<std::string>();
                        item.options = verb;
                    }
                    else
                    {
                        errors.push_back(fileName + ": group " + groupName + " has a verb without a name");
                        continue;
                    }
                    const std::string verbClass = item.options.value("class", groupClass);
                    if (!KnownClasses.contains(verbClass))
                    {
                        errors.push_back(fileName + ": " + item.name + " has unknown class \"" + verbClass + "\"");
                        continue;
                    }
                    items.push_back({ groupName, { verbClass, std::move(item) } });
                }
            }
            return items;
        }

        json ParseJson(const std::string& text, const std::string& fileName, std::vector<std::string>& errors)
        {
            try
            {
                return json::parse(text);
            }
            catch (const json::parse_error& error)
            {
                errors.push_back(fileName + ": " + error.what());
                return json::object();
            }
        }

        std::string CppString(const std::string& text)
        {
            std::string quoted = "\"";
            for (const char letter : text)
            {
                if (letter == '"' || letter == '\\')
                {
                    quoted += '\\';
                }
                quoted += letter;
            }
            return (quoted + "\"");
        }

        std::set<std::string> ScanWithPattern(const std::string& text, const std::regex& pattern)
        {
            std::set<std::string> found;
            for (auto match = std::sregex_iterator(text.begin(), text.end(), pattern); match != std::sregex_iterator();
                 ++match)
            {
                found.insert((*match)[1].str());
            }
            return found;
        }
    }

    VerbTableData LoadVerbFolder(const std::filesystem::path& folder)
    {
        VerbTableData data;
        std::uint64_t hash = 1469598103934665603ull;

        std::map<std::string, std::size_t> verbIndex;
        for (const auto& [fileName, setName] : { std::pair<std::string, std::string>{ "base.json", "base" },
                                                 { "apace-domain.json", "domain" } })
        {
            const std::string text = ReadFile(folder / fileName, data.errors);
            hash                   = Fnv1a(hash, text);
            const json document    = ParseJson(text, fileName, data.errors);
            for (auto& [group, classAndItem] : ReadGroups(document, fileName, data.errors))
            {
                const auto& [verbClass, item] = classAndItem;
                if (verbIndex.contains(item.name))
                {
                    data.errors.push_back(fileName + ": " + item.name + " is listed twice");
                    continue;
                }
                VerbRow row;
                row.name          = item.name;
                row.set           = setName;
                row.group         = group;
                row.verbClass     = verbClass;
                row.checksPaths   = item.options.value("paths", false);
                row.isAxisCommand = item.options.value("axisCommand", false);
                row.namesAxis     = item.options.value("axisTarget", false) || row.isAxisCommand;
                row.isProposed    = item.options.value("proposed", false);
                if (item.options.contains("args"))
                {
                    for (const auto& [firstArg, argClass] : item.options["args"].items())
                    {
                        const std::string argClassName = argClass.get<std::string>();
                        if (!KnownClasses.contains(argClassName))
                        {
                            data.errors.push_back(fileName + ": " + item.name + " argument rule has unknown class");
                            continue;
                        }
                        row.argRules.emplace_back(firstArg, argClassName);
                    }
                    if (row.argRules.size() > 2)
                    {
                        data.errors.push_back(fileName + ": " + item.name + " has more than two argument rules");
                    }
                }
                verbIndex[row.name] = data.verbs.size();
                data.verbs.push_back(std::move(row));
            }
        }

        std::map<std::string, std::size_t> axisIndex;
        {
            const std::string text = ReadFile(folder / "axis-commands.json", data.errors);
            hash                   = Fnv1a(hash, text);
            const json document    = ParseJson(text, "axis-commands.json", data.errors);
            for (auto& [group, classAndItem] : ReadGroups(document, "axis-commands.json", data.errors))
            {
                const auto& [verbClass, item] = classAndItem;
                if (axisIndex.contains(item.name))
                {
                    data.errors.push_back("axis-commands.json: " + item.name + " is listed twice");
                    continue;
                }
                axisIndex[item.name] = data.axisCommands.size();
                data.axisCommands.push_back({ item.name, group, verbClass, false });
            }
        }

        // Local: only ever tighter. A verb or "axes.cmd <Command>" may become ask or refuse.
        {
            const std::string text = ReadFile(folder / "local.json", data.errors);
            hash                   = Fnv1a(hash, text);
            const json document    = ParseJson(text, "local.json", data.errors);
            for (auto& [group, classAndItem] : ReadGroups(document, "local.json", data.errors))
            {
                const auto& [verbClass, item] = classAndItem;
                if (verbClass != "ask" && verbClass != "refuse")
                {
                    data.errors.push_back("local.json: " + item.name + " may only become ask or refuse");
                    continue;
                }
                const std::string axisPrefix = "axes.cmd ";
                if (item.name.rfind(axisPrefix, 0) == 0)
                {
                    const auto found = axisIndex.find(item.name.substr(axisPrefix.size()));
                    if (found == axisIndex.end())
                    {
                        data.errors.push_back("local.json: unknown axis command in " + item.name);
                        continue;
                    }
                    AxisCommandRow& row = data.axisCommands[found->second];
                    if (row.verbClass != "refuse")
                    {
                        row.verbClass        = verbClass;
                        row.tightenedLocally = true;
                    }
                    continue;
                }
                const auto found = verbIndex.find(item.name);
                if (found == verbIndex.end())
                {
                    data.errors.push_back("local.json: " + item.name +
                                          " is not a known verb (new verbs go into base or domain)");
                    continue;
                }
                VerbRow& row = data.verbs[found->second];
                if (row.verbClass != "refuse")
                {
                    row.verbClass        = verbClass;
                    row.tightenedLocally = true;
                    row.argRules.clear(); // an argument rule must not loosen it again
                }
            }
        }

        char hashText[17];
        std::snprintf(hashText, sizeof(hashText), "%016llx", static_cast<unsigned long long>(hash));
        data.sourceHash = hashText;
        return data;
    }

    std::string GenerateInl(const VerbTableData& data)
    {
        std::ostringstream out;
        out << "// Generated by `rsguard gen` from verbs/*.json. Do not edit; change the JSON and regenerate.\n";
        out << "// clang-format off\n";
        out << "constexpr const char* GeneratedFrom = " << CppString(data.sourceHash) << ";\n\n";
        out << "constexpr VerbEntry GeneratedVerbs[] = {\n";
        for (const VerbRow& row : data.verbs)
        {
            out << "    { " << CppString(row.name) << ", VerbSet::" << SetEnums.at(row.set)
                << ", VerbClass::" << ClassEnums.at(row.verbClass) << ", " << std::boolalpha << row.checksPaths
                << ", " << row.isAxisCommand << ", " << row.namesAxis << ", " << row.isProposed << ", "
                << row.tightenedLocally << ", { ";
            for (std::size_t index = 0; index < 2; ++index)
            {
                if (index < row.argRules.size())
                {
                    out << "{ " << CppString(row.argRules[index].first) << ", VerbClass::"
                        << ClassEnums.at(row.argRules[index].second) << " }";
                }
                else
                {
                    out << "{}";
                }
                out << (index == 0 ? ", " : " ");
            }
            out << "} }, // " << row.group << "\n";
        }
        out << "};\n\n";
        out << "constexpr AxisCommandEntry GeneratedAxisCommands[] = {\n";
        for (const AxisCommandRow& row : data.axisCommands)
        {
            out << "    { " << CppString(row.name) << ", VerbClass::" << ClassEnums.at(row.verbClass) << ", "
                << std::boolalpha << row.tightenedLocally << " }, // " << row.group << "\n";
        }
        out << "};\n";
        out << "// clang-format on\n";
        return out.str();
    }

    std::set<std::string> ScanDomainVerbs(const std::string& sourceText)
    {
        static const std::regex pattern(R"re(RegisterVerb\s*\(\s*"([A-Za-z0-9_.]+)")re");
        return ScanWithPattern(sourceText, pattern);
    }

    std::set<std::string> ScanCoreVerbs(const std::string& sourceText)
    {
        // Covers `verb == "click"` comparisons and `{ "click", handler }` tables.
        static const std::regex comparison(R"re((?:verb|cmd|name|command)\s*==\s*"([a-z_]+)")re");
        static const std::regex tableEntry(R"re(\{\s*"([a-z_]+)"\s*,\s*&?\s*[A-Za-z_])re");
        std::set<std::string> found = ScanWithPattern(sourceText, comparison);
        found.merge(ScanWithPattern(sourceText, tableEntry));
        return found;
    }

    std::set<std::string> ScanAxisCommands(const std::string& sourceText)
    {
        static const std::regex pattern(R"re("((?:Start|Pwr|Brake)[A-Za-z]*|Stop|Abort|Commutate|ResetController|ClearError)")re");
        return ScanWithPattern(sourceText, pattern);
    }

    DriftReport CompareSet(const VerbTableData& data, const std::string& set, const std::set<std::string>& found)
    {
        std::set<std::string> known;
        std::set<std::string> proposed;
        if (set == "axis")
        {
            for (const AxisCommandRow& row : data.axisCommands)
            {
                known.insert(row.name);
            }
        }
        else
        {
            for (const VerbRow& row : data.verbs)
            {
                if (row.set == set)
                {
                    (row.isProposed ? proposed : known).insert(row.name);
                }
            }
        }

        DriftReport report;
        std::set_difference(found.begin(), found.end(), known.begin(), known.end(), std::back_inserter(report.added));
        std::erase_if(report.added, [&](const std::string& name) { return proposed.contains(name); });
        std::set_difference(known.begin(), known.end(), found.begin(), found.end(), std::back_inserter(report.removed));
        return report;
    }

    std::string FormatDrift(const std::string& title, const DriftReport& report)
    {
        std::ostringstream out;
        out << "## " << title << "\n";
        if (report.Clean())
        {
            out << "In step with the table.\n";
            return out.str();
        }
        for (const std::string& name : report.added)
        {
            out << "- new: `" << name << "` (refused until it is classified in the verb files)\n";
        }
        for (const std::string& name : report.removed)
        {
            out << "- gone: `" << name << "` (remove it from the verb files)\n";
        }
        return out.str();
    }

    std::string ExportForRedSquirrel(const VerbTableData& data)
    {
        json document;
        document["format"]     = "rsguard-verbs/1";
        document["generatedFrom"] = data.sourceHash;
        document["note"]       = "Generated by `rsguard export` from beta/RSGuard/verbs. Do not edit.";
        json verbs             = json::object();
        for (const VerbRow& row : data.verbs)
        {
            json entry = { { "class", row.verbClass }, { "set", row.set }, { "group", row.group } };
            if (row.checksPaths)
            {
                entry["paths"] = true;
            }
            if (row.isAxisCommand)
            {
                entry["axisCommand"] = true;
            }
            if (row.isProposed)
            {
                entry["proposed"] = true;
            }
            if (!row.argRules.empty())
            {
                for (const auto& [firstArg, argClass] : row.argRules)
                {
                    entry["args"][firstArg] = argClass;
                }
            }
            verbs[row.name] = entry;
        }
        json axisCommands = json::object();
        for (const AxisCommandRow& row : data.axisCommands)
        {
            axisCommands[row.name] = row.verbClass;
        }
        document["verbs"]        = verbs;
        document["axisCommands"] = axisCommands;

        // What RedSquirrel's own MCP client may send without asking anyone.
        json readOnly = json::array();
        for (const VerbRow& row : data.verbs)
        {
            if (row.verbClass == "read" && !row.isProposed)
            {
                readOnly.push_back(row.name);
            }
        }
        document["readOnly"] = readOnly;
        return (document.dump(2) + "\n");
    }
}
