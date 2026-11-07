#include <gtest/gtest.h>

#include "RedSquirrelDiffModel.h"

using namespace redsquirrel;

TEST(RedSquirrelDiffModel, HunksGetLineNumbersAndAGapBetweenThem)
{
	DiffHunkInput first;
	first.oldStart = 10;
	first.newStart = 10;
	first.lines = { " int a;", "-int b = 1;", "+int b = 2;", " int c;" };
	DiffHunkInput second;
	second.oldStart = 40;
	second.newStart = 40;
	second.lines = { "+// added" };

	const auto rows = RowsFromHunks({ first, second });
	ASSERT_EQ(rows.size(), 6u);
	EXPECT_EQ(rows[0].oldLine, 10);
	EXPECT_EQ(rows[0].newLine, 10);
	EXPECT_EQ(rows[1].kind, DiffRowKind::Removed);
	EXPECT_EQ(rows[1].oldLine, 11);
	EXPECT_EQ(rows[1].newLine, 0);
	EXPECT_EQ(rows[2].kind, DiffRowKind::Added);
	EXPECT_EQ(rows[2].newLine, 11);
	EXPECT_EQ(rows[2].text, "int b = 2;");
	EXPECT_EQ(rows[3].oldLine, 12);
	EXPECT_EQ(rows[4].kind, DiffRowKind::Gap);
	EXPECT_EQ(rows[5].newLine, 40);
}

TEST(RedSquirrelDiffModel, SpansMoveFromCharactersToBytes)
{
	DiffHunkInput hunk;
	hunk.oldStart = 1;
	hunk.newStart = 1;
	hunk.lines = { "+auto größe = 2;" };
	hunk.spans = { { { 0, 4, "keyword" }, { 5, 10, "add_strong" }, { 2, 2, "type" }, { 0, 3, "unknown" } } };

	const auto rows = RowsFromHunks({ hunk });
	ASSERT_EQ(rows[0].spans.size(), 2u);   // empty and unknown spans are dropped
	EXPECT_EQ(rows[0].spans[0].kind, SpanKind::Keyword);
	EXPECT_EQ(rows[0].spans[0].end, 4u);
	EXPECT_EQ(rows[0].spans[1].kind, SpanKind::AddStrong);
	EXPECT_EQ(rows[0].text.substr(rows[0].spans[1].begin, rows[0].spans[1].end - rows[0].spans[1].begin), "größe");
}

TEST(RedSquirrelDiffModel, ColumnsPastTheEndAreClamped)
{
	EXPECT_EQ(ByteOffsetOfColumn("abc", 10), 3u);
	EXPECT_EQ(ByteOffsetOfColumn("", 2), 0u);
}

TEST(RedSquirrelDiffModel, UnifiedTextIsTheFallback)
{
	const auto rows = RowsFromUnified(
		"--- a/x.cpp\r\n+++ b/x.cpp\n@@ -3,2 +3,2 @@\n int a;\n-int b;\n+int c;\n\\ No newline at end of file\n@@ -20 +20 @@\n+x\n");
	ASSERT_EQ(rows.size(), 5u);
	EXPECT_EQ(rows[0].oldLine, 3);
	EXPECT_EQ(rows[1].kind, DiffRowKind::Removed);
	EXPECT_EQ(rows[2].newLine, 4);
	EXPECT_EQ(rows[3].kind, DiffRowKind::Gap);
	EXPECT_EQ(rows[4].newLine, 20);
}

TEST(RedSquirrelDiffModel, TabsBecomeSpacesAndSpansFollow)
{
	DiffHunkInput hunk;
	hunk.oldStart = 1;
	hunk.newStart = 1;
	hunk.lines = { "+\tif (x)\treturn;" };
	hunk.spans = { { { 1, 3, "keyword" }, { 8, 14, "keyword" } } };
	const auto rows = RowsFromHunks({ hunk });
	EXPECT_EQ(rows[0].text, "    if (x)  return;");
	EXPECT_EQ(rows[0].text.substr(rows[0].spans[0].begin, 2), "if");
	EXPECT_EQ(rows[0].text.substr(rows[0].spans[1].begin, 6), "return");
}

TEST(RedSquirrelDiffModel, FallbackMarksTheChangedPartOfEachLinePair)
{
	const auto rows = RowsFromUnified("@@ -1,3 +1,3 @@\n-int speed = 10;\n-float größe = 1.0f;\n+int speed = 25;\n+float größe = 2.5f;\n-gone\n");
	ASSERT_EQ(rows.size(), 5u);
	ASSERT_EQ(rows[0].spans.size(), 1u);
	EXPECT_EQ(rows[0].spans[0].kind, SpanKind::RemoveStrong);
	EXPECT_EQ(rows[0].text.substr(rows[0].spans[0].begin, rows[0].spans[0].end - rows[0].spans[0].begin), "10");
	EXPECT_EQ(rows[2].text.substr(rows[2].spans[0].begin, rows[2].spans[0].end - rows[2].spans[0].begin), "25");
	EXPECT_EQ(rows[3].text.substr(rows[3].spans[0].begin, rows[3].spans[0].end - rows[3].spans[0].begin), "2.5");
	EXPECT_TRUE(rows[4].spans.empty());   // no partner line
}

TEST(RedSquirrelDiffModel, CompletelyDifferentLinesKeepOnlyTheirBackground)
{
	auto rows = RowsFromUnified("@@ -1 +1 @@\n-abc\n+xyz\n");
	EXPECT_TRUE(rows[0].spans.empty());
	EXPECT_TRUE(rows[1].spans.empty());
}

TEST(RedSquirrelDiffModel, SideBySideLinesUpChangedBlocks)
{
	const auto rows = RowsFromUnified("@@ -1,5 +1,5 @@\n a\n-b\n-c\n+B\n d\n+e\n@@ -20 +20 @@\n-x\n");
	const auto pairs = PairSideBySide(rows);
	ASSERT_EQ(pairs.size(), 7u);
	EXPECT_EQ(pairs[0].left, 0);          // context on both sides
	EXPECT_EQ(pairs[0].right, 0);
	EXPECT_EQ(pairs[1].left, 1);          // b | B
	EXPECT_EQ(pairs[1].right, 3);
	EXPECT_EQ(pairs[2].left, 2);          // c | (nothing)
	EXPECT_EQ(pairs[2].right, -1);
	EXPECT_EQ(pairs[4].left, -1);         // (nothing) | e
	EXPECT_EQ(pairs[5].left, pairs[5].right);   // the gap between hunks
	EXPECT_EQ(pairs[6].right, -1);        // x removed
}
