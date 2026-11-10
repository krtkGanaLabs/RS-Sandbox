#pragma once

// The APACE processes that exist: read from their files (the catalog) and from what APACE lists now.
// Only a process found here runs; nothing creates, imports, edits or deletes one.

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel::testbench
{
    struct ApaceProcess
    {
        std::string name;
        std::filesystem::path file;
        std::size_t nodes = 0;
        std::string description;
    };

    // Every process file in the folder (and one level below). ProcessCatalog.cpp is the only file that knows their format.
    std::vector<ApaceProcess> LoadProcessCatalog(const std::filesystem::path& folder, std::vector<std::string>& problems);

    // The names in APACE's answer to the list line (processes.listLine).
    std::vector<std::string> ParseProcessList(const std::string& reply);
}
