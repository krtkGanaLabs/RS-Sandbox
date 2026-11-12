#include <gtest/gtest.h>

#include "RedSquirrelAtlasWriter.h"

using namespace redsquirrel;

namespace
{
	AtlasPage Overview()
	{
		AtlasPage page;
		page.kind = "overview";
		page.title = "llama.cpp";
		page.sentences = { "LLM inference in C/C++." };
		AtlasSection parts;
		parts.title = "Main parts";
		parts.rows.push_back({ "module", "ggml/src", "ggml/src", "Used by tests and tools", "", "", 0, "595 files · library", "ggml_context" });
		parts.rows.push_back({ "module", "src", "src", "Used by common", "", "", 0, "65 files · library", "llama_model" });
		page.sections.push_back(parts);
		return page;
	}
}

TEST(RedSquirrelAtlasWriter, OneCallWritesEverySlotAndASecondOpenCostsNothing)
{
	const std::vector<AtlasSlot> slots = AtlasRepositorySlots(Overview());
	ASSERT_EQ(slots.size(), 5u);   // overview, where to start, keep in mind, two parts
	EXPECT_EQ(slots[3].id, "part:ggml/src");
	EXPECT_EQ(slots[3].size, AtlasSlotSize::Small);

	int calls = 0;
	std::string sent;
	const AtlasCompleter model = [&](const std::string& system, const std::string& request, int budget) -> std::optional<std::string> {
		++calls;
		sent = request;
		EXPECT_NE(system.find("small: a small rounded card"), std::string::npos);   // it is told where each text goes
		EXPECT_GT(budget, 100);
		return std::string("[overview] `llama.cpp` runs language models on a PC.\n[overview.start]\nRead `src` first.\n[overview.watch] Graphs are built per call.\n[part:ggml/src] The tensor library.\n"
			"[part:src] The model loader.\n");
	};
	AtlasWrittenStore store;
	AtlasWriteResult result = WriteAtlasSlots(slots, model, "small", store, 100);
	EXPECT_EQ(result.error, "");
	EXPECT_EQ(result.written, 5);
	EXPECT_EQ(calls, 1);
	EXPECT_NE(sent.find("shown in the small card of the part ggml/src"), std::string::npos);
	ASSERT_NE(store.Get("overview.start"), nullptr);
	EXPECT_EQ(store.Get("overview.start")->text, "Read `src` first.");

	result = WriteAtlasSlots(slots, model, "small", store, 200);
	EXPECT_EQ(calls, 1);   // all current: no call
	EXPECT_EQ(result.asked, 0);

	AtlasPage changed = Overview();
	changed.sections[0].rows[1].meta = "70 files · library";   // the index changed one part: only that one goes again
	result = WriteAtlasSlots(AtlasRepositorySlots(changed), model, "small", store, 300);
	EXPECT_EQ(calls, 2);
	EXPECT_EQ(result.asked, 1);
	EXPECT_NE(sent.find("[part:src]"), std::string::npos);
	EXPECT_EQ(sent.find("[overview]"), std::string::npos);
}

TEST(RedSquirrelAtlasWriter, LongTextsAreCutAndUnknownIdsDropped)
{
	const std::vector<AtlasSlot> slots = AtlasRepositorySlots(Overview());
	std::string longText;
	for (int word = 0; word < 40; ++word)
		longText += "word ";
	const std::map<std::string, std::string> texts = ParseAtlasWriting("[part:src] " + longText + "\n[made:up] nothing\n[overview]\n\n", slots);
	ASSERT_EQ(texts.size(), 1u);   // the empty overview is dropped, the made-up id too
	const std::string& cut = texts.at("part:src");
	EXPECT_EQ(cut.substr(cut.size() - 3), "\xE2\x80\xA6");
	EXPECT_LT(cut.size(), longText.size());
}

TEST(RedSquirrelAtlasWriter, OneVeryLongWordIsCutToItsSlotToo)
{
	const std::vector<AtlasSlot> slots = AtlasRepositorySlots(Overview());
	const std::string oneWord(120000, 'x');
	const std::map<std::string, std::string> texts = ParseAtlasWriting("[part:src] " + oneWord + "\n[overview] " + oneWord + "\n", slots);
	ASSERT_EQ(texts.size(), 2u);
	const std::string& small = texts.at("part:src");   // a small slot: 18 words
	EXPECT_LE(small.size(), 18u * 12u + 3u);
	EXPECT_EQ(small.substr(small.size() - 3), "\xE2\x80\xA6");
	EXPECT_LE(texts.at("overview").size(), 90u * 12u + 3u);

	// A multi-byte character is never split by the cut.
	std::string accents;
	for (int index = 0; index < 400; ++index)
		accents += "\xC3\xA4";
	const std::string accented = ParseAtlasWriting("[part:src] " + accents + "\n", slots).at("part:src");
	ASSERT_GE(accented.size(), 3u);
	EXPECT_EQ(accented.substr(accented.size() - 3), "\xE2\x80\xA6");
	EXPECT_EQ((accented.size() - 3) % 2, 0u);

	// A short text stays as written, without a mark.
	EXPECT_EQ(ParseAtlasWriting("[part:src] Short text.\n", slots).at("part:src"), "Short text.");
}

TEST(RedSquirrelAtlasWriter, TheStoreKeepsTextsAndTheAnswerToTheQuestion)
{
	const std::filesystem::path file = std::filesystem::temp_directory_path() / "redsquirrel_atlas_written" / "written.json";
	std::filesystem::remove(file);
	AtlasWrittenStore store;
	store.Load(file);
	EXPECT_TRUE(store.Empty());
	store.SetAsked(true);
	store.Put("overview", { "What this repository is", "A `map`.", AtlasSlotSize::Wide, "small", 42, "abc" });
	ASSERT_TRUE(store.Save());
	AtlasWrittenStore again;
	again.Load(file);
	EXPECT_TRUE(again.Asked());
	ASSERT_NE(again.Get("overview"), nullptr);
	EXPECT_EQ(again.Get("overview")->size, AtlasSlotSize::Wide);
	EXPECT_EQ(again.Get("overview")->writtenAt, 42);
}

TEST(RedSquirrelAtlasWriter, TheRepositorysSharedTextsFillOnlyThePlacesThePersonHasNoTextFor)
{
	redsquirrel::AtlasWrittenStore mine;
	mine.Put("overview", { "What this repository is", "Mine.", redsquirrel::AtlasSlotSize::Wide, "claude", 1, "a" });
	redsquirrel::AtlasWrittenStore shared;
	shared.Put("overview", { "What this repository is", "Shared.", redsquirrel::AtlasSlotSize::Wide, "agent", 1, "a" });
	shared.Put("part:Src", { "Src", "The code.", redsquirrel::AtlasSlotSize::Small, "agent", 1, "b" });
	mine.AddMissing(shared);
	ASSERT_NE(mine.Get("overview"), nullptr);
	EXPECT_EQ(mine.Get("overview")->text, "Mine.");
	ASSERT_NE(mine.Get("part:Src"), nullptr);
	EXPECT_EQ(mine.Get("part:Src")->model, "agent");
}
