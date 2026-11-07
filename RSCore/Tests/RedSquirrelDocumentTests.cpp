#include <gtest/gtest.h>

#include "RedSquirrelDocumentSplitter.h"

using namespace redsquirrel;

TEST(RedSquirrelDocuments, HeadingsBecomeNestedSectionsAndFencesAreSkipped)
{
	const auto sections = SplitDocument(
		"Intro text\n"
		"# Building\n"
		"Needs CMake.\n"
		"## Windows ##\n"
		"```sh\n"
		"# not a heading\n"
		"```\n"
		"Setup\n"
		"-----\n"
		"Run setup.bat\n", "docs/BUILD.md", Language::Document);
	ASSERT_EQ(sections.size(), 4u);
	EXPECT_EQ(sections[0].heading, "BUILD.md");   // the text before the first heading
	EXPECT_EQ(sections[0].endLine, 1);
	EXPECT_EQ(sections[1].QualifiedName(), "Building");
	EXPECT_EQ(sections[1].body, "Needs CMake.");
	EXPECT_EQ(sections[2].QualifiedName(), "Building > Windows");
	EXPECT_EQ(sections[2].startLine, 4);
	EXPECT_EQ(sections[2].endLine, 7);
	EXPECT_EQ(sections[3].QualifiedName(), "Building > Setup");   // underlined: level 2
	EXPECT_EQ(sections[3].body, "Run setup.bat");
}

TEST(RedSquirrelDocuments, BuildFilesAndPlainTextStayWhole)
{
	EXPECT_EQ(SplitDocument("# a comment\nadd_library(core)\n", "CMakeLists.txt", Language::Build).size(), 1u);
	const auto plain = SplitDocument("just text\nmore\n", "notes.txt", Language::Document);
	ASSERT_EQ(plain.size(), 1u);
	EXPECT_EQ(plain[0].endLine, 2);
	EXPECT_TRUE(SplitDocument("", "empty.md", Language::Document).empty());
}
