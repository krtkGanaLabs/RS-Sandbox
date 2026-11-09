#pragma once

// RS Guard tooling: load the verb sets, generate the compiled table, compare with APACE's sources,
// and export the table for RedSquirrel. Build-time only; never linked into APACE.

#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace redsquirrel::guard::tools
{
    struct VerbRow
    {
        std::string name;
        std::string set;   // base, domain, local
        std::string group;
        std::string verbClass;
        bool        checksPaths      = false;
        bool        isAxisCommand    = false;
        bool        namesAxis        = false;
        bool        isProposed       = false;
        bool        tightenedLocally = false;
        std::vector<std::pair<std::string, std::string>> argRules; // first argument -> class
    };

    struct AxisCommandRow
    {
        std::string name;
        std::string group;
        std::string verbClass;
        bool        tightenedLocally = false;
    };

    struct VerbTableData
    {
        std::vector<VerbRow>        verbs;
        std::vector<AxisCommandRow> axisCommands;
        std::string                 sourceHash;
        std::vector<std::string>    errors; // a table with errors must not be generated
    };

    // Reads base.json, apace-domain.json, axis-commands.json and local.json from the folder.
    VerbTableData LoadVerbFolder(const std::filesystem::path& folder);

    // The C++ table that RSGuardVerbTable.cpp includes.
    std::string GenerateInl(const VerbTableData& data);

    // Names found in APACE sources.
    std::set<std::string> ScanDomainVerbs(const std::string& sourceText);   // ApaceRemoteControlRegisterVerb("x", ...)
    std::set<std::string> ScanCoreVerbs(const std::string& sourceText);     // verb == "x" / {"x", ...}
    std::set<std::string> ScanAxisCommands(const std::string& sourceText);  // "StartAbs", "Stop", ...

    struct DriftReport
    {
        std::vector<std::string> added;   // in the source, not in the table: refused until classified
        std::vector<std::string> removed; // in the table, not in the source
        bool                     Clean() const { return added.empty() && removed.empty(); }
    };

    // Compares one set of the table (base, domain or axis) with names found in a source.
    DriftReport CompareSet(const VerbTableData& data, const std::string& set, const std::set<std::string>& found);

    // Markdown for a pull request or the console.
    std::string FormatDrift(const std::string& title, const DriftReport& report);

    // The whole table as JSON for RedSquirrel (integration/apace/rsguard-verbs.json).
    std::string ExportForRedSquirrel(const VerbTableData& data);
}
