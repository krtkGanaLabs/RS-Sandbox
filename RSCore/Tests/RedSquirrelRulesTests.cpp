#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelRules.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelStaticChecks.h"

using namespace redsquirrel;

namespace
{
	int Count(const std::vector<StaticFinding>& findings, const std::string& check)
	{
		return static_cast<int>(std::count_if(findings.begin(), findings.end(), [&](const StaticFinding& finding) { return finding.check == check; }));
	}

	const char* kLongish = "void Run()\n{\n\tint a = 1;\n\tint b = 2;\n\tint c = 3;\n}\n";

	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	std::string Has(const RuleSet& set, const std::string& fragment)
	{
		for (const std::string& note : set.notes)
			if (note.find(fragment) != std::string::npos)
				return note;
		return std::string();
	}
}

TEST(Rules, TheDefaultsAreTheCatalogueAndChangeNothing)
{
	const RuleSet defaults = DefaultRules();
	ASSERT_EQ(defaults.rules.size(), StaticCatalogue().size());
	// The catalogue minus the checks that ship switched off (naming-file: most repositories use lower-case file names).
	const auto catalogueOn = [](int level)
	{
		std::vector<std::string> ids = StaticChecksUpTo(level);
		ids.erase(std::remove(ids.begin(), ids.end(), std::string("naming-file")), ids.end());
		return ids;
	};
	EXPECT_EQ(defaults.ChecksUpTo(1), catalogueOn(1));
	EXPECT_EQ(defaults.ChecksUpTo(3), catalogueOn(3));
	EXPECT_EQ(defaults.LimitOf("long-function", -1), 80);
	EXPECT_EQ(defaults.LimitOf("large-file", -1), 1500);
	EXPECT_EQ(defaults.LimitOf("goto", 7), 7);   // no limit: the fallback
	const std::string source = "void Run(double speed)\n{\n\ttry { Move(); } catch (...) { }\n\tif (speed == 0.5) { Stop(); }\n}\n";
	const std::vector<StaticFinding> without = CheckSource("src/a.cpp", source, catalogueOn(3));
	const std::vector<StaticFinding> with = CheckSource("src/a.cpp", source, defaults.ChecksUpTo(3), &defaults);
	ASSERT_EQ(without.size(), with.size());
	for (std::size_t index = 0; index < with.size(); ++index)
	{
		EXPECT_EQ(without[index].check, with[index].check);
		EXPECT_EQ(without[index].line, with[index].line);
		EXPECT_TRUE(with[index].severity.empty());   // the catalogue's severity stands
	}
}

TEST(Rules, ALimitAndASeverityChangeWhatTheEngineFinds)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "long-function", "severity": "error", "options": { "limit": 4 } } ] })", RuleSource::Team));
	EXPECT_EQ(set.LimitOf("long-function", 0), 4);
	EXPECT_EQ(set.Find("long-function")->level, 1);   // left out: kept
	const std::vector<StaticFinding> findings = CheckSource("src/a.cpp", kLongish, set.ChecksUpTo(1), &set);
	ASSERT_EQ(Count(findings, "long-function"), 1);
	const auto longFunction = std::find_if(findings.begin(), findings.end(), [](const StaticFinding& finding) { return finding.check == "long-function"; });
	EXPECT_EQ(longFunction->severity, "error");
	EXPECT_EQ(FindingSeverity(*longFunction), "error");
	EXPECT_NE(longFunction->message.find("limit 4"), std::string::npos);
	EXPECT_EQ(Count(CheckSource("src/a.cpp", kLongish, StaticChecksUpTo(1)), "long-function"), 0);   // without rules: 80 lines
}

TEST(Rules, ADisabledRuleDoesNotRunAndTheLevelDecides)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "goto", "enabled": false }, { "id": "todo", "level": 0 } ] })", RuleSource::Team));
	const std::vector<std::string> checks = set.ChecksUpTo(0);
	EXPECT_TRUE(std::find(checks.begin(), checks.end(), "todo") != checks.end());   // moved up to Essentials
	const std::vector<std::string> everything = set.ChecksUpTo(3);
	EXPECT_TRUE(std::find(everything.begin(), everything.end(), "goto") == everything.end());
	StaticOptions options;
	options.rules = &set;
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_run";
	Write(folder / "a.cpp", "void F() { goto end; end:; } // TODO later\n");
	const StaticRun run = RunStaticChecks(folder.string(), { "a.cpp" }, options);   // empty checks: the rules' level 1
	EXPECT_EQ(Count(run.findings, "goto"), 0);
	EXPECT_EQ(Count(run.findings, "todo"), 1);
	std::filesystem::remove_all(folder);
}

TEST(Rules, PatternRulesMatchLinesInTheirFilesOnly)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "no-printf", "title": "No printf", "kind": "pattern", "level": 1,
		"severity": "error", "pattern": "\\bprintf\\s*\\(", "files": "src/**/*.cpp", "message": "Use the logger." } ] })", RuleSource::Team));
	ASSERT_NE(set.Find("no-printf"), nullptr);
	EXPECT_EQ(set.Find("no-printf")->source, RuleSource::Team);
	const std::string source = "void F()\n{\n\tprintf(\"x\");\n\tfprintf(stderr, \"y\");\n}\n";
	const std::vector<std::string> checks = set.ChecksUpTo(1);
	const std::vector<StaticFinding> hit = CheckSource("src/motion/a.cpp", source, checks, &set);
	ASSERT_EQ(Count(hit, "no-printf"), 1);   // fprintf is not printf
	const StaticFinding& finding = *std::find_if(hit.begin(), hit.end(), [](const StaticFinding& f) { return f.check == "no-printf"; });
	EXPECT_EQ(finding.line, 3);
	EXPECT_EQ(finding.message, "Use the logger.");
	EXPECT_EQ(finding.severity, "error");
	EXPECT_EQ(Count(CheckSource("tests/a.cpp", source, checks, &set), "no-printf"), 0);   // outside the glob
	// Reports can name it.
	ASSERT_NE(FindStaticCheck("no-printf"), nullptr);
	StaticRun run;
	run.scope = "t";
	run.checks = checks;
	run.findings = hit;
	EXPECT_NE(StaticReportMarkdown(run).find("No printf"), std::string::npos);
	EXPECT_NE(StaticReportSarif(run).find("no-printf"), std::string::npos);
}

TEST(Rules, NamingRulesCheckTheNamesOfOneKindOfSymbol)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "class-names", "kind": "naming", "symbol": "class", "pattern": "[A-Z][A-Za-z0-9]*", "severity": "note" },
		{ "id": "function-names", "kind": "naming", "symbol": "function", "pattern": "[A-Z][A-Za-z0-9]*", "level": 2 },
		{ "id": "member-names", "kind": "naming", "symbol": "member", "pattern": "[a-z][A-Za-z0-9]*", "level": 2 } ] })", RuleSource::Team));
	const std::string source =
		"class axis { public: int Count; void Run(); };\n"
		"class Good { int fine; };\n"
		"void helper() {}\n"
		"void Good::Run() {}\n"
		"void Fine() {}\n";
	const std::vector<StaticFinding> findings = CheckSource("src/a.cpp", source, set.ChecksUpTo(3), &set);
	ASSERT_EQ(Count(findings, "class-names"), 1);
	ASSERT_EQ(Count(findings, "function-names"), 1);   // helper; Good::Run is judged by "Run"
	ASSERT_EQ(Count(findings, "member-names"), 1);     // Count; the method declaration and "fine" pass
	for (const StaticFinding& finding : findings)
	{
		if (finding.check == "class-names")
		{
			EXPECT_EQ(finding.line, 1);
			EXPECT_NE(finding.message.find("axis"), std::string::npos);
		}
		if (finding.check == "function-names")
			EXPECT_NE(finding.message.find("helper"), std::string::npos);
	}
}

TEST(Rules, ALockedTeamRuleCanOnlyBeMadeStricterByYou)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "long-function", "locked": true, "severity": "warning", "options": { "limit": 60 } },
		{ "id": "empty-catch", "locked": true },
		{ "id": "complexity", "options": { "limit": 12 } } ] })", RuleSource::Team));
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "long-function", "options": { "limit": 100 }, "severity": "note", "enabled": false, "level": 3 },
		{ "id": "empty-catch", "severity": "error" },
		{ "id": "complexity", "enabled": false } ] })", RuleSource::Personal));
	const Rule* longFunction = set.Find("long-function");
	EXPECT_TRUE(longFunction->enabled);
	EXPECT_EQ(longFunction->limit, 60);
	EXPECT_EQ(longFunction->severity, "warning");
	EXPECT_EQ(longFunction->level, 1);
	EXPECT_TRUE(longFunction->locked);
	EXPECT_EQ(longFunction->source, RuleSource::Team);
	EXPECT_FALSE(Has(set, "cannot be turned off").empty());
	EXPECT_FALSE(Has(set, "limit cannot be raised").empty());
	EXPECT_FALSE(Has(set, "severity cannot be lowered").empty());
	EXPECT_EQ(set.Find("empty-catch")->severity, "error");   // stricter: accepted (it was already an error, and stays)
	EXPECT_FALSE(set.Find("complexity")->enabled);           // not locked: yours to turn off
	EXPECT_EQ(set.Find("complexity")->limit, 12);

	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "long-function", "options": { "limit": 40 }, "level": 0 } ] })", RuleSource::Personal));
	EXPECT_EQ(set.Find("long-function")->limit, 40);   // stricter: accepted
	EXPECT_EQ(set.Find("long-function")->level, 0);
	EXPECT_TRUE(set.Find("long-function")->locked);
}

TEST(Rules, DamagedFilesAndBadRulesAreSaidAndNotApplied)
{
	RuleSet set = DefaultRules();
	EXPECT_FALSE(ApplyRulesFile(set, "{ not json", RuleSource::Team, "The team's rules.json"));
	EXPECT_FALSE(Has(set, "not a rules file").empty());
	EXPECT_EQ(set.rules.size(), DefaultRules().rules.size());
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "bad-regex", "kind": "pattern", "pattern": "([" },
		{ "id": "no-pattern", "kind": "pattern" },
		{ "id": "bad-level", "kind": "pattern", "pattern": "x", "level": 7 },
		{ "id": "no-such-check", "kind": "static" },
		{ "id": "bad-symbol", "kind": "naming", "symbol": "variable", "pattern": "x" },
		{ "id": "ok", "kind": "pattern", "pattern": "x" },
		{ "id": "goto", "severity": "loud" } ] })", RuleSource::Team));
	EXPECT_NE(set.Find("ok"), nullptr);
	for (const char* left : { "bad-regex", "no-pattern", "bad-level", "no-such-check", "bad-symbol" })
		EXPECT_EQ(set.Find(left), nullptr) << left;
	EXPECT_EQ(set.Find("goto")->severity, "warning");   // an invalid change leaves the rule as it was
	EXPECT_GE(set.notes.size(), 7u);
}

TEST(Rules, RetiredCheckIdsInOldFilesAreIgnoredWithoutANote)
{
	RuleSet set = DefaultRules();
	const std::size_t before = set.rules.size();
	EXPECT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "raw-new-delete", "enabled": true }, { "id": "c-style-cast", "level": 1 },
		{ "id": "implicit-constructor" }, { "id": "goto", "level": 2 } ] })", RuleSource::Personal, "old.json"));
	EXPECT_TRUE(set.notes.empty());
	EXPECT_EQ(set.rules.size(), before);
	EXPECT_EQ(set.Find("raw-new-delete"), nullptr);
	EXPECT_EQ(set.Find("goto")->level, 2);
}

TEST(Rules, TeamThenPersonalAreLoadedFromTheirFiles)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_load";
	std::filesystem::remove_all(folder);
	const RuleSet none = LoadRules(folder / "repo", folder / "user");   // no files: the catalogue
	EXPECT_EQ(none.rules.size(), DefaultRules().rules.size() + 8);
	EXPECT_TRUE(none.notes.empty());
	Write(TeamRulesFile(folder / "repo"), R"({ "rules": [ { "id": "deep-nesting", "level": 1, "options": { "limit": 3 }, "locked": true },
		{ "id": "no-printf", "kind": "pattern", "pattern": "printf" } ] })");
	Write(PersonalRulesFile(folder / "user"), R"({ "rules": [ { "id": "deep-nesting", "enabled": false }, { "id": "no-printf", "enabled": false } ] })");
	const RuleSet merged = LoadRules(folder / "repo", folder / "user");
	EXPECT_TRUE(merged.Find("deep-nesting")->enabled);   // locked
	EXPECT_EQ(merged.Find("deep-nesting")->limit, 3);
	EXPECT_FALSE(merged.Find("no-printf")->enabled);     // the person's own choice
	EXPECT_EQ(merged.Find("no-printf")->source, RuleSource::Personal);
	std::filesystem::remove_all(folder);
}

TEST(Rules, RulesSurviveSavingAndTheSchemaIsRegistered)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "complexity", "options": { "limit": 9 } },
		{ "id": "class-names", "kind": "naming", "symbol": "class", "pattern": "[A-Z].*", "message": "Capital letter." } ] })", RuleSource::Team));
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_save";
	std::filesystem::remove_all(folder);
	std::string error;
	ASSERT_TRUE(SaveRulesFile(folder / "rules.json", set.rules, error)) << error;
	RuleSet again = DefaultRules();
	std::ifstream stream(folder / "rules.json", std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	ASSERT_TRUE(ApplyRulesFile(again, text, RuleSource::Team));
	EXPECT_EQ(again.LimitOf("complexity", 0), 9);
	ASSERT_NE(again.Find("class-names"), nullptr);
	EXPECT_EQ(again.Find("class-names")->message, "Capital letter.");
	EXPECT_NE(text.find("rs-schema/rules.schema.json"), std::string::npos);
	Rule broken;
	broken.id = "x";
	broken.kind = RuleKind::Pattern;
	broken.pattern = "([";
	EXPECT_FALSE(ValidateRule(broken).empty());
	EXPECT_FALSE(SaveRulesFile(folder / "bad.json", { broken }, error));
	EXPECT_FALSE(std::filesystem::exists(folder / "bad.json"));
	stream.close();   // Windows cannot delete a file that is still open
	std::filesystem::remove_all(folder);

	ASSERT_NE(FindSchemaKind("rules"), nullptr);
	const nlohmann::json schema = nlohmann::json::parse(*SchemaText("rules"));
	EXPECT_EQ(schema["$id"], "rs-schema/rules.schema.json");
	EXPECT_TRUE(MissingRequiredKeys(schema, nlohmann::json::parse(R"({ "rules": [ { "title": "no id" } ] })")).size() >= 1u);
}

TEST(Rules, TheChecksRunOnThePoolAndReportThroughTheHub)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_pool";
	std::filesystem::remove_all(folder);
	Write(folder / "a.cpp", "void F() { try { G(); } catch (...) { } }\n");
	Write(folder / "b.cpp", "void H() {}\n");
	TaskHubSettings settings;
	settings.backgroundThreads = 1;
	TaskHub hub(settings);
	StaticRun result;
	StaticOptions options;
	const TaskId id = StartStaticChecksTask(hub, "Static checks", folder.string(), { "a.cpp", "b.cpp" }, options, [&](StaticRun run) { result = std::move(run); });
	ASSERT_TRUE(hub.WaitForIdle(10.0));
	EXPECT_EQ(result.files, 2);
	EXPECT_EQ(Count(result.findings, "empty-catch"), 1);
	TaskInfo info;
	ASSERT_TRUE(hub.Find(id, info));
	EXPECT_EQ(info.state, TaskState::Done);
	EXPECT_EQ(info.kind, TaskKind::Checks);
	EXPECT_EQ(info.done, 2);
	EXPECT_EQ(info.total, 2);
	std::filesystem::remove_all(folder);
}

TEST(Rules, VeryLongLinesAreSkippedAndABadPatternNeverCrashes)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "has-x", "kind": "pattern", "pattern": "(x|y)*z", "files": "**/*" } ] })", RuleSource::Team));
	const std::string minified = "int a;" + std::string(200000, 'x') + "\nint b; z\n";
	const std::vector<StaticFinding> findings = CheckSource("src/a.cpp", minified, set.ChecksUpTo(1), &set);
	ASSERT_EQ(Count(findings, "has-x"), 1);   // only the short second line was tried
	EXPECT_EQ(std::find_if(findings.begin(), findings.end(), [](const StaticFinding& finding) { return finding.check == "has-x"; })->line, 2);
}

TEST(Rules, TheTeamFileGetsNoBackupAndAMissingFileFallsBackToIt)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_bak";
	std::filesystem::remove_all(folder);
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "complexity", "options": { "limit": 9 } } ] })", RuleSource::Team));
	std::string error;
	const std::filesystem::path file = TeamRulesFile(folder / "repo");
	ASSERT_TRUE(SaveRulesFile(file, set.rules, error)) << error;
	ASSERT_TRUE(SaveRulesFile(file, set.rules, error)) << error;   // a second save would have left a .bak
	EXPECT_FALSE(std::filesystem::exists(file.string() + ".bak"));
	// A crash between the renames leaves only a backup: it is read.
	Write(file.string() + ".bak", std::string(RulesFileText(set.rules)));
	std::filesystem::remove(file);
	EXPECT_EQ(LoadRules(folder / "repo", folder / "user").LimitOf("complexity", 0), 9);
	std::filesystem::remove_all(folder);
}

TEST(Rules, TheRunCarriesItsOwnCheckMetadataAndTheJsonKeepsIt)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_rules_info";
	std::filesystem::remove_all(folder);
	Write(folder / "a.cpp", "void F()\n{\n\tprintf(\"x\");\n\tgoto e;\n\te:;\n}\n");
	auto first = std::make_unique<RuleSet>(DefaultRules());
	ASSERT_TRUE(ApplyRulesFile(*first, R"({ "rules": [ { "id": "no-printf", "title": "First title", "kind": "pattern", "pattern": "printf", "severity": "error" },
		{ "id": "goto", "severity": "error" } ] })", RuleSource::Team));
	StaticOptions options;
	options.rules = first.get();
	TaskHubSettings settings;
	settings.backgroundThreads = 1;
	TaskHub hub(settings);
	StaticRun run;
	StartStaticChecksTask(hub, "t", folder.string(), { "a.cpp" }, options, [&](StaticRun done) { run = std::move(done); });
	first.reset();   // the caller's rules are gone while the task may still be queued
	ASSERT_TRUE(hub.WaitForIdle(10.0));
	// Another repository's rules with the same id must not change this run's report.
	RuleSet other = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(other, R"({ "rules": [ { "id": "no-printf", "title": "Other title", "kind": "pattern", "pattern": "printf", "severity": "note" } ] })", RuleSource::Team));
	CheckSource("x.cpp", "printf(1);", other.ChecksUpTo(1), &other);
	const std::string markdown = StaticReportMarkdown(run);
	EXPECT_NE(markdown.find("First title"), std::string::npos);
	EXPECT_EQ(markdown.find("Other title"), std::string::npos);
	StaticRun again;
	ASSERT_TRUE(StaticRunFromJson(StaticReportJson(run), again));
	ASSERT_EQ(again.findings.size(), run.findings.size());
	for (std::size_t index = 0; index < run.findings.size(); ++index)
		EXPECT_EQ(FindingSeverity(again.findings[index]), FindingSeverity(run.findings[index]));
	EXPECT_NE(StaticReportMarkdown(again).find("First title"), std::string::npos);
	const auto gotoFinding = std::find_if(again.findings.begin(), again.findings.end(), [](const StaticFinding& finding) { return finding.check == "goto"; });
	ASSERT_NE(gotoFinding, again.findings.end());
	EXPECT_EQ(gotoFinding->severity, "error");   // raised by the rules, kept in the file
	std::filesystem::remove_all(folder);
}
