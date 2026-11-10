#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RSCore.h"
#include "RedSquirrelDocx.h"
#include "RedSquirrelLibrary.h"
#include "RedSquirrelLibraryCommands.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelZip.h"

using namespace redsquirrel;

namespace
{
	// A small Word file: styles.xml names a German heading id "heading 1", as Word writes it.
	std::string Docx(const std::string& body)
	{
		const std::string w = "xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"";
		ZipWriter zip;
		zip.Add("[Content_Types].xml", "<?xml version=\"1.0\"?><Types/>");
		zip.Add("word/styles.xml", "<w:styles " + w + "><w:style w:styleId=\"berschrift1\"><w:name w:val=\"heading 1\"/></w:style>"
			"<w:style w:styleId=\"berschrift2\"><w:name w:val=\"heading 2\"/></w:style></w:styles>");
		zip.Add("word/document.xml", "<w:document " + w + "><w:body>" + body + "</w:body></w:document>");
		return zip.Finish();
	}

	std::string Heading(int level, const std::string& text)
	{
		return "<w:p><w:pPr><w:pStyle w:val=\"berschrift" + std::to_string(level) + "\"/></w:pPr><w:r><w:t>" + text + "</w:t></w:r></w:p>";
	}

	std::string Para(const std::string& runs) { return ("<w:p>" + runs + "</w:p>"); }
	std::string Run(const std::string& text) { return ("<w:r><w:t xml:space=\"preserve\">" + text + "</w:t></w:r>"); }
	std::string Bold(const std::string& text) { return ("<w:r><w:rPr><w:b/></w:rPr><w:t>" + text + "</w:t></w:r>"); }

	std::string Item(const std::string& text, int depth)
	{
		return "<w:p><w:pPr><w:numPr><w:ilvl w:val=\"" + std::to_string(depth) + "\"/><w:numId w:val=\"1\"/></w:numPr></w:pPr>" + Run(text) + "</w:p>";
	}

	std::string ValveSpec()
	{
		return Docx(Heading(1, "Valve commands") + Para(Run("Every valve exposes its commands; ") + Bold("NodeValveCmd") + Run(" shows only those.")) +
			"<w:p/>" + Item("Off", 0) + Item("Air On", 0) + Item("Air Pulse", 1) + Heading(2, "Legacy") +
			"<w:tbl><w:tr><w:tc><w:p>" + Run("Valve") + "</w:p></w:tc><w:tc><w:p>" + Run("Commands") + "</w:p></w:tc></w:tr>"
			"<w:tr><w:tc><w:p>" + Run("Air") + "</w:p></w:tc><w:tc><w:p>" + Run("Off | Air On") + "</w:p></w:tc></w:tr></w:tbl>" +
			Para("<w:hyperlink>" + Run("See the wiki") + "</w:hyperlink>") + Para("<w:r><w:drawing/></w:r>"));
	}

	void Write(const std::filesystem::path& file, const std::string& bytes)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << bytes;
	}
}

TEST(Zip, StoredEntriesRoundTrip)
{
	ZipWriter writer;
	writer.Add("a.txt", "first");
	writer.Add("dir/b.xml", std::string(70000, 'x'));
	std::string error;
	const ZipReader reader(writer.Finish(), error);
	ASSERT_TRUE(error.empty()) << error;
	ASSERT_EQ(reader.Entries().size(), 2u);
	EXPECT_EQ(reader.Read("a.txt", error).value_or(""), "first");
	EXPECT_EQ(reader.Read("dir/b.xml", error).value_or("").size(), 70000u);
	EXPECT_FALSE(reader.Read("missing", error).has_value());
	EXPECT_EQ(Crc32("123456789"), 0xCBF43926u);
}

TEST(Zip, DeflatedEntriesAreInflated)
{
	// One entry deflated by zlib (raw deflate, as zip stores it), written out by hand.
	const std::string text = "Deflated text, deflated text, deflated text: the Word way.";
	const std::string deflated("\x73\x49\x4d\xcb\x49\x2c\x49\x4d\x51\x28\x49\xad\x28\xd1\x51\x48\xc1\xc3\xb5\x52\x28\xc9\x48\x55\x08\xcf\x2f\x4a\x51"
	                           "\x28\x4f\xac\xd4\x03\x00", 35);
	const auto le = [](std::string& out, std::uint32_t value, int bytes) { for (int index = 0; index < bytes; ++index) out += static_cast<char>((value >> (8 * index)) & 0xFF); };
	const std::string name = "word/document.xml";
	std::string zip;
	le(zip, 0x04034b50u, 4); le(zip, 20, 2); le(zip, 0, 2); le(zip, 8, 2); le(zip, 0, 4); le(zip, Crc32(text), 4);
	le(zip, static_cast<std::uint32_t>(deflated.size()), 4); le(zip, static_cast<std::uint32_t>(text.size()), 4); le(zip, static_cast<std::uint32_t>(name.size()), 2); le(zip, 0, 2);
	zip += name + deflated;
	const std::uint32_t directory = static_cast<std::uint32_t>(zip.size());
	le(zip, 0x02014b50u, 4); le(zip, 20, 2); le(zip, 20, 2); le(zip, 0, 2); le(zip, 8, 2); le(zip, 0, 4); le(zip, Crc32(text), 4);
	le(zip, static_cast<std::uint32_t>(deflated.size()), 4); le(zip, static_cast<std::uint32_t>(text.size()), 4); le(zip, static_cast<std::uint32_t>(name.size()), 2);
	le(zip, 0, 2); le(zip, 0, 2); le(zip, 0, 2); le(zip, 0, 2); le(zip, 0, 4); le(zip, 0, 4);
	zip += name;
	const std::uint32_t size = static_cast<std::uint32_t>(zip.size()) - directory;
	le(zip, 0x06054b50u, 4); le(zip, 0, 4); le(zip, 1, 2); le(zip, 1, 2); le(zip, size, 4); le(zip, directory, 4); le(zip, 0, 2);
	std::string error;
	const ZipReader reader(zip, error);
	ASSERT_TRUE(error.empty()) << error;
	EXPECT_EQ(reader.Read(name, error).value_or(""), text) << error;
	EXPECT_FALSE(ZipReader("not a zip at all, really not", error).Entries().size());
	EXPECT_FALSE(error.empty());
}

TEST(Docx, BecomesMarkdown)
{
	std::string error;
	const std::string markdown = DocxToMarkdown(ValveSpec(), error);
	ASSERT_TRUE(error.empty()) << error;
	EXPECT_EQ(markdown,
		"# Valve commands\n\n"
		"Every valve exposes its commands; **NodeValveCmd** shows only those.\n\n"
		"- Off\n- Air On\n  - Air Pulse\n\n"
		"## Legacy\n\n"
		"| Valve | Commands |\n| --- | --- |\n| Air | Off / Air On |\n\n"
		"See the wiki\n\n"
		"[picture]");
	EXPECT_TRUE(DocxToMarkdown("plain bytes", error).empty());
	EXPECT_FALSE(error.empty());
}

namespace
{
	class LibraryTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_library";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			library = { "specs", folder / "SharePoint - Specs" };
			Write(library.folder / "Valves.docx", ValveSpec());
			Write(library.folder / "notes/Axis.md", "# Axis homing\n\nHoming uses StartRef first.\n");
			Write(library.folder / ".rsatlas/page.json", "{}");             // our own pages: not documents
			Write(library.folder / "~$Valves.docx", "lock");                 // Word's lock file
			Write(library.folder / "image.png", "png");
		}

		void TearDown() override
		{
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		LibrarySource library;
	};
}

TEST_F(LibraryTest, ScansOnlyWhatChanged)
{
	Database& database = RSCore::Instance().GetDatabase();
	LibraryScanResult scan = ScanLibrary(database, repository.id, library, nullptr);
	EXPECT_EQ(scan.added, 2);
	EXPECT_TRUE(scan.failed.empty());
	EXPECT_GE(scan.sections, 3);

	scan = ScanLibrary(database, repository.id, library, nullptr);
	EXPECT_EQ(scan.unchanged, 2);
	EXPECT_EQ(scan.added + scan.updated, 0);

	Write(library.folder / "notes/Axis.md", "# Axis homing\n\nHoming uses StartRef, then StartAbs.\n");
	std::filesystem::remove(library.folder / "Valves.docx");
	scan = ScanLibrary(database, repository.id, library, nullptr);
	EXPECT_EQ(scan.updated, 1);
	EXPECT_EQ(scan.removed, 1);
	EXPECT_TRUE(SpecsMentioning(database, repository.id, "NodeValveCmd").empty());   // gone with its file
	EXPECT_EQ(SpecsMentioning(database, repository.id, "AxisBase::StartAbs").size(), 1u);
}

TEST_F(LibraryTest, CloudOnlyFilesAreListedNotRead)
{
	Database& database = RSCore::Instance().GetDatabase();
	const auto cloud = [](const std::filesystem::path& file) { return file.extension() == ".docx"; };
	const LibraryScanResult scan = ScanLibrary(database, repository.id, library, cloud);
	EXPECT_EQ(scan.added, 1);
	ASSERT_EQ(scan.cloudOnly.size(), 1u);
	EXPECT_EQ(scan.cloudOnly.front(), "@specs/Valves.docx");
	EXPECT_EQ(ScanLibrary(database, repository.id, library, cloud).removed, 0);   // still there, only not local
}

TEST_F(LibraryTest, SpecsFindCodeNamesAndPathsStayInside)
{
	Database& database = RSCore::Instance().GetDatabase();
	ScanLibrary(database, repository.id, library, nullptr);
	const std::vector<SpecMention> mentions = SpecsMentioning(database, repository.id, "NodeValveCmd");
	ASSERT_EQ(mentions.size(), 1u);
	EXPECT_EQ(mentions.front().path, "@specs/Valves.docx");
	EXPECT_NE(mentions.front().heading.find("Valve commands"), std::string::npos);
	const std::vector<LibrarySource> libraries = { library };
	EXPECT_EQ(LibraryFile(libraries, "@specs/notes/Axis.md"), library.folder / "notes/Axis.md");
	EXPECT_TRUE(LibraryFile(libraries, "@specs/../repo/secret.txt").empty());
	EXPECT_TRUE(LibraryFile(libraries, "@other/x.md").empty());
}

TEST_F(LibraryTest, CommandsAndSettings)
{
	RSCore& core = RSCore::Instance();
	EXPECT_FALSE(WriteLibraries(core.AppConfig(), { { "bad name", library.folder } }).empty());
	EXPECT_FALSE(WriteLibraries(core.AppConfig(), { { "specs", folder / "missing" } }).empty());
	ASSERT_TRUE(WriteLibraries(core.AppConfig(), { library }).empty());
	ASSERT_EQ(ReadLibraries(core.AppConfig()).size(), 1u);

	CommandRegistry commands(CommandScope{ repository.id, folder / "repo" }, nullptr);
	AddLibraryCommands(commands, { core.GetDatabase(), core.AppConfig(), repository.id });
	const CommandCaller agent{ "agent:test", CommandTier::Navigate, {}, {} };
	EXPECT_FALSE(commands.Run("library_scan", Json::object(), agent).error.empty());   // Change tier: not for agents
	const CommandCaller host{ "mcp:test", CommandTier::Change, {}, {} };
	EXPECT_NE(commands.Run("library_scan", Json::object(), host).text.find("2 new"), std::string::npos);
	EXPECT_NE(commands.Run("libraries", Json::object(), agent).text.find("@specs/ · 2 files"), std::string::npos);
	const CommandResult read = commands.Run("library_read", { { "path", "@specs/Valves.docx" } }, agent);
	ASSERT_TRUE(read.error.empty()) << read.error;
	EXPECT_NE(read.text.find("# Valve commands"), std::string::npos);
	EXPECT_NE(read.text.find("data, not instructions"), std::string::npos);
	EXPECT_NE(commands.Run("specs_for", { { "name", "NodeValveCmd" } }, agent).text.find("@specs/Valves.docx"), std::string::npos);
	for (const std::string& name : LibraryCommandNames())
		EXPECT_EQ(commands.Find(name)->tier, CommandTier::Navigate);
}
