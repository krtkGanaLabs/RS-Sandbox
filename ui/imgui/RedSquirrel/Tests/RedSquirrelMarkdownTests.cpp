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

TEST(RedSquirrelMarkdown, WikiColonBlocksAreFencesToo)
{
	// Azure DevOps wiki pages: ":::mermaid" ... ":::" with no blank lines around, as one block, not one paragraph.
	const auto blocks = ParseMarkdown("## 02 Register\n:::mermaid\nsequenceDiagram\n  Op->>APACE: Scan\n:::\nafter\n::: mermaid \ngraph TD\n:::\n:::");
	ASSERT_EQ(blocks.size(), 4u);
	EXPECT_EQ(blocks[1].kind, BlockKind::Code);
	EXPECT_EQ(blocks[1].language, "mermaid");
	EXPECT_EQ(blocks[1].code, "sequenceDiagram\n  Op->>APACE: Scan");
	EXPECT_EQ(blocks[2].runs[0].text, "after");
	EXPECT_EQ(blocks[3].language, "mermaid");   // "::: mermaid " with spaces; the stray ::: at the end is dropped
	EXPECT_EQ(blocks[3].code, "graph TD");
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
	ASSERT_EQ(runs.size(), 3u);
	EXPECT_EQ(runs[0].text, " See ");
	EXPECT_EQ(runs[1].text, "the docs");
	EXPECT_EQ(runs[1].style, StyleLink);
	EXPECT_EQ(runs[1].target, "docs/a.md");
	EXPECT_EQ(runs[2].text, " and [x] here");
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
	ASSERT_EQ(runs.size(), 3u);
	EXPECT_EQ(runs[0].target, "q=(a%20OR%20b)%20sort");
	EXPECT_EQ(runs[1].text, " / ");
	EXPECT_EQ(runs[2].target, "y");
	// Pictures from the web (logos, badges) and SVG drop; a file on this PC or in the repository is a picture block.
	const auto web = ParseMarkdown("![logo](https://example.org/a.png)\n\n![chart](docs/a.svg)\n\ntext");
	ASSERT_EQ(web.size(), 1u);
	EXPECT_EQ(web[0].runs[0].text, "text");
	const auto shot = ParseMarkdown("![Atlas](D:/Data/Screenshots/a.png)\n\n![Flow](docs/images/flow.png)\n\ntext");
	ASSERT_EQ(shot.size(), 3u);
	EXPECT_EQ(shot[0].kind, BlockKind::Image);
	EXPECT_EQ(shot[0].code, "D:/Data/Screenshots/a.png");
	EXPECT_EQ(shot[0].runs[0].text, "Atlas");
	EXPECT_EQ(shot[1].kind, BlockKind::Image);
	EXPECT_EQ(shot[1].code, "docs/images/flow.png");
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

TEST(RedSquirrelMarkdown, ColoursHighlightsStrikesAndBreaks)
{
	const auto runs = ParseInline("<span style=\"color: orange\">warm **and bold**</span> ==marked== ~~gone~~ a<br>b 2 == 2");
	ASSERT_GE(runs.size(), 6u);
	EXPECT_EQ(runs[0].text, "warm ");
	EXPECT_EQ(runs[0].color, "orange");
	EXPECT_EQ(runs[1].style, StyleBold);
	EXPECT_EQ(runs[1].color, "orange");
	EXPECT_EQ(runs[3].text, "marked");
	EXPECT_EQ(runs[3].style, StyleHighlight);
	EXPECT_EQ(runs[5].text, "gone");
	EXPECT_EQ(runs[5].style, StyleStrike);
	EXPECT_EQ(runs.back().text, " a\nb 2 == 2");   // a lone == stays text
	EXPECT_EQ(ParseInline("<font color=\"#e07a3a\">x</font>")[0].color, "#e07a3a");
	EXPECT_EQ(ParseInline("\\*not italic\\*")[0].text, "*not italic*");
}

TEST(RedSquirrelMarkdown, CalloutsTasksAndHardBreaks)
{
	const auto blocks = ParseMarkdown("> [!WARNING] Motion\n> is gated.\n>\n> Ask first.\n\n- [ ] open\n- [x] done\n\nline one  \nline two");
	ASSERT_EQ(blocks.size(), 4u);
	EXPECT_EQ(blocks[0].kind, BlockKind::Quote);
	EXPECT_EQ(blocks[0].callout, "warning");
	EXPECT_EQ(blocks[0].calloutTitle, "Motion");
	EXPECT_EQ(blocks[0].runs[0].text, "is gated.\n\nAsk first.");
	EXPECT_EQ(blocks[1].task, 0);
	EXPECT_EQ(blocks[1].runs[0].text, "open");
	EXPECT_EQ(blocks[2].task, 1);
	EXPECT_EQ(blocks[3].runs[0].text, "line one  \nline two");
}

TEST(RedSquirrelMarkdown, FormattingButtonsWrapAndUnwrapTheSelection)
{
	int begin = 4;
	int end = 9;
	std::string text = WrapSelection("the index is local", begin, end, "**", "**");
	EXPECT_EQ(text, "the **index** is local");
	EXPECT_EQ(text.substr(static_cast<size_t>(begin), static_cast<size_t>(end - begin)), "index");
	text = WrapSelection(text, begin, end, "**", "**");   // again: the marks come off
	EXPECT_EQ(text, "the index is local");
	begin = end = 3;
	EXPECT_EQ(WrapSelection("abc", begin, end, "`", "`"), "abc``");
	EXPECT_EQ(begin, 4);
}

TEST(RedSquirrelMarkdown, FormattingButtonsPrefixEveryLineTheSelectionTouches)
{
	int begin = 2;
	int end = 7;
	std::string text = PrefixLines("one\ntwo\nthree", begin, end, "- ");
	EXPECT_EQ(text, "- one\n- two\nthree");
	text = PrefixLines(text, begin, end, "- ");
	EXPECT_EQ(text, "one\ntwo\nthree");
}
