// rsguard: keeps RS Guard's verb table in step with APACE and RedSquirrel. Build-time tool.
//
//   rsguard gen     <verbs folder> <out .inl>            write the compiled table
//   rsguard verify  <verbs folder> <.inl>                exit 1 when the .inl is stale
//   rsguard sync    <verbs folder> [--core RemoteControl.cpp] [--domain RemoteControlDomain.cpp]
//                                  [--axis AxisCommandTextAdapter.cpp]   report new and gone verbs, exit 1 on drift
//   rsguard export  <verbs folder> <out .json>           table for RedSquirrel (integration/apace/rsguard-verbs.json)
//   rsguard check   "<line>" [--client name] [--sim] [--armed] [--running]   try the compiled rules

#include "RSGuard/RSGuard.h"
#include "VerbSets.h"

#include <fstream>
#include <iostream>
#include <sstream>

using namespace redsquirrel::guard;

namespace
{
    std::string ReadAll(const std::filesystem::path& file)
    {
        std::ifstream      stream(file, std::ios::binary);
        std::ostringstream text;
        text << stream.rdbuf();
        return text.str();
    }

    bool WriteAll(const std::filesystem::path& file, const std::string& text)
    {
        std::ofstream stream(file, std::ios::binary);
        stream << text;
        return static_cast<bool>(stream);
    }

    tools::VerbTableData LoadOrReport(const std::filesystem::path& folder, bool& isValid)
    {
        tools::VerbTableData data = tools::LoadVerbFolder(folder);
        for (const std::string& error : data.errors)
        {
            std::cerr << "error: " << error << "\n";
        }
        isValid = data.errors.empty();
        return data;
    }

    int Usage()
    {
        std::cerr << "usage: rsguard gen|verify|sync|export|check ... (see the top of rsguard_main.cpp)\n";
        return 2;
    }
}

int main(int argumentCount, char** arguments)
{
    if (argumentCount < 3)
    {
        return Usage();
    }
    const std::string command = arguments[1];

    if (command == "check")
    {
        MachineState state;
        std::string  client;
        for (int index = 3; index < argumentCount; ++index)
        {
            const std::string option = arguments[index];
            if (option == "--client" && index + 1 < argumentCount)
            {
                client = arguments[++index];
            }
            state.globalSimulation |= (option == "--sim");
            state.armed |= (option == "--armed");
            state.executionActive |= (option == "--running");
        }
        const Decision decision = Evaluate(client, arguments[2], state);
        std::cout << VerdictName(decision.ruleVerdict) << "  [" << ClassName(decision.verbClass) << "]  "
                  << decision.reason << "\n";
        return 0;
    }

    bool                       isValid = false;
    const std::filesystem::path folder = arguments[2];
    const tools::VerbTableData data    = LoadOrReport(folder, isValid);
    if (!isValid)
    {
        return 1;
    }

    if (command == "gen" && argumentCount >= 4)
    {
        return WriteAll(arguments[3], tools::GenerateInl(data)) ? 0 : 1;
    }
    if (command == "verify" && argumentCount >= 4)
    {
        if (ReadAll(arguments[3]) != tools::GenerateInl(data))
        {
            std::cerr << "RSGuardVerbTable.inl is stale: run rsguard gen\n";
            return 1;
        }
        return 0;
    }
    if (command == "export" && argumentCount >= 4)
    {
        return WriteAll(arguments[3], tools::ExportForRedSquirrel(data)) ? 0 : 1;
    }
    if (command == "sync")
    {
        bool drift = false;
        for (int index = 3; index + 1 < argumentCount; index += 2)
        {
            const std::string option = arguments[index];
            const std::string text   = ReadAll(arguments[index + 1]);
            tools::DriftReport report;
            if (option == "--core")
            {
                report = tools::CompareSet(data, "base", tools::ScanCoreVerbs(text));
                std::cout << tools::FormatDrift("Core verbs (base.json)", report);
            }
            else if (option == "--domain")
            {
                report = tools::CompareSet(data, "domain", tools::ScanDomainVerbs(text));
                std::cout << tools::FormatDrift("Domain verbs (apace-domain.json)", report);
            }
            else if (option == "--axis")
            {
                report = tools::CompareSet(data, "axis", tools::ScanAxisCommands(text));
                std::cout << tools::FormatDrift("Axis commands (axis-commands.json)", report);
            }
            else
            {
                return Usage();
            }
            drift |= !report.Clean();
        }
        return drift ? 1 : 0;
    }
    return Usage();
}
