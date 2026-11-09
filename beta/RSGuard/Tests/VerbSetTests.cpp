// RS Guard tooling: the verb files, the generated table, drift against APACE sources, the export.

#include "VerbSets.h"

#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

using namespace redsquirrel::guard::tools;

namespace
{
    const std::filesystem::path SourceDir = RSGUARD_SOURCE_DIR;

    std::string ReadAll(const std::filesystem::path& file)
    {
        std::ifstream      stream(file, std::ios::binary);
        std::ostringstream text;
        text << stream.rdbuf();
        return text.str();
    }

    std::filesystem::path CopyVerbsTo(const char* name)
    {
        const auto folder = std::filesystem::temp_directory_path() / name;
        std::filesystem::remove_all(folder);
        std::filesystem::copy(SourceDir / "verbs", folder);
        return folder;
    }
}

TEST(VerbSets, CheckedInTableMatchesTheVerbFiles)
{
    const VerbTableData data = LoadVerbFolder(SourceDir / "verbs");
    ASSERT_TRUE(data.errors.empty()) << data.errors.front();
    EXPECT_EQ(GenerateInl(data), ReadAll(SourceDir / "RSGuard" / "RSGuardVerbTable.inl"))
        << "run: rsguard gen verbs RSGuard/RSGuardVerbTable.inl";
}

TEST(VerbSets, LocalMayOnlyTighten)
{
    const auto folder = CopyVerbsTo("rsguard_local_ok");
    std::ofstream(folder / "local.json") << R"({ "set": "local", "groups": {
        "site": { "class": "refuse", "verbs": ["visu.shot", "axes.cmd PwrOff"] } } })";
    const VerbTableData data = LoadVerbFolder(folder);
    ASSERT_TRUE(data.errors.empty());
    for (const VerbRow& row : data.verbs)
    {
        if (row.name == "visu.shot")
        {
            EXPECT_EQ(row.verbClass, "refuse");
            EXPECT_TRUE(row.tightenedLocally);
        }
    }
    for (const AxisCommandRow& row : data.axisCommands)
    {
        if (row.name == "PwrOff")
        {
            EXPECT_EQ(row.verbClass, "refuse");
        }
    }

    std::ofstream(folder / "local.json") << R"({ "set": "local", "groups": {
        "loosen": { "class": "read", "verbs": ["axes.move"] },
        "invent": { "class": "ask", "verbs": ["brand.new"] } } })";
    const VerbTableData rejected = LoadVerbFolder(folder);
    EXPECT_EQ(rejected.errors.size(), 2u);
}

TEST(VerbSets, DuplicatesAndUnknownClassesAreErrors)
{
    const auto folder = CopyVerbsTo("rsguard_bad");
    std::ofstream(folder / "local.json") << R"({ "set": "local", "groups": {} })";
    std::ofstream(folder / "base.json") << R"({ "set": "base", "groups": {
        "a": { "class": "read", "verbs": ["ping", "ping"] },
        "b": { "class": "maybe", "verbs": ["help"] } } })";
    EXPECT_EQ(LoadVerbFolder(folder).errors.size(), 2u);
}

TEST(VerbSets, SyncFindsNewAndGoneDomainVerbs)
{
    const VerbTableData data = LoadVerbFolder(SourceDir / "verbs");
    std::string source = ReadAll(SourceDir / "Tests" / "data" / "RemoteControlDomain_sample.cpp");

    const DriftReport report = CompareSet(data, "domain", ScanDomainVerbs(source));
    EXPECT_EQ(report.added, std::vector<std::string>{ "io.set" });
    EXPECT_EQ(report.removed, std::vector<std::string>{ "visu.solo" });
    EXPECT_NE(FormatDrift("Domain", report).find("refused until it is classified"), std::string::npos);
}

TEST(VerbSets, SyncReadsCoreAndAxisSources)
{
    const VerbTableData data = LoadVerbFolder(SourceDir / "verbs");
    const std::string   core = R"(if (verb == "ping") {} else if (verb == "click") {} else if (verb == "nudge") {})";
    const DriftReport   coreReport = CompareSet(data, "base", ScanCoreVerbs(core));
    EXPECT_EQ(coreReport.added, std::vector<std::string>{ "nudge" });
    EXPECT_FALSE(coreReport.removed.empty()) << "a partial source shows the rest as gone";

    const std::string axis = R"({ "Stop", Cmd::Stop }, { "StartAbs", Cmd::Abs }, { "StartJog", Cmd::Jog })";
    const DriftReport axisReport = CompareSet(data, "axis", ScanAxisCommands(axis));
    EXPECT_EQ(axisReport.added, std::vector<std::string>{ "StartJog" });
}

TEST(VerbSets, ExportGivesRedSquirrelTheSameTable)
{
    const VerbTableData  data     = LoadVerbFolder(SourceDir / "verbs");
    const nlohmann::json exported = nlohmann::json::parse(ExportForRedSquirrel(data));

    EXPECT_EQ(exported["format"], "rsguard-verbs/1");
    EXPECT_EQ(exported["generatedFrom"], data.sourceHash);
    EXPECT_EQ(exported["verbs"]["axes.cmd"]["axisCommand"], true);
    EXPECT_EQ(exported["axisCommands"]["BrakeRel"], "ask");

    const auto& readOnly = exported["readOnly"];
    EXPECT_NE(std::find(readOnly.begin(), readOnly.end(), "axes.list"), readOnly.end());
    EXPECT_EQ(std::find(readOnly.begin(), readOnly.end(), "click"), readOnly.end());
    EXPECT_EQ(std::find(readOnly.begin(), readOnly.end(), "hello"), readOnly.end()) << "proposed verbs stay out";
}
