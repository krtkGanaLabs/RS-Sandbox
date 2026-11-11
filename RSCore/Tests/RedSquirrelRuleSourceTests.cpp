#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelPrContextCommands.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelStaticChecks.h"

using namespace redsquirrel;

namespace
{
	// An invented team file: one built-in check with its source, one rule of the team's own.
	const char* kCitedRules = R"({ "rules": [
		{ "id": "goto", "source": { "doc": "Example style guide", "section": "3.2", "url": "https://wiki.example.invalid/style#3.2" } },
		{ "id": "no-printf", "kind": "pattern", "pattern": "\\bprintf\\s*\\(", "files": "**/*.cpp", "message": "Use the logger.",
		  "source": "Example logging page" } ] })";

	const char* kGotoSource = "void Run()\n{\nagain:\n\tprintf(\"x\");\n\tgoto again;\n}\n";

	const StaticFinding* FindingOf(const std::vector<StaticFinding>& findings, const std::string& check)
	{
		const auto found = std::find_if(findings.begin(), findings.end(), [&](const StaticFinding& finding) { return finding.check == check; });
		return (found != findings.end() ? &*found : nullptr);
	}
}

TEST(RuleSource, ARuleNamesItsSourceAndTheFindingCarriesIt)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kCitedRules, RuleSource::Team));
	ASSERT_TRUE(set.notes.empty()) << set.notes.front();
	EXPECT_EQ(set.Find("goto")->citation.Label(), "Example style guide \xC2\xA7" "3.2");
	EXPECT_EQ(set.Find("no-printf")->citation.doc, "Example logging page");   // a plain string is the doc
	const std::vector<StaticFinding> findings = CheckSource("src/a.cpp", kGotoSource, set.ChecksUpTo(1), &set);
	const StaticFinding* jump = FindingOf(findings, "goto");
	ASSERT_NE(jump, nullptr);
	EXPECT_EQ(jump->citation.section, "3.2");
	EXPECT_EQ(jump->citation.url, "https://wiki.example.invalid/style#3.2");
	ASSERT_NE(FindingOf(findings, "no-printf"), nullptr);
	EXPECT_EQ(FindingOf(findings, "no-printf")->citation.Label(), "Example logging page");
	// Without rules nothing is cited, as before.
	for (const StaticFinding& finding : CheckSource("src/a.cpp", kGotoSource, StaticChecksUpTo(1)))
		EXPECT_TRUE(finding.citation.Empty());
}

TEST(RuleSource, ASourceWithoutADocIsRefusedAndTheSourceSurvivesSaving)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "goto", "source": { "section": "1" } } ] })", RuleSource::Team));
	ASSERT_FALSE(set.notes.empty());
	EXPECT_NE(set.notes.front().find("source needs a doc"), std::string::npos);
	EXPECT_TRUE(set.Find("goto")->citation.Empty());

	RuleSet cited = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(cited, kCitedRules, RuleSource::Team));
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rule_source_save";
	std::filesystem::remove_all(folder);
	std::string error;
	ASSERT_TRUE(SaveRulesFile(folder / "rules.json", cited.rules, error)) << error;
	std::ifstream stream(folder / "rules.json", std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	RuleSet again = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(again, text, RuleSource::Team));
	EXPECT_EQ(again.Find("goto")->citation.url, "https://wiki.example.invalid/style#3.2");
	EXPECT_EQ(again.Find("no-printf")->citation.doc, "Example logging page");
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("rules")), nlohmann::json::parse(text)).empty());
	stream.close();   // Windows cannot delete a file that is still open
	std::filesystem::remove_all(folder);
}

TEST(RuleSource, EveryReportCitesTheSource)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kCitedRules, RuleSource::Team));
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rule_source_reports";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "src");
	std::ofstream(folder / "src" / "a.cpp", std::ios::binary) << kGotoSource;
	StaticOptions options;
	options.rules = &set;
	StaticRun run = RunStaticChecks(folder.string(), { "src/a.cpp" }, options);
	run.scope = "Repository demo";
	ASSERT_EQ(run.citations.count("goto"), 1u);

	const std::string markdown = StaticReportMarkdown(run);
	EXPECT_NE(markdown.find("Source: [Example style guide \xC2\xA7" "3.2](https://wiki.example.invalid/style#3.2)"), std::string::npos);
	EXPECT_NE(markdown.find("Source: Example logging page"), std::string::npos);
	EXPECT_NE(StaticReportHtml(run).find("<a href=\"https://wiki.example.invalid/style#3.2\">"), std::string::npos);

	const nlohmann::json sarif = nlohmann::json::parse(StaticReportSarif(run));
	bool helpUri = false;
	for (const nlohmann::json& rule : sarif["runs"][0]["tool"]["driver"]["rules"])
		if (rule["id"] == "goto")
		{
			helpUri = rule.value("helpUri", std::string()) == "https://wiki.example.invalid/style#3.2";
			EXPECT_EQ(rule["properties"]["source"]["section"], "3.2");
		}
	EXPECT_TRUE(helpUri);
	bool resultCites = false;
	for (const nlohmann::json& result : sarif["runs"][0]["results"])
		resultCites = resultCites || (result["ruleId"] == "goto" && result["properties"]["source"] == "Example style guide \xC2\xA7" "3.2");
	EXPECT_TRUE(resultCites);

	const std::string json = StaticReportJson(run);
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("static-report")), nlohmann::json::parse(json)).empty());
	StaticRun back;
	ASSERT_TRUE(StaticRunFromJson(json, back));
	EXPECT_EQ(back.citations["goto"].url, "https://wiki.example.invalid/style#3.2");
	const StaticFinding* jump = FindingOf(back.findings, "goto");
	ASSERT_NE(jump, nullptr);
	EXPECT_EQ(jump->citation.doc, "Example style guide");
	std::filesystem::remove_all(folder);
}

TEST(RuleSource, ThePacketChecksCardCitesTheSource)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rule_source_card";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder / "src");
	std::ofstream(folder / "src" / "a.cpp", std::ios::binary) << kGotoSource;
	const std::string patch = "--- a/src/a.cpp\n+++ b/src/a.cpp\n@@ -0,0 +1,6 @@\n+void Run()\n+{\n+again:\n+\tprintf(\"x\");\n+\tgoto again;\n+}\n";
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, kCitedRules, RuleSource::Team));
	const std::string cited = ChecksMarkdown(folder, "story/1", 1, { { "src/a.cpp", patch } }, &set);
	EXPECT_NE(cited.find("Source: Example style guide \xC2\xA7" "3.2."), std::string::npos);
	EXPECT_NE(cited.find("Use the logger."), std::string::npos);
	// No rules file: the card is what it always was.
	const RuleSet defaults = DefaultRules();
	EXPECT_EQ(ChecksMarkdown(folder, "story/1", 1, { { "src/a.cpp", patch } }, &defaults), ChecksMarkdown(folder, "story/1", 1, { { "src/a.cpp", patch } }));
	EXPECT_EQ(ChecksMarkdown(folder, "story/1", 1, { { "src/a.cpp", patch } }).find("Source:"), std::string::npos);
	std::filesystem::remove_all(folder);
}
