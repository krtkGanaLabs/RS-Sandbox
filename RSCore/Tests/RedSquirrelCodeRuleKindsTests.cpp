#include <gtest/gtest.h>

#include <algorithm>

#include "RedSquirrelRules.h"
#include "RedSquirrelSchemas.h"
#include "RedSquirrelStaticChecks.h"

using namespace redsquirrel;

namespace
{
	std::vector<StaticFinding> Of(const std::vector<StaticFinding>& findings, const std::string& check)
	{
		std::vector<StaticFinding> picked;
		std::copy_if(findings.begin(), findings.end(), std::back_inserter(picked), [&](const StaticFinding& finding) { return finding.check == check; });
		return picked;
	}

	RuleSet With(const char* file)
	{
		RuleSet set = DefaultRules();
		EXPECT_TRUE(ApplyRulesFile(set, file, RuleSource::Team));
		EXPECT_TRUE(set.notes.empty()) << (set.notes.empty() ? std::string() : set.notes.front());
		return set;
	}

	std::vector<StaticFinding> Checked(const RuleSet& set, const std::string& relPath, const std::string& source)
	{
		return CheckSource(relPath, source, set.ChecksUpTo(3), &set);
	}

	// Code the parser cannot read: unbalanced braces, a cut-off call, a stray template and an include in the middle.
	const char* kBroken = "#include \"b.h\"\nvoid f( { strcpy(a, \nclass X : < {\n#include <windows.h>\n int y = sprintf(\n}}} ) ;; template<\n";
}

TEST(IncludeRules, ForbiddenRequiredAndOrderAreChecked)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "includes", "kind": "include", "files": "src/*.cpp", "severity": "error",
		"forbidden": ["^<windows\\.h>$"], "required": ["^\"Precompiled\\.h\"$"], "order": ["^\"Precompiled\\.h\"$", "^\"", "^<"] } ] })");
	const std::string hit = "#include <vector>\n#include \"Local.h\"\n#include <windows.h>\nvoid F() {}\n";
	const std::vector<StaticFinding> found = Of(Checked(set, "src/a.cpp", hit), "includes");
	ASSERT_EQ(found.size(), 3u);   // the required include missing, "Local.h" after <vector>, and <windows.h>
	EXPECT_EQ(found[0].line, 1);   // sorted by line: the missing required include is reported on line 1
	EXPECT_EQ(found[0].severity, "error");
	bool forbidden = false;
	bool order = false;
	bool required = false;
	for (const StaticFinding& finding : found)
	{
		forbidden = forbidden || (finding.line == 3 && finding.message.find("<windows.h> is not allowed") != std::string::npos);
		order = order || (finding.line == 2 && finding.message.find("comes after <vector>") != std::string::npos);
		required = required || finding.message.find("does not include") != std::string::npos;
	}
	EXPECT_TRUE(forbidden);
	EXPECT_TRUE(order);
	EXPECT_TRUE(required);

	const std::string clean = "#include \"Precompiled.h\"\n#include \"Local.h\"\n#ifdef WITH_MAP\n#include <map>\n#endif\n#include <vector>\n";
	EXPECT_TRUE(Of(Checked(set, "src/a.cpp", clean), "includes").empty());
	EXPECT_TRUE(Of(Checked(set, "tools/a.cpp", hit), "includes").empty());   // outside the glob
	EXPECT_FALSE(Of(Checked(set, "src/broken.cpp", kBroken), "includes").empty());   // broken code: still read, no crash
}

TEST(BannedApiRules, CallsAreFoundWithTheReplacementAndStringsAreNot)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "no-unsafe-copy", "kind": "banned-api", "names": ["strcpy", "sprintf"],
		"replacement": "std::snprintf or std::string", "files": "**/*.cpp" } ] })");
	const std::string hit = "void F(char* to, const char* from)\n{\n\tstrcpy(to, from);\n\tstd::sprintf(to, \"%s\", from);\n"
		"\tconst char* text = \"strcpy is fine in a string\";\n\t// strcpy in a comment\n\tint strcpyCount = 0;\n}\n";
	const std::vector<StaticFinding> found = Of(Checked(set, "a.cpp", hit), "no-unsafe-copy");
	ASSERT_EQ(found.size(), 2u);
	EXPECT_EQ(found[0].line, 3);
	EXPECT_EQ(found[1].line, 4);
	EXPECT_NE(found[0].message.find("strcpy is not to be used"), std::string::npos);
	EXPECT_NE(found[0].message.find("Instead: std::snprintf or std::string"), std::string::npos);
	EXPECT_EQ(found[0].symbol, "F");
	EXPECT_TRUE(Of(Checked(set, "a.cpp", "void F() { Copy(a, b); text.strcpy_s(); }\n"), "no-unsafe-copy").empty());
	for (const StaticFinding& finding : Checked(set, "broken.cpp", kBroken))   // broken code: no crash, and what is found has a place
		EXPECT_GE(finding.line, 1);
}

TEST(BannedApiRules, IdentifierModeFindsEveryUseAndQualifiedNamesNeedTheirScope)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "no-auto-ptr", "kind": "banned-api", "match": "identifier", "names": ["std::auto_ptr"],
		"replacement": "std::unique_ptr" }, { "id": "no-detach", "kind": "banned-api", "names": ["detach"], "members": true } ] })");
	const std::string hit = "#include <memory>\nstd::auto_ptr<int> Make();\nvoid G(std::thread& worker)\n{\n\tworker.detach();\n\tauto_ptr<int> local;\n}\n";
	const std::vector<StaticFinding> all = Checked(set, "a.cpp", hit);
	const std::vector<StaticFinding> autoPtr = Of(all, "no-auto-ptr");
	ASSERT_EQ(autoPtr.size(), 1u);   // line 2; the bare auto_ptr on line 6 is not std::auto_ptr
	EXPECT_EQ(autoPtr[0].line, 2);
	const std::vector<StaticFinding> detach = Of(all, "no-detach");
	ASSERT_EQ(detach.size(), 1u);
	EXPECT_EQ(detach[0].line, 5);
}

TEST(FileHeaderRules, TheFirstLinesMustMatch)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "file-header", "kind": "file-header", "files": "**/*.h", "options": { "limit": 3 },
		"pattern": "Copyright \\(c\\) 20[0-9]{2} Example Team", "message": "Start the file with the example copyright line." } ] })");
	EXPECT_TRUE(Of(Checked(set, "a.h", "// Copyright (c) 2026 Example Team\n#pragma once\n"), "file-header").empty());
	EXPECT_TRUE(Of(Checked(set, "a.h", "\n\n// Copyright (c) 2026 Example Team\n#pragma once\n"), "file-header").empty());   // on line 3
	const std::vector<StaticFinding> late = Of(Checked(set, "a.h", "#pragma once\n\n\n// Copyright (c) 2026 Example Team\n"), "file-header");
	ASSERT_EQ(late.size(), 1u);   // on line 4: past the three lines
	EXPECT_EQ(late[0].line, 1);
	EXPECT_EQ(late[0].message, "Start the file with the example copyright line.");
	EXPECT_EQ(Of(Checked(set, "a.h", ""), "file-header").size(), 1u);
	EXPECT_EQ(Of(Checked(set, "b.h", kBroken), "file-header").size(), 1u);
	EXPECT_TRUE(Of(Checked(set, "a.cpp", "int x;\n"), "file-header").empty());   // outside the glob
}

TEST(CodeRuleKinds, BadRulesAreLeftOutAndTheKindsSurviveSaving)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "a", "kind": "include" },
		{ "id": "b", "kind": "include", "forbidden": ["(unclosed"] },
		{ "id": "c", "kind": "banned-api" },
		{ "id": "d", "kind": "banned-api", "names": ["not a name"] },
		{ "id": "e", "kind": "banned-api", "names": ["gets"], "match": "sometimes" },
		{ "id": "f", "kind": "file-header" },
		{ "id": "ok-include", "kind": "include", "forbidden": ["^<conio\\.h>$"], "source": { "doc": "Example guide", "section": "4" } },
		{ "id": "ok-banned", "kind": "banned-api", "names": ["gets"], "replacement": "std::getline" },
		{ "id": "ok-header", "kind": "file-header", "pattern": "^// ", "options": { "limit": 2 } } ] })", RuleSource::Team));
	EXPECT_EQ(set.notes.size(), 6u);
	for (const char* id : { "a", "b", "c", "d", "e", "f" })
		EXPECT_EQ(set.Find(id), nullptr) << id;
	std::string error;
	std::vector<Rule> own;
	for (const Rule& rule : set.rules)
		if (rule.kind != RuleKind::Static)
			own.push_back(rule);
	ASSERT_EQ(own.size(), 3u);
	const std::string text = RulesFileText(own);
	EXPECT_TRUE(MissingRequiredKeys(nlohmann::json::parse(*SchemaText("rules")), nlohmann::json::parse(text)).empty());
	RuleSet again = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(again, text, RuleSource::Team));
	ASSERT_NE(again.Find("ok-include"), nullptr);
	EXPECT_EQ(again.Find("ok-include")->kind, RuleKind::Include);
	EXPECT_EQ(again.Find("ok-include")->forbidden, std::vector<std::string>{ "^<conio\\.h>$" });
	EXPECT_EQ(again.Find("ok-include")->citation.section, "4");
	EXPECT_EQ(again.Find("ok-banned")->replacement, "std::getline");
	EXPECT_EQ(again.Find("ok-header")->limit, 2);
	EXPECT_EQ(RuleKindName(RuleKind::BannedApi), std::string("banned-api"));
}

TEST(CodeRuleKinds, ALockedBannedListCannotBeChangedByYou)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "no-gets", "kind": "banned-api", "names": ["gets"], "locked": true } ] })", RuleSource::Team));
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [ { "id": "no-gets", "names": ["puts"], "severity": "error" } ] })", RuleSource::Personal));
	EXPECT_EQ(set.Find("no-gets")->names, std::vector<std::string>{ "gets" });
	EXPECT_EQ(set.Find("no-gets")->severity, "error");   // stricter is fine
	EXPECT_TRUE(std::any_of(set.notes.begin(), set.notes.end(), [](const std::string& note) { return note.find("cannot be changed") != std::string::npos; }));
}

TEST(BannedApiRules, AnotherClassesMemberOfTheSameNameIsLeftAlone)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "no-free", "kind": "banned-api", "names": ["free"] },
		{ "id": "no-free-anywhere", "kind": "banned-api", "match": "identifier", "names": ["free"] } ] })");
	const std::string source = "void F(Pool& pool, Pool* other, void* raw)\n{\n\tpool.free(raw);\n\tother->free(raw);\n\tfree(raw);\n\tstd::free(raw);\n}\n";
	const std::vector<StaticFinding> all = Checked(set, "a.cpp", source);
	const std::vector<StaticFinding> calls = Of(all, "no-free");
	ASSERT_EQ(calls.size(), 2u);   // free and std::free, not pool.free or other->free
	EXPECT_EQ(calls[0].line, 5);
	EXPECT_EQ(calls[1].line, 6);
	EXPECT_EQ(Of(all, "no-free-anywhere").size(), 2u);   // the member names are field names, not the banned free
	const RuleSet members = With(R"({ "rules": [ { "id": "no-free", "kind": "banned-api", "names": ["free"], "members": true } ] })");
	EXPECT_EQ(Of(Checked(members, "a.cpp", source), "no-free").size(), 4u);
}

TEST(IncludeRules, BranchesOfAnIfAreNotComparedWithEachOther)
{
	const RuleSet set = With(R"({ "rules": [ { "id": "includes", "kind": "include", "required": ["^<cstdint>$"], "order": ["^\"", "^<"] } ] })");
	const std::string branches = "#include \"Local.h\"\n#ifdef _WIN32\n#include \"Win.h\"\n#include <windows.h>\n#else\n#include \"Posix.h\"\n"
		"#include <unistd.h>\n#endif\n#include <cstdint>\n";
	EXPECT_TRUE(Of(Checked(set, "a.cpp", branches), "includes").empty());
	const std::vector<StaticFinding> inside = Of(Checked(set, "a.cpp", "#include <cstdint>\n#if X\n#include <a>\n#include \"b.h\"\n#endif\n"), "includes");
	ASSERT_EQ(inside.size(), 1u);   // within one branch the order still counts
	EXPECT_EQ(inside[0].line, 4);
	// A required include only inside #if may not be compiled: it does not count.
	const std::vector<StaticFinding> conditional = Of(Checked(set, "a.cpp", "#ifdef X\n#include <cstdint>\n#endif\n"), "includes");
	ASSERT_EQ(conditional.size(), 1u);
	EXPECT_NE(conditional[0].message.find("outside #if"), std::string::npos);
}

TEST(CodeRuleKinds, LongAndRunawayPatternsAreRefused)
{
	RuleSet set = DefaultRules();
	ASSERT_TRUE(ApplyRulesFile(set, R"({ "rules": [
		{ "id": "nested-plus", "kind": "pattern", "pattern": "(a+)+$" },
		{ "id": "nested-star", "kind": "pattern", "pattern": "(a*b)*c" },
		{ "id": "nested-deep", "kind": "include", "forbidden": ["((x+)y)+"] },
		{ "id": "fine-set", "kind": "pattern", "pattern": "[(+)]+ and \\(a+\\)+" },
		{ "id": "fine-group", "kind": "pattern", "pattern": "(ab)+c+" } ] })", RuleSource::Team));
	EXPECT_EQ(set.Find("nested-plus"), nullptr);
	EXPECT_EQ(set.Find("nested-star"), nullptr);
	EXPECT_EQ(set.Find("nested-deep"), nullptr);
	EXPECT_NE(set.Find("fine-set"), nullptr);
	EXPECT_NE(set.Find("fine-group"), nullptr);
	RuleSet longOne = DefaultRules();
	const std::string file = "{ \"rules\": [ { \"id\": \"long\", \"kind\": \"pattern\", \"pattern\": \"" + std::string(301, 'a') + "\" } ] }";
	ASSERT_TRUE(ApplyRulesFile(longOne, file, RuleSource::Team));
	EXPECT_EQ(longOne.Find("long"), nullptr);
	ASSERT_FALSE(longOne.notes.empty());
	EXPECT_NE(longOne.notes.front().find("300"), std::string::npos);
	// A very long line is searched in its first 2000 characters, never all of it.
	const RuleSet fine = With(R"({ "rules": [ { "id": "tail", "kind": "file-header", "pattern": "END", "options": { "limit": 1 } } ] })");
	EXPECT_EQ(Of(Checked(fine, "a.cpp", std::string(100000, 'x') + "END\n"), "tail").size(), 1u);
}
