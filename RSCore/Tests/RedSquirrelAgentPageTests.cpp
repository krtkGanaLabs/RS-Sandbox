#include <filesystem>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "RedSquirrelAgentPage.h"
#include "RedSquirrelHash.h"

using namespace redsquirrel;

namespace
{
	const char* const kPage =
		"---\nsource: src/Axis.cpp\nsha256: ABC123\nmade_by: agent (Haiku), from the code at this hash\n---\n# Axis.cpp\n"
		"**In one line:** Moves one axis to a target.\n\n## How it works\n- `Move` checks the limit.\n\n## Who uses it\n- `Motion.cpp` calls `Move`.\n\n## Watch out for\n- Not thread safe.\n";
}

// The front matter, the lead sentence and the three sections are read; the page's own title line and the front matter are not text.
TEST(RedSquirrelAgentPage, TheFrontMatterAndTheSectionsAreParsed)
{
	const AgentPage page = ParseAgentPage(kPage);
	ASSERT_TRUE(page.found);
	EXPECT_EQ(page.source, "src/Axis.cpp");
	EXPECT_EQ(page.sha256, "abc123");
	EXPECT_EQ(page.madeBy, "agent (Haiku), from the code at this hash");
	EXPECT_EQ(page.oneLine, "Moves one axis to a target.");
	ASSERT_EQ(page.sections.size(), 3u);
	EXPECT_EQ(page.sections[0].title, "How it works");
	EXPECT_EQ(page.sections[0].markdown, "- `Move` checks the limit.");
	EXPECT_EQ(page.sections[1].title, "Who uses it");
	EXPECT_EQ(page.sections[2].title, "Watch out for");
	EXPECT_EQ(page.sections[2].markdown, "- Not thread safe.");
}

TEST(RedSquirrelAgentPage, CarriageReturnsDoNotChangeTheParse)
{
	std::string crlf;
	for (const char letter : std::string(kPage))
		crlf += letter == '\n' ? std::string("\r\n") : std::string(1, letter);
	const AgentPage page = ParseAgentPage(crlf);
	EXPECT_EQ(page.sections.size(), 3u);
	EXPECT_EQ(page.oneLine, "Moves one axis to a target.");
	EXPECT_EQ(page.sha256, "abc123");
}

TEST(RedSquirrelAgentPage, ATextWithoutFrontMatterOrSectionsIsNotAPage)
{
	EXPECT_FALSE(ParseAgentPage("just some words\nand more\n").found);
	EXPECT_FALSE(ParseAgentPage("").found);
}

TEST(RedSquirrelAgentPage, TheHashStateIsCurrentOutOfDateOrUnknown)
{
	AgentPage page;
	page.sha256 = "abc";
	EXPECT_EQ(AgentPageStateFor(page, "ABC"), AgentPageState::Current);
	EXPECT_EQ(AgentPageStateFor(page, "def"), AgentPageState::OutOfDate);
	EXPECT_EQ(AgentPageStateFor(page, ""), AgentPageState::Unknown);
	page.sha256.clear();
	EXPECT_EQ(AgentPageStateFor(page, "abc"), AgentPageState::Unknown);
}

// The page of a file is found at .redsquirrel/atlas/<path>.md and its hash compared with the file's, also when the working
// tree has CR LF line ends; a changed file is out of date; no page, no card.
TEST(RedSquirrelAgentPage, ALoadedPageKnowsWhetherItMatchesTheFile)
{
	const std::filesystem::path root = std::filesystem::temp_directory_path() / "redsquirrel_agent_page";
	std::error_code error;
	std::filesystem::remove_all(root, error);
	std::filesystem::create_directories(root / "src", error);
	std::filesystem::create_directories(root / ".redsquirrel" / "atlas" / "src", error);
	const std::string source = "int Move()\n{\n\treturn 1;\n}\n";
	Sha256 hash;
	hash.Update(source);
	const std::string digest = hash.HexDigest();
	{ std::ofstream(root / "src" / "Axis.cpp", std::ios::binary) << source; }
	{ std::ofstream(AgentPagePath(root, "src/Axis.cpp"), std::ios::binary) << "---\nsource: src/Axis.cpp\nsha256: " << digest << "\nmade_by: agent\n---\n**In one line:** Moves.\n## How it works\n- `Move`.\n"; }

	EXPECT_EQ(LoadAgentPage(root, "src/Axis.cpp").state, AgentPageState::Current);
	EXPECT_EQ(LoadAgentPage(root, "src/Axis.cpp").page.sections.size(), 1u);

	{ std::ofstream(root / "src" / "Axis.cpp", std::ios::binary) << "int Move()\r\n{\r\n\treturn 1;\r\n}\r\n"; }
	EXPECT_EQ(LoadAgentPage(root, "src/Axis.cpp").state, AgentPageState::Current);

	{ std::ofstream(root / "src" / "Axis.cpp", std::ios::binary) << "int Move() { return 2; }\n"; }
	EXPECT_EQ(LoadAgentPage(root, "src/Axis.cpp").state, AgentPageState::OutOfDate);

	EXPECT_FALSE(LoadAgentPage(root, "src/Other.cpp").page.found);
	std::filesystem::remove_all(root, error);
}
