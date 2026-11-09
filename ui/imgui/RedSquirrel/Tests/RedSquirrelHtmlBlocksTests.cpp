#include <gtest/gtest.h>

#include "RedSquirrelHtmlBlocks.h"

using namespace redsquirrel;

TEST(RedSquirrelHtmlBlocks, CardsKeepTheirSizeToneAndContent)
{
	const auto cards = HtmlToCards("<div class=\"card wide\"><h3>What it is</h3><p>A <b>logger</b> with <a href=\"rs:code:Logger::Log\"><code>Log</code></a>.</p></div>"
		"<div class=\"grid\"><div class=\"card half warn\"><ul><li>one</li><li><span class=\"bad\">two</span></li></ul></div></div>");
	ASSERT_EQ(cards.size(), 2u);
	EXPECT_EQ(cards[0].size, "wide");
	ASSERT_EQ(cards[0].blocks.size(), 2u);
	EXPECT_EQ(cards[0].blocks[0].kind, BlockKind::Heading);
	EXPECT_EQ(cards[0].blocks[1].runs[1].style, StyleBold);
	EXPECT_EQ(cards[0].blocks[1].runs[3].target, "code:Logger::Log");
	EXPECT_EQ(cards[1].size, "half");
	EXPECT_EQ(cards[1].tone, "warn");
	ASSERT_EQ(cards[1].blocks.size(), 2u);
	EXPECT_EQ(cards[1].blocks[1].kind, BlockKind::Bullet);
	EXPECT_EQ(cards[1].blocks[1].runs[0].color, "red");
}

TEST(RedSquirrelHtmlBlocks, TablesCodeAndLooseTextOutsideCards)
{
	const auto cards = HtmlToCards("<p>Before &amp; after</p><table><tr><th>Part</th><th>Files</th></tr><tr><td>Logger</td><td>5</td></tr></table>"
		"<pre>int x = 1;\n</pre>");
	ASSERT_EQ(cards.size(), 1u);
	EXPECT_TRUE(cards[0].plain);
	ASSERT_EQ(cards[0].blocks.size(), 3u);
	EXPECT_EQ(cards[0].blocks[0].runs[0].text, "Before & after");
	EXPECT_EQ(cards[0].blocks[1].cells.size(), 2u);
	EXPECT_EQ(cards[0].blocks[1].cells[1][0][0].text, "Logger");
	EXPECT_EQ(cards[0].blocks[2].code, "int x = 1;\n");
}
