#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelThreads.h"

using namespace redsquirrel;

namespace
{
	std::filesystem::path LogFolder(const std::string& name)
	{
		const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("redsquirrel_actionlog_" + name);
		std::filesystem::remove_all(folder);
		std::filesystem::create_directories(folder);
		return folder;
	}

	std::string ReadAll(const std::filesystem::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	std::vector<std::string> Lines(const std::filesystem::path& file)
	{
		std::vector<std::string> lines;
		std::ifstream stream(file, std::ios::binary);
		std::string line;
		while (std::getline(stream, line))
			lines.push_back(line);
		return lines;
	}

	// 2026-11-18T12:00:00Z
	constexpr std::int64_t kNoon = 1795003200000LL;
	constexpr std::int64_t kDay = 86400000LL;

	// The log starts clean and ends stopped, whatever the test did.
	struct ActionLogFixture : ::testing::Test
	{
		std::atomic<std::int64_t> now{ kNoon };

		void Start(const std::filesystem::path& folder, std::size_t maxFileBytes = 5u * 1024u * 1024u, int maxAgeDays = 30)
		{
			ActionLogShutdown();
			ActionLogClearMemory();
			ActionLogSettings settings;
			settings.folder = folder;
			settings.maxFileBytes = maxFileBytes;
			settings.maxAgeDays = maxAgeDays;
			settings.clockMillis = [this] { return now.load(); };
			ActionLogConfigure(settings);
		}

		void TearDown() override
		{
			ActionLogShutdown();
			ActionLogClearMemory();
			ResetThreadChecksForTests();   // the test that played the UI thread gives it back
		}
	};

	ActionEntry Sample(const std::string& target)
	{
		ActionEntry entry;
		entry.source = ActionSource::Person;
		entry.kind = ActionKind::Outbound;
		entry.target = target;
		entry.result = "ok";
		entry.durationMillis = 12;
		entry.note = "sample";
		return entry;
	}
}

TEST_F(ActionLogFixture, EntryLineHasUtcAndLocalTimeAndAllFields)
{
	ActionEntry entry = Sample("dev.azure.com/org/_apis/x");
	entry.utcMillis = kNoon + 801;
	entry.localOffsetMinutes = 60;
	const nlohmann::json line = ActionEntryToJson(entry);
	EXPECT_EQ(line["t"], "2026-11-18T12:00:00.801Z");
	EXPECT_EQ(line["local"], "2026-11-18T13:00:00.801+01:00");
	EXPECT_EQ(line["source"], "person");
	EXPECT_EQ(line["kind"], "outbound");
	EXPECT_EQ(line["level"], "normal");
	EXPECT_EQ(line["target"], "dev.azure.com/org/_apis/x");
	EXPECT_EQ(line["result"], "ok");
	EXPECT_EQ(line["ms"], 12);
	EXPECT_EQ(line["note"], "sample");

	ActionEntry back;
	ASSERT_TRUE(ActionEntryFromJson(line, back));
	EXPECT_EQ(back.utcMillis, entry.utcMillis);
	EXPECT_EQ(back.localOffsetMinutes, 60);
	EXPECT_EQ(back.kind, ActionKind::Outbound);
	EXPECT_EQ(back.source, ActionSource::Person);
	EXPECT_EQ(back.target, entry.target);
}

TEST_F(ActionLogFixture, NegativeOffsetsAndForeignLinesAreHandled)
{
	ActionEntry entry = Sample("x");
	entry.utcMillis = kNoon;
	entry.localOffsetMinutes = -330;
	const nlohmann::json line = ActionEntryToJson(entry);
	EXPECT_EQ(line["local"], "2026-11-18T06:30:00.000-05:30");
	ActionEntry back;
	ASSERT_TRUE(ActionEntryFromJson(line, back));
	EXPECT_EQ(back.localOffsetMinutes, -330);
	EXPECT_FALSE(ActionEntryFromJson(nlohmann::json::parse(R"({"t":"yesterday"})"), back));
	EXPECT_FALSE(ActionEntryFromJson(nlohmann::json::parse(R"({"t":"2026-11-18T12:00:00.000Z","source":"robot","kind":"file"})"), back));
}

TEST_F(ActionLogFixture, SecretsAreHiddenInTargetResultAndNote)
{
	EXPECT_EQ(HideActionSecrets("git fetch https://user:tok3n@dev.azure.com/org/x"), "git fetch https://dev.azure.com/org/x");
	EXPECT_EQ(HideActionSecrets("-c http.extraheader=Authorization: Bearer abcdef123456"), "-c http.extraheader=Authorization: ***");
	EXPECT_EQ(HideActionSecrets("curl --password=hunter2 --token abc"), "curl --password=*** --token abc");
	EXPECT_EQ(HideActionSecrets("sent Bearer abcdefghijkl1234 now"), "sent Bearer *** now");
	EXPECT_EQ(HideActionSecrets("C:/repo/path/file.txt"), "C:/repo/path/file.txt");   // "path" is not "pat"

	const std::filesystem::path folder = LogFolder("secrets");
	Start(folder);
	ActionEntry entry = Sample("https://me:secret@host.example/a");
	entry.result = "failed: https://me:secret@host.example/a token=abc123";
	entry.note = "password: hunter2";
	ActionRecord(entry);
	ActionLogFlush();
	const std::string text = ReadAll(folder / "actions-2026-11-18.jsonl");
	EXPECT_EQ(text.find("secret"), std::string::npos);
	EXPECT_EQ(text.find("abc123"), std::string::npos);
	EXPECT_EQ(text.find("hunter2"), std::string::npos);
	EXPECT_NE(text.find("host.example/a"), std::string::npos);
	for (const ActionEntry& kept : ActionLogRecent())
		EXPECT_EQ(kept.target.find("secret"), std::string::npos);   // the memory copy is clean too
}

TEST_F(ActionLogFixture, WritesOneJsonLinePerEntryIntoTheDaysFile)
{
	const std::filesystem::path folder = LogFolder("lines");
	Start(folder);
	for (int count = 0; count < 3; ++count)
		ActionRecord(Sample("target " + std::to_string(count)));
	ActionLogFlush();
	const std::vector<std::string> lines = Lines(folder / "actions-2026-11-18.jsonl");
	ASSERT_EQ(lines.size(), 3u);
	for (const std::string& line : lines)
	{
		ActionEntry parsed;
		ASSERT_TRUE(ActionEntryFromJson(nlohmann::json::parse(line), parsed));
		EXPECT_EQ(parsed.utcMillis, kNoon);   // time comes from the clock when the entry has none
	}
	now = kNoon + kDay;
	ActionRecord(Sample("next day"));
	ActionLogFlush();
	EXPECT_EQ(Lines(folder / "actions-2026-11-19.jsonl").size(), 1u);
	EXPECT_EQ(Lines(folder / "actions-2026-11-18.jsonl").size(), 3u);
}

TEST_F(ActionLogFixture, WriterThreadIsNeitherTheCallerNorTheUiThread)
{
	MarkUiThread();
	const std::filesystem::path folder = LogFolder("writer");
	Start(folder);
	const std::thread::id writer = ActionLogWriterThread();
	EXPECT_NE(writer, std::thread::id());
	EXPECT_NE(writer, std::this_thread::get_id());
	EXPECT_TRUE(IsUiThread());   // this test thread plays the UI thread, and does not write
	ActionRecord(Sample("from the ui thread"));
	EXPECT_TRUE(ActionLogRecent().size() >= 1u);   // visible at once from memory
	ActionLogFlush();
	EXPECT_EQ(Lines(folder / "actions-2026-11-18.jsonl").size(), 1u);
}

TEST_F(ActionLogFixture, SourceFollowsTheThreadAndTheScope)
{
	Start(LogFolder("source"));
	std::thread worker([] { ActionRecord(Sample("")); });
	worker.join();
	ActionEntry background;
	background.kind = ActionKind::File;
	{
		ActionSourceScope chain(ActionSource::Chain);
		EXPECT_EQ(CurrentActionSource(), ActionSource::Chain);
		ActionRecord(background);
	}
	std::thread plain([&background] { ActionRecord(background); });
	plain.join();
	const std::vector<ActionEntry> kept = ActionLogRecent();
	ASSERT_EQ(kept.size(), 3u);
	EXPECT_EQ(kept[0].source, ActionSource::Person);       // the sample asked for Person
	EXPECT_EQ(kept[1].source, ActionSource::Chain);
	EXPECT_EQ(kept[2].source, ActionSource::Background);   // a worker thread with no scope
}

TEST_F(ActionLogFixture, QuietScopeKeepsDetailAndSuppressScopeDropsTheEntry)
{
	Start(LogFolder("quiet"));
	{
		ActionQuietScope quiet;
		ActionRecord(Sample("settings.json"));
	}
	{
		ActionSuppressScope suppressed;
		ActionRecord(Sample("the log's own file"));
	}
	ActionRecord(Sample("report.md"));
	const std::vector<ActionEntry> kept = ActionLogRecent();
	ASSERT_EQ(kept.size(), 2u);
	EXPECT_EQ(kept[0].level, ActionLevel::Detail);
	EXPECT_EQ(kept[1].level, ActionLevel::Normal);
}

TEST_F(ActionLogFixture, RotatesBySizeIntoNumberedFiles)
{
	const std::filesystem::path folder = LogFolder("rotate_size");
	Start(folder, 600);
	for (int count = 0; count < 12; ++count)
		ActionRecord(Sample("a target of some length to fill the file " + std::to_string(count)));
	ActionLogFlush();
	int files = 0;
	std::size_t total = 0;
	for (const std::filesystem::directory_entry& item : std::filesystem::directory_iterator(folder))
	{
		++files;
		EXPECT_LE(std::filesystem::file_size(item.path()), 600u);
		total += Lines(item.path()).size();
	}
	EXPECT_GT(files, 2);
	EXPECT_EQ(total, 12u);   // nothing lost by the move
	EXPECT_TRUE(std::filesystem::exists(folder / "actions-2026-11-18.1.jsonl"));
}

TEST_F(ActionLogFixture, DeletesDayFilesOlderThanTheAgeLimitAndKeepsForeignFiles)
{
	const std::filesystem::path folder = LogFolder("rotate_age");
	for (const char* name : { "actions-2026-10-01.jsonl", "actions-2026-10-30.jsonl", "actions-2026-11-17.jsonl", "notes.txt" })
		std::ofstream(folder / name) << "{}\n";
	Start(folder, 5u * 1024u * 1024u, 30);   // now is 2026-11-18: 10-01 is 48 days old, 10-30 is 19
	ActionLogFlush();
	EXPECT_FALSE(std::filesystem::exists(folder / "actions-2026-10-01.jsonl"));
	EXPECT_TRUE(std::filesystem::exists(folder / "actions-2026-10-30.jsonl"));
	EXPECT_TRUE(std::filesystem::exists(folder / "actions-2026-11-17.jsonl"));
	EXPECT_TRUE(std::filesystem::exists(folder / "notes.txt"));
}

TEST_F(ActionLogFixture, ReadsTheNewestEntriesBackAtStart)
{
	const std::filesystem::path folder = LogFolder("readback");
	Start(folder);
	for (int count = 0; count < 4; ++count)
		ActionRecord(Sample("run one " + std::to_string(count)));
	ActionLogFlush();
	now = kNoon + 5000;
	Start(folder);   // the next program start, a few seconds later
	ActionRecord(Sample("run two"));
	ActionLogFlush();
	const std::vector<ActionEntry> kept = ActionLogRecent();
	ASSERT_EQ(kept.size(), 5u);
	EXPECT_EQ(kept.front().target, "run one 0");
	EXPECT_EQ(kept.back().target, "run two");
}

TEST_F(ActionLogFixture, MemoryKeepsOnlyTheNewestEntries)
{
	ActionLogShutdown();
	ActionLogClearMemory();
	ActionLogSettings settings;
	settings.folder = LogFolder("memory");
	settings.memoryEntries = 3;
	ActionLogConfigure(settings);
	for (int count = 0; count < 5; ++count)
		ActionRecord(Sample("entry " + std::to_string(count)));
	const std::vector<ActionEntry> kept = ActionLogRecent();
	ASSERT_EQ(kept.size(), 3u);
	EXPECT_EQ(kept.front().target, "entry 2");
	EXPECT_EQ(ActionLogRecent(1).front().target, "entry 4");
}

TEST_F(ActionLogFixture, HostOfNamesTheRemoteWithoutCredentials)
{
	EXPECT_EQ(ActionHostOf("https://user:secret@dev.azure.com/org/project/_git/repo"), "dev.azure.com/org/project/_git/repo");
	EXPECT_EQ(ActionHostOf("git@github.com:org/repo.git"), "github.com/org/repo.git");
	EXPECT_EQ(ActionHostOf("ssh://git@host:22/x.git"), "host:22/x.git");
	EXPECT_EQ(ActionHostOf("C:\\repos\\x"), "");
	EXPECT_EQ(ActionHostOf("C:/repos/x"), "");
	EXPECT_EQ(ActionHostOf("/home/me/repo"), "");
	EXPECT_EQ(ActionHostOf("../sibling"), "");
	EXPECT_EQ(ActionHostOf("file:///srv/repo"), "");
}

TEST_F(ActionLogFixture, WithoutConfigureEntriesStayInMemoryOnly)
{
	ActionLogShutdown();
	ActionLogClearMemory();
	EXPECT_TRUE(ActionLogFolder().empty());
	ActionRecord(Sample("only in memory"));
	EXPECT_EQ(ActionLogRecent().size(), 1u);
	EXPECT_EQ(ActionLogWriterThread(), std::thread::id());
}

// Text that is not valid UTF-8 (a path or a process line in a code page) used to make the JSON dump throw on the writer thread,
// which ends the process. Now the bad bytes are replaced and the line is still written, and so is the next one.
TEST_F(ActionLogFixture, AnEntryWithInvalidUtf8IsWrittenWithReplacedBytesAndTheWriterGoesOn)
{
	const std::filesystem::path folder = LogFolder("badutf8");
	Start(folder);
	ActionRecord(Sample(std::string("C:/rep\xC3\x28/file.txt")));
	ActionRecord(Sample("a fine target"));
	ActionLogFlush();
	const std::vector<std::string> lines = Lines(folder / "actions-2026-11-18.jsonl");
	ASSERT_EQ(lines.size(), 2u);
	const nlohmann::json first = nlohmann::json::parse(lines[0]);
	EXPECT_NE(first.value("target", std::string()).find("file.txt"), std::string::npos);
	EXPECT_EQ(nlohmann::json::parse(lines[1]).value("target", std::string()), "a fine target");
}
