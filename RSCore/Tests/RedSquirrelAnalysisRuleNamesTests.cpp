#include <gtest/gtest.h>

#include "RedSquirrelAnalysisRuleNames.h"

using namespace redsquirrel;

TEST(AnalysisRuleNames, MsvcKnownRule)
{
	EXPECT_EQ(AnalysisRuleName("msvc", "C6011"), "Dereferencing NULL pointer");
	EXPECT_EQ(AnalysisRuleName("msvc", "C26495"), "Uninitialized member variable");
}

TEST(AnalysisRuleNames, MsvcUnknownRuleGivesId)
{
	EXPECT_EQ(AnalysisRuleName("msvc", "C9999"), "C9999");
}

TEST(AnalysisRuleNames, ClangTidyCategoryIsDropped)
{
	EXPECT_EQ(AnalysisRuleName("clang-tidy", "bugprone-use-after-move"), "Use after move");
}

TEST(AnalysisRuleNames, ClangAnalyzerCamelCaseBecomesWords)
{
	EXPECT_EQ(AnalysisRuleName("clang-tidy", "clang-analyzer-core.NullDereference"), "Null dereference");
}

TEST(AnalysisRuleNames, CppcheckAndUnknownToolGiveId)
{
	EXPECT_EQ(AnalysisRuleName("cppcheck", "nullPointer"), "nullPointer");
	EXPECT_EQ(AnalysisRuleName("other", "X1"), "X1");
}

TEST(AnalysisRuleNames, EmptyRuleGivesEmpty)
{
	EXPECT_EQ(AnalysisRuleName("msvc", ""), "");
	EXPECT_EQ(AnalysisRuleName("clang-tidy", ""), "");
}

TEST(AnalysisRuleNames, ClangTidySingleWordCheck)
{
	EXPECT_EQ(AnalysisRuleName("clang-tidy", "modernize-use-nullptr"), "Use nullptr");
}
