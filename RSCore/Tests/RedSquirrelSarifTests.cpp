#include <gtest/gtest.h>

#include "RedSquirrelSarif.h"
#include "RedSquirrelStaticChecks.h"

using namespace redsquirrel;

namespace
{
	const char* const msvcSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "Microsoft (R) Optimizing Compiler", "version": "19.38.33135.0",
      "rules": [ { "id": "C6011", "helpUri": "https://learn.microsoft.com/cpp/code-quality/c6011" } ] } },
    "results": [{
      "ruleId": "C6011", "ruleIndex": 0, "level": "warning",
      "message": { "text": "Dereferencing NULL pointer 'p'." },
      "locations": [{ "physicalLocation": {
        "artifactLocation": { "uri": "file:///D:/repo/src/a.cpp" },
        "region": { "startLine": 12, "startColumn": 5, "endLine": 14 } } }]
    }]
  }]
})";

	const char* const clangSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "clang", "semanticVersion": "17.0.1",
      "rules": [ { "id": "core.NullDereference" } ] } },
    "results": [{
      "ruleId": "core.NullDereference",
      "message": { "text": "Access to field 'x' results in a dereference of a null pointer" },
      "locations": [{ "physicalLocation": {
        "artifactLocation": { "uri": "file:///home/dev/repo/src/b.cpp" },
        "region": { "startLine": 7, "startColumn": 3 } } }]
    }]
  }]
})";

	const char* const cppcheckSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "Cppcheck", "version": "2.13",
      "rules": [ { "id": "nullPointer", "helpUri": "https://cppcheck.example/np", "defaultConfiguration": { "level": "error" } },
                 { "id": "noteRule" } ] } },
    "results": [
      { "ruleId": "nullPointer", "ruleIndex": 0, "message": { "text": "Null pointer dereference" },
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "src\\c.cpp" }, "region": { "startLine": 3 } } }] },
      { "ruleId": "noteRule", "level": "none", "message": { "text": "fyi" },
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "src/c.cpp" }, "region": { "startLine": 4 } } }] },
      { "ruleId": "noLocation", "message": { "text": "lost" } }
    ]
  }]
})";

	const char* const uriBaseSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "x" } },
    "originalUriBaseIds": { "SRCROOT": { "uri": "file:///D:/My%20Repo/" } },
    "results": [{
      "ruleId": "R1", "message": { "text": "m" },
      "locations": [{ "physicalLocation": {
        "artifactLocation": { "uri": "lib/some%20file.cpp", "uriBaseId": "SRCROOT" },
        "region": { "startLine": 1 } } }]
    }]
  }]
})";

	const char* const messageStringsSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "x", "rules": [
      { "id": "R2", "messageStrings": { "unused": { "text": "Variable '{0}' is unused." } } } ] } },
    "results": [{
      "ruleId": "R2", "message": { "id": "unused", "arguments": [ "count" ] },
      "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "a.cpp" }, "region": { "startLine": 2 } } }]
    }]
  }]
})";

	const char* const suppressedSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "x" } },
    "results": [
      { "ruleId": "R3", "message": { "text": "quiet" }, "suppressions": [ { "kind": "inSource" } ],
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "a.cpp" }, "region": { "startLine": 9 } } }] },
      { "ruleId": "R3", "message": { "text": "loud" }, "suppressions": [],
        "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "a.cpp" }, "region": { "startLine": 10 } } }] }
    ]
  }]
})";

	const char* const fixSarif = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "x" } },
    "results": [{
      "ruleId": "R4", "level": "error", "message": { "text": "use nullptr" },
      "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "a.cpp" }, "region": { "startLine": 5, "endLine": 5 } } }],
      "fixes": [{ "artifactChanges": [{ "artifactLocation": { "uri": "a.cpp" },
        "replacements": [{ "deletedRegion": { "startLine": 5 }, "insertedContent": { "text": "nullptr" } }] }] }]
    }]
  }]
})";
}

TEST(SarifReader, MsvcShape)
{
	const SarifReadResult result = ReadSarif(msvcSarif, "D:/repo");
	ASSERT_TRUE(result.ok);
	ASSERT_EQ(result.findings.size(), 1u);
	const SarifFinding& finding = result.findings[0];
	EXPECT_EQ(finding.tool, "Microsoft (R) Optimizing Compiler");
	EXPECT_EQ(finding.toolVersion, "19.38.33135.0");
	EXPECT_EQ(finding.ruleId, "C6011");
	EXPECT_EQ(finding.level, "warning");
	EXPECT_EQ(finding.path, "src/a.cpp");
	EXPECT_EQ(finding.line, 12);
	EXPECT_EQ(finding.column, 5);
	EXPECT_EQ(finding.endLine, 14);
	EXPECT_EQ(finding.helpUri, "https://learn.microsoft.com/cpp/code-quality/c6011");
}

TEST(SarifReader, RootMatchIsCaseInsensitive)
{
	const SarifReadResult result = ReadSarif(msvcSarif, "d:\\REPO\\");
	ASSERT_EQ(result.findings.size(), 1u);
	EXPECT_EQ(result.findings[0].path, "src/a.cpp");
}

TEST(SarifReader, ClangShapeOutsideRootStaysAbsolute)
{
	const SarifReadResult result = ReadSarif(clangSarif, "/other/root");
	ASSERT_TRUE(result.ok);
	ASSERT_EQ(result.findings.size(), 1u);
	EXPECT_EQ(result.findings[0].toolVersion, "17.0.1");
	EXPECT_EQ(result.findings[0].path, "/home/dev/repo/src/b.cpp");
	const SarifReadResult inside = ReadSarif(clangSarif, "/home/dev/repo");
	EXPECT_EQ(inside.findings[0].path, "src/b.cpp");
}

TEST(SarifReader, CppcheckShapeLevelsAndMissingLocation)
{
	const SarifReadResult result = ReadSarif(cppcheckSarif, "");
	ASSERT_TRUE(result.ok);
	ASSERT_EQ(result.findings.size(), 2u);
	EXPECT_EQ(result.findings[0].level, "error");   // from the rule's default configuration
	EXPECT_EQ(result.findings[0].path, "src/c.cpp");
	EXPECT_EQ(result.findings[0].helpUri, "https://cppcheck.example/np");
	EXPECT_EQ(result.findings[1].level, "note");     // "none"
	EXPECT_EQ(result.warnings.size(), 1u);
}

TEST(SarifReader, UriBaseIdIsResolvedAndDecoded)
{
	const SarifReadResult result = ReadSarif(uriBaseSarif, "D:/my repo");
	ASSERT_EQ(result.findings.size(), 1u);
	EXPECT_EQ(result.findings[0].path, "lib/some file.cpp");
	EXPECT_EQ(result.findings[0].level, "warning");
}

TEST(SarifReader, MessageStringsFromRule)
{
	const SarifReadResult result = ReadSarif(messageStringsSarif, "");
	ASSERT_EQ(result.findings.size(), 1u);
	EXPECT_EQ(result.findings[0].message, "Variable 'count' is unused.");
}

TEST(SarifReader, SuppressedAreMarkedAndDropped)
{
	const SarifReadResult result = ReadSarif(suppressedSarif, "");
	ASSERT_EQ(result.findings.size(), 2u);
	EXPECT_TRUE(result.findings[0].suppressed);
	EXPECT_FALSE(result.findings[1].suppressed);
	const std::vector<StaticFinding> converted = ToStaticFindings(result.findings, "x:");
	ASSERT_EQ(converted.size(), 1u);
	EXPECT_EQ(converted[0].line, 10);
}

TEST(SarifReader, FixText)
{
	const SarifReadResult result = ReadSarif(fixSarif, "");
	ASSERT_EQ(result.findings.size(), 1u);
	EXPECT_EQ(result.findings[0].fix, "nullptr");
	EXPECT_EQ(result.findings[0].level, "error");
}

TEST(SarifReader, MalformedJsonDoesNotThrow)
{
	const SarifReadResult broken = ReadSarif("{ \"runs\": [ ", "");
	EXPECT_FALSE(broken.ok);
	EXPECT_FALSE(broken.warnings.empty());
	EXPECT_TRUE(broken.findings.empty());
	EXPECT_FALSE(ReadSarif("[1,2]", "").ok);
	EXPECT_FALSE(ReadSarif("", "").ok);
}

TEST(SarifReader, ToStaticFindingsMapsFields)
{
	const SarifReadResult result = ReadSarif(msvcSarif, "D:/repo");
	const std::vector<StaticFinding> converted = ToStaticFindings(result.findings, "msvc:");
	ASSERT_EQ(converted.size(), 1u);
	EXPECT_EQ(converted[0].check, "msvc:C6011");
	EXPECT_EQ(converted[0].severity, "warning");
	EXPECT_EQ(converted[0].path, "src/a.cpp");
	EXPECT_EQ(converted[0].endLine, 14);
	EXPECT_TRUE(converted[0].symbol.empty());
}

TEST(SarifReader, RoundTripWithStaticReportSarif)
{
	StaticRun run;
	run.root = "D:/repo";
	run.findings.emplace_back("empty-catch", "src/x.cpp", 20, 22, "Foo::Bar", "Catch block is empty");
	run.findings.emplace_back("long-function", "src/y.cpp", 5, 5, "", "Too long", "error");
	const SarifReadResult result = ReadSarif(StaticReportSarif(run), "D:/repo");
	ASSERT_TRUE(result.ok);
	ASSERT_EQ(result.findings.size(), 2u);
	EXPECT_EQ(result.findings[0].ruleId, "empty-catch");
	EXPECT_EQ(result.findings[0].path, "src/x.cpp");
	EXPECT_EQ(result.findings[0].line, 20);
	EXPECT_EQ(result.findings[0].message, "Catch block is empty");
	EXPECT_EQ(result.findings[1].path, "src/y.cpp");
}

namespace
{
	// What MSVC 19.51 wrote for the seeded null read: the file only as an index into run.artifacts.
	const char* msvcArtifactIndexSarif = R"({"version":"2.1.0","runs":[{"results":[{"ruleId":"C6011",
		"message":{"text":"Dereferencing NULL pointer 'value'. "},"analysisTarget":{"index":0},
		"locations":[{"physicalLocation":{"artifactLocation":{"index":0},"region":{"startLine":8,"startColumn":3,"endLine":8,"endColumn":11}}}]}],
		"tool":{"driver":{"name":"PREfast","fullName":"MSVC Code Analysis","version":"14.51.36260.0"}},
		"artifacts":[{"location":{"uri":"file:///D:/repo/analysis-seed/SeededNullRead.cpp"}}]}]})";
}

TEST(SarifReader, MsvcFileByArtifactIndex)
{
	const SarifReadResult read = ReadSarif(msvcArtifactIndexSarif, "D:/repo");
	ASSERT_TRUE(read.ok);
	ASSERT_EQ(read.findings.size(), 1u);
	EXPECT_EQ(read.findings[0].ruleId, "C6011");
	EXPECT_EQ(read.findings[0].path, "analysis-seed/SeededNullRead.cpp");
	EXPECT_EQ(read.findings[0].line, 8);
}

TEST(SarifReader, RuleNameComesFromShortDescriptionThenName)
{
	const char* const text = R"({
  "version": "2.1.0",
  "runs": [{
    "tool": { "driver": { "name": "x", "rules": [
      { "id": "A1", "shortDescription": { "text": "Short title" }, "name": "ignored" },
      { "id": "A2", "name": "OnlyName" },
      { "id": "A3" } ] } },
    "results": [
      { "ruleId": "A1", "message": { "text": "m" }, "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "file:///r/a.cpp" }, "region": { "startLine": 1 } } }] },
      { "ruleId": "A2", "message": { "text": "m" }, "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "file:///r/a.cpp" }, "region": { "startLine": 2 } } }] },
      { "ruleId": "A3", "message": { "text": "m" }, "locations": [{ "physicalLocation": { "artifactLocation": { "uri": "file:///r/a.cpp" }, "region": { "startLine": 3 } } }] }
    ]
  }]
})";
	const SarifReadResult result = ReadSarif(text, "/r");
	ASSERT_EQ(result.findings.size(), 3u);
	EXPECT_EQ(result.findings[0].ruleName, "Short title");
	EXPECT_EQ(result.findings[1].ruleName, "OnlyName");
	EXPECT_EQ(result.findings[2].ruleName, "");
}
