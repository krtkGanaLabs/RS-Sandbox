#include <gtest/gtest.h>

#include <algorithm>

#include "RedSquirrelHtmlPage.h"

using namespace redsquirrel;

namespace
{
	bool Has(const std::vector<std::string>& removed, const std::string& what)
	{
		return (std::find(removed.begin(), removed.end(), what) != removed.end());
	}
}

TEST(RedSquirrelHtmlPage, RedSquirrelElementsBecomePlainHtmlWithRsAddresses)
{
	const CleanedHtml page = CleanHtml("<rs-card size=\"wide\" title=\"What it is\"><p>The <rs-code name=\"Logger::Log\">logger</rs-code> and "
		"<rs-link page=\"file:Src/Main.cpp\">main</rs-link>.</p><rs-img src=\"Docs/Images/a.png\" alt=\"title bar\"></rs-card>");
	EXPECT_EQ(page.html, "<div class=\"card wide\"><h3>What it is</h3><p>The <a href=\"rs:code:Logger::Log\"><code>logger</code></a> and "
		"<a href=\"rs:page:file:Src/Main.cpp\">main</a>.</p><img src=\"Docs/Images/a.png\" alt=\"title bar\"></div>");
	EXPECT_TRUE(page.removed.empty());
	// An entity in a title is kept, not escaped twice; a bare & is escaped.
	EXPECT_EQ(CleanHtml("<rs-card title=\"Execution &amp; Runtime & more\"></rs-card>").html,
		"<div class=\"card half\"><h3>Execution &amp; Runtime &amp; more</h3></div>");
}

TEST(RedSquirrelHtmlPage, ScriptsEventsOutsideAddressesAndUnknownStylesGo)
{
	const CleanedHtml page = CleanHtml("<div class=\"grid evil\" onclick=\"x()\" style=\"color: red; background: url(http://x/a.png); position: fixed\">"
		"<script>alert(1)</script><a href=\"http://x\">out</a><rs-img src=\"../../etc/passwd\"><rs-link page=\"http://x\">x</rs-link>ok");
	EXPECT_EQ(page.html, "<div class=\"grid\" style=\"color: red;\">outxok</div>");
	EXPECT_TRUE(Has(page.removed, "script"));
	EXPECT_TRUE(Has(page.removed, "attribute onclick"));
	EXPECT_TRUE(Has(page.removed, "class evil"));
	EXPECT_TRUE(Has(page.removed, "style background (reaches outside)"));
	EXPECT_TRUE(Has(page.removed, "style position"));
	EXPECT_TRUE(Has(page.removed, "a"));
	EXPECT_TRUE(Has(page.removed, "rs-img outside the repository"));
}

TEST(RedSquirrelHtmlPage, ItTellsHtmlFromMarkdown)
{
	EXPECT_TRUE(LooksLikeHtml("\n  <rs-card size=\"wide\">x</rs-card>"));
	EXPECT_TRUE(LooksLikeHtml("<!DOCTYPE html><p>x</p>"));
	EXPECT_FALSE(LooksLikeHtml("# A heading\n\n<span style=\"color:red\">x</span>"));
}
