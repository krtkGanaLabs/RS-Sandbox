#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RSCore.h"
#include "RedSquirrelMemoryCommands.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	class MemoryCommandsTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_memory";
			std::filesystem::remove_all(folder);
			Write("motion/Axis.cpp", "void Home() {}\n");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			commands = std::make_unique<CommandRegistry>(CommandScope{ repository.id, folder / "repo" }, nullptr);
			AddMemoryCommands(*commands, { core.GetDatabase(), core.Files(), repository.id, folder / "repo", folder / "data" });
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		void Write(const std::string& relPath, const std::string& text)
		{
			std::filesystem::create_directories((folder / "repo" / relPath).parent_path());
			std::ofstream(folder / "repo" / relPath, std::ios::binary) << text;
		}

		CommandResult Run(const std::string& name, const Json& arguments, CommandTier tier = CommandTier::Change)
		{
			return commands->Run(name, arguments, { "test", tier, {}, {} });
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		std::unique_ptr<CommandRegistry> commands;
	};
}

TEST_F(MemoryCommandsTest, RememberedFactsGoStaleWhenTheirFileChanges)
{
	const CommandResult remembered = Run("remember", { { "text", "Home always moves to zero first" }, { "path", "motion/Axis.cpp" } });
	ASSERT_EQ(remembered.error, "");
	EXPECT_EQ(Run("remember", { { "text", "x" }, { "path", "missing.cpp" } }).error, "No file missing.cpp in the repository");

	CommandResult recalled = Run("recall", { { "query", "HOME zero" } });
	EXPECT_NE(recalled.text.find("[fact] Home always moves to zero first (motion/Axis.cpp)"), std::string::npos);
	EXPECT_FALSE(recalled.data[0]["stale"].get<bool>());
	EXPECT_EQ(Run("recall", { { "query", "nothing like it" } }).text, "Nothing remembered about that");

	Write("motion/Axis.cpp", "void Home() { Move(0); }\n");
	recalled = Run("recall", Json::object());
	EXPECT_NE(recalled.text.find("changed since: stale"), std::string::npos);
	EXPECT_TRUE(recalled.data[0]["stale"].get<bool>());

	const std::string id = remembered.data["id"].get<std::string>();
	EXPECT_EQ(Run("forget", { { "id", id.substr(0, 8) } }).error, "");
	EXPECT_EQ(Run("recall", Json::object()).text, "Nothing remembered yet");
}

TEST_F(MemoryCommandsTest, OnlyAPersonSharesWithTheTeam)
{
	const std::string id = Run("remember", { { "text", "Use the simulation profile for tests" }, { "kind", "decision" } }).data["id"].get<std::string>();
	EXPECT_NE(Run("share_memory", { { "id", id } }).error, "");   // a Change caller cannot approve
	ASSERT_EQ(Run("share_memory", { { "id", id } }, CommandTier::Approve).error, "");
	EXPECT_TRUE(std::filesystem::exists(folder / "repo" / ".redsquirrel" / "team-memory.jsonl"));

	Run("forget", { { "id", id } });
	const CommandResult recalled = Run("recall", { { "query", "simulation" } });
	EXPECT_NE(recalled.text.find("[team decision] Use the simulation profile for tests"), std::string::npos);
	EXPECT_TRUE(recalled.data[0]["team"].get<bool>());
}

TEST_F(MemoryCommandsTest, AHandoffNamesTheFilesThatChangedSince)
{
	EXPECT_EQ(Run("handoff_load", Json::object()).error, "No handoffs yet");
	ASSERT_EQ(Run("handoff_save", { { "title", "Homing rework" }, { "text", "Done: Home. Open: limits." },
		{ "files", { "motion/Axis.cpp" } }, { "from", "claude" } }).error, "");
	Write("motion/Axis.cpp", "changed\n");

	const CommandResult loaded = Run("handoff_load", Json::object(), CommandTier::Navigate);
	ASSERT_EQ(loaded.error, "");
	EXPECT_NE(loaded.text.find("# Homing rework\nFrom claude"), std::string::npos);
	EXPECT_NE(loaded.text.find("- motion/Axis.cpp (changed since)"), std::string::npos);
	EXPECT_NE(Run("handoffs", Json::object(), CommandTier::Navigate).text.find("Homing rework  (claude)"), std::string::npos);
}

TEST_F(MemoryCommandsTest, PagesFromElsewhereLandInTheAtlasPersonalOrTeam)
{
	// A design document from the repository, for you; an agent's answer in a fence, for the team.
	Write("docs/Design.md", "# Design decisions\n\nWhy the index runs first.\n");
	CommandResult result = Run("import_page", { { "file", "docs/Design.md" } });
	ASSERT_TRUE(result.error.empty()) << result.error;
	ASSERT_EQ(result.data.size(), 1u);
	const NoteStore personal(folder / "data" / "Notes" / repository.id);
	ASSERT_EQ(personal.List().size(), 1u);
	EXPECT_EQ(personal.List().front().title, "Design decisions");

	result = Run("import_page", { { "text", "Here is the page:\n```markdown\n# Review of x\n\nLooks fine.\n```" }, { "place", "team" } });
	ASSERT_TRUE(result.error.empty()) << result.error;
	const NoteStore team(folder / "repo" / ".redsquirrel" / "atlas");
	ASSERT_EQ(team.List().size(), 1u);
	EXPECT_EQ(team.List().front().title, "Review of x");

	// An exported bundle comes back as one note per page.
	const std::string bundle = BundleMarkdown("Atlas", { { "One", "# One\n\nfirst" }, { "Two", "# Two\n\nsecond" } });
	result = Run("import_page", { { "text", bundle } });
	ASSERT_TRUE(result.error.empty()) << result.error;
	EXPECT_EQ(result.data.size(), 2u);
	EXPECT_EQ(personal.List().size(), 3u);
	EXPECT_FALSE(Run("import_page", { { "text", "  " } }).error.empty());
}

TEST_F(MemoryCommandsTest, ImportedPagesLoseControlCharactersKeepMarkupAsTextAndHaveASizeLimit)
{
	const std::string nasty = std::string("# Page\n\nbefore") + '\0' + "after\x01\x1B[31m \ttab\n<script>alert(1)</script> [x](javascript:alert(1)) <img src=x onerror=y>\n";
	CommandResult result = Run("import_page", { { "text", nasty } });
	ASSERT_TRUE(result.error.empty()) << result.error;
	const NoteStore personal(folder / "data" / "Notes" / repository.id);
	ASSERT_EQ(personal.List().size(), 1u);
	std::ifstream stream(folder / "data" / "Notes" / repository.id / (personal.List().front().id + ".md"), std::ios::binary);
	const std::string stored((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
	EXPECT_EQ(stored.find('\0'), std::string::npos);
	EXPECT_EQ(stored.find('\x01'), std::string::npos);
	EXPECT_EQ(stored.find('\x1B'), std::string::npos);
	EXPECT_NE(stored.find("beforeafter[31m \ttab\n"), std::string::npos) << "newline and tab stay";
	EXPECT_NE(stored.find("<script>alert(1)</script>"), std::string::npos) << "markup stays as text; nothing renders it";

	// Over the limit: refused with a message, from the text and from a file, and nothing is added.
	const std::string big = "# Big\n\n" + std::string(kMaxImportedBytes + 1, 'x');
	result = Run("import_page", { { "text", big } });
	EXPECT_NE(result.error.find("at most"), std::string::npos) << result.error;
	Write("docs/Big.md", big);
	result = Run("import_page", { { "file", "docs/Big.md" } });
	EXPECT_NE(result.error.find("at most"), std::string::npos) << result.error;
	EXPECT_EQ(personal.List().size(), 1u);
}
