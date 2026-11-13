#include <gtest/gtest.h>

#include "RedSquirrelAnalysisSuppressions.h"

using namespace redsquirrel;

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace
{
	namespace fs = std::filesystem;

	AnalysisSuppression Make(const std::string& check, const std::string& path, int line, const std::string& reason = "accepted")
	{
		AnalysisSuppression entry;
		entry.check = check;
		entry.path = path;
		entry.line = line;
		entry.reason = reason;
		return entry;
	}

	StaticFinding Finding(const std::string& check, const std::string& path, int line)
	{
		return StaticFinding(check, path, line, line, "", "message");
	}

	std::string TempRoot(const std::string& name)
	{
		const fs::path root = fs::temp_directory_path() / ("rs_suppr_" + name + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
		fs::remove_all(root);
		fs::create_directories(root);
		return root.generic_string();
	}
}

TEST(AnalysisSuppressions, ParsesGoodEntries)
{
	const std::string text = R"({"version":1,"suppressions":[{"check":"msvc:C6011","path":"src/legacy/*","line":12,"reason":"old","by":"kk","added":"2026-11-13"}]})";
	const AnalysisSuppressions parsed = ParseAnalysisSuppressions(text);
	ASSERT_EQ(parsed.entries.size(), 1u);
	EXPECT_TRUE(parsed.warnings.empty());
	EXPECT_EQ(parsed.entries[0].check, "msvc:C6011");
	EXPECT_EQ(parsed.entries[0].path, "src/legacy/*");
	EXPECT_EQ(parsed.entries[0].line, 12);
	EXPECT_EQ(parsed.entries[0].by, "kk");
	EXPECT_EQ(parsed.entries[0].added, "2026-11-13");
}

TEST(AnalysisSuppressions, BadJsonGivesWarningAndNoEntries)
{
	const std::string text = "{ not json";
	const AnalysisSuppressions parsed = ParseAnalysisSuppressions(text);
	EXPECT_TRUE(parsed.entries.empty());
	EXPECT_EQ(parsed.warnings.size(), 1u);
}

TEST(AnalysisSuppressions, MissingReasonOrCheckIsSkippedWithIndex)
{
	const std::string text = R"({"suppressions":[{"check":"a:b","reason":"ok"},{"check":"a:c"},{"reason":"x"}]})";
	const AnalysisSuppressions parsed = ParseAnalysisSuppressions(text);
	ASSERT_EQ(parsed.entries.size(), 1u);
	ASSERT_EQ(parsed.warnings.size(), 2u);
	EXPECT_NE(parsed.warnings[0].find("entry 1"), std::string::npos);
	EXPECT_NE(parsed.warnings[1].find("entry 2"), std::string::npos);
}

TEST(AnalysisSuppressions, SingleStarStopsAtSlashDoubleStarDoesNot)
{
	const StaticFinding deep = Finding("c:x", "src/legacy/sub/a.cpp", 1);
	const StaticFinding shallow = Finding("c:x", "src/legacy/a.cpp", 1);
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "src/legacy/*", 0), shallow));
	EXPECT_FALSE(SuppressionMatches(Make("c:x", "src/legacy/*", 0), deep));
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "src/legacy/**", 0), deep));
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "**/a.cpp", 0), deep));
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "src/*/a.cpp", 0), shallow));
}

TEST(AnalysisSuppressions, BackslashesInFindingPathAreSlashes)
{
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "src/legacy/*", 0), Finding("c:x", "src\\legacy\\a.cpp", 1)));
}

TEST(AnalysisSuppressions, EmptyPathMatchesEveryPath)
{
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "", 0), Finding("c:x", "anything/at/all.cpp", 5)));
}

TEST(AnalysisSuppressions, PrefixWildcardMatchesWholeFamilyOnly)
{
	const AnalysisSuppression family = Make("cppcheck:*", "", 0);
	EXPECT_TRUE(SuppressionMatches(family, Finding("cppcheck:nullPointer", "a.cpp", 1)));
	EXPECT_FALSE(SuppressionMatches(family, Finding("clang-tidy:nullPointer", "a.cpp", 1)));
	EXPECT_FALSE(SuppressionMatches(Make("cppcheck:null", "", 0), Finding("cppcheck:nullPointer", "a.cpp", 1)));
}

TEST(AnalysisSuppressions, LineMustMatchUnlessZero)
{
	const StaticFinding finding = Finding("c:x", "a.cpp", 7);
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "a.cpp", 7), finding));
	EXPECT_FALSE(SuppressionMatches(Make("c:x", "a.cpp", 8), finding));
	EXPECT_TRUE(SuppressionMatches(Make("c:x", "a.cpp", 0), finding));
}

TEST(AnalysisSuppressions, ApplySplitsAndKeepsOrder)
{
	AnalysisSuppressions suppressions;
	suppressions.entries.push_back(Make("c:x", "b.cpp", 0));
	const std::vector<StaticFinding> findings = { Finding("c:x", "a.cpp", 1), Finding("c:x", "b.cpp", 2), Finding("c:y", "c.cpp", 3), Finding("c:x", "b.cpp", 4) };
	std::vector<StaticFinding> suppressed;
	const std::vector<StaticFinding> kept = ApplyAnalysisSuppressions(suppressions, findings, &suppressed);
	ASSERT_EQ(kept.size(), 2u);
	EXPECT_EQ(kept[0].path, "a.cpp");
	EXPECT_EQ(kept[1].path, "c.cpp");
	ASSERT_EQ(suppressed.size(), 2u);
	EXPECT_EQ(suppressed[0].line, 2);
	EXPECT_EQ(suppressed[1].line, 4);
	EXPECT_EQ(ApplyAnalysisSuppressions(suppressions, findings, nullptr).size(), 2u);
}

TEST(AnalysisSuppressions, AddCreatesFolderAppendsAndReplaces)
{
	const std::string root = TempRoot("add");
	std::string error;
	ASSERT_TRUE(AddAnalysisSuppression(root, Make("c:b", "x.cpp", 3, "first"), error)) << error;
	ASSERT_TRUE(AddAnalysisSuppression(root, Make("c:a", "x.cpp", 3, "other"), error)) << error;
	ASSERT_TRUE(AddAnalysisSuppression(root, Make("c:b", "x.cpp", 3, "second"), error)) << error;
	const AnalysisSuppressions read = ReadAnalysisSuppressions(root);
	ASSERT_EQ(read.entries.size(), 2u);
	EXPECT_EQ(read.entries[0].check, "c:a");
	EXPECT_EQ(read.entries[1].reason, "second");
	EXPECT_FALSE(fs::exists(AnalysisSuppressionsPath(root) + ".tmp"));
	fs::remove_all(root);
}

TEST(AnalysisSuppressions, JsonIsSortedWithVersionIndentAndNewline)
{
	AnalysisSuppressions suppressions;
	suppressions.entries.push_back(Make("z:1", "a", 0));
	suppressions.entries.push_back(Make("a:1", "b", 5));
	suppressions.entries.push_back(Make("a:1", "b", 2));
	suppressions.entries.push_back(Make("a:1", "a", 9));
	const std::string text = AnalysisSuppressionsJson(suppressions);
	EXPECT_EQ(text.back(), '\n');
	EXPECT_NE(text.find("\n  \"suppressions\""), std::string::npos);
	EXPECT_NE(text.find("\"version\": 1"), std::string::npos);
	const AnalysisSuppressions back = ParseAnalysisSuppressions(text);
	ASSERT_EQ(back.entries.size(), 4u);
	EXPECT_EQ(back.entries[0].path, "a");
	EXPECT_EQ(back.entries[1].line, 2);
	EXPECT_EQ(back.entries[2].line, 5);
	EXPECT_EQ(back.entries[3].check, "z:1");
	EXPECT_EQ(AnalysisSuppressionsJson(back), text);
}

TEST(AnalysisSuppressions, PathAndMissingFile)
{
	EXPECT_EQ(AnalysisSuppressionsPath("/r"), "/r/.redsquirrel/analysis-suppressions.json");
	const std::string root = TempRoot("none");
	const AnalysisSuppressions read = ReadAnalysisSuppressions(root);
	EXPECT_TRUE(read.entries.empty());
	fs::remove_all(root);
}
