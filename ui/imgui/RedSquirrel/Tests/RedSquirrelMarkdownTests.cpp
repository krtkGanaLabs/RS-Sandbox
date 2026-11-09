#include <gtest/gtest.h>

#include "RedSquirrelMarkdown.h"

using namespace redsquirrel;

TEST(RedSquirrelMarkdown, BlocksOfATypicalReply)
{
	const auto blocks = ParseMarkdown(
		"## Where it happens\r\n"
		"The move starts in\n`Axis::Move` and ends here.\n"
		"\n"
		"- first\n"
		"  - nested\n"
		"3. third\n"
		"> careful\n"
		"---\n");
	ASSERT_EQ(blocks.size(), 7u);
	EXPECT_EQ(blocks[0].kind, BlockKind::Heading);
	EXPECT_EQ(blocks[0].level, 2);
	EXPECT_EQ(blocks[1].kind, BlockKind::Paragraph);
	ASSERT_EQ(blocks[1].runs.size(), 3u);   // lines join with a space
	EXPECT_EQ(blocks[1].runs[0].text, "The move starts in ");
	EXPECT_EQ(blocks[1].runs[1].style, StyleCode);
	EXPECT_EQ(blocks[2].kind, BlockKind::Bullet);
	EXPECT_EQ(blocks[3].level, 1);
	EXPECT_EQ(blocks[4].kind, BlockKind::Numbered);
	EXPECT_EQ(blocks[4].number, 3);
	EXPECT_EQ(blocks[5].kind, BlockKind::Quote);
	EXPECT_EQ(blocks[6].kind, BlockKind::Rule);
}

TEST(RedSquirrelMarkdown, CodeFenceKeepsLinesAsTheyAre)
{
	const auto blocks = ParseMarkdown("```cpp\nint x = 1;  // *not* italic\n  # not a heading\n```\nafter");
	ASSERT_EQ(blocks.size(), 2u);
	EXPECT_EQ(blocks[0].kind, BlockKind::Code);
	EXPECT_EQ(blocks[0].language, "cpp");
	EXPECT_EQ(blocks[0].code, "int x = 1;  // *not* italic\n  # not a heading");
	EXPECT_EQ(blocks[1].runs[0].text, "after");
}

TEST(RedSquirrelMarkdown, AnUnclosedFenceRunsToTheEndWhileStreaming)
{
	const auto blocks = ParseMarkdown("Here:\n```\nvoid f();\nvoid g();");
	ASSERT_EQ(blocks.size(), 2u);
	EXPECT_EQ(blocks[1].kind, BlockKind::Code);
	EXPECT_EQ(blocks[1].code, "void f();\nvoid g();");
}

TEST(RedSquirrelMarkdown, InlineStylesAndLiteralLeftovers)
{
	const auto runs = ParseInline("a **bold *both* bold** and 2 * 3 and `x*y`");
	ASSERT_EQ(runs.size(), 6u);
	EXPECT_EQ(runs[1].text, "bold ");
	EXPECT_EQ(runs[1].style, StyleBold);
	EXPECT_EQ(runs[2].style, StyleBold | StyleItalic);
	EXPECT_EQ(runs[4].text, " and 2 * 3 and ");   // a lone star stays a star
	EXPECT_EQ(runs[5].text, "x*y");
	EXPECT_EQ(runs[5].style, StyleCode);
}

TEST(RedSquirrelMarkdown, UnmatchedMarkersStayText)
{
	const auto runs = ParseInline("snake_case and **open and `tick");
	ASSERT_EQ(runs.size(), 1u);
	EXPECT_EQ(runs[0].text, "snake_case and **open and `tick");
}

TEST(RedSquirrelMarkdown, LinksKeepTheirWordsAndBadgesGo)
{
	const auto runs = ParseInline("[![CI](ci.svg)](ci) See [the docs](docs/a.md) and [x] here");
	ASSERT_EQ(runs.size(), 1u);
	EXPECT_EQ(runs[0].text, " See the docs and [x] here");
}

TEST(RedSquirrelMarkdown, TablesKeepTheirCellsAndHtmlLinesGo)
{
	const auto blocks = ParseMarkdown("<p align=\"center\">\n| Name | What |\n|---|:--:|\n| `a` | first |\n| b | second |\n\nafter");
	ASSERT_EQ(blocks.size(), 2u);
	EXPECT_EQ(blocks[0].kind, BlockKind::Table);
	ASSERT_EQ(blocks[0].cells.size(), 3u);
	EXPECT_EQ(blocks[0].cells[0][1][0].text, "What");
	EXPECT_EQ(blocks[0].cells[1][0][0].style, StyleCode);
	EXPECT_EQ(blocks[1].runs[0].text, "after");
}

TEST(RedSquirrelMarkdown, AddressesWithBracketsAndImageOnlyLines)
{
	const auto runs = ParseInline("[PRs](q=(a%20OR%20b)%20sort) / [x](y)");
	ASSERT_EQ(runs.size(), 1u);
	EXPECT_EQ(runs[0].text, "PRs / x");
	const auto blocks = ParseMarkdown("![logo](a.png)\n\ntext");
	ASSERT_EQ(blocks.size(), 1u);
	EXPECT_EQ(blocks[0].runs[0].text, "text");
	// A screenshot on this PC is a picture block: drawn as a card where the app can.
	const auto shot = ParseMarkdown("![Atlas](D:/Data/Screenshots/a.png)\n\ntext");
	ASSERT_EQ(shot.size(), 2u);
	EXPECT_EQ(shot[0].kind, BlockKind::Image);
	EXPECT_EQ(shot[0].code, "D:/Data/Screenshots/a.png");
	EXPECT_EQ(shot[0].runs[0].text, "Atlas");
}

TEST(RedSquirrelMarkdown, AWrappedListLineJoinsItsItem)
{
	const auto blocks = ParseMarkdown("- **tree-sitter** parses C++ without compiling it,\n  so the index works on any checkout.\n- next\n\nafter");
	ASSERT_EQ(blocks.size(), 3u);
	EXPECT_EQ(blocks[0].kind, BlockKind::Bullet);
	EXPECT_EQ(blocks[0].runs.back().text, " parses C++ without compiling it, so the index works on any checkout.");
	EXPECT_EQ(blocks[1].kind, BlockKind::Bullet);
	EXPECT_EQ(blocks[2].kind, BlockKind::Paragraph);
}
