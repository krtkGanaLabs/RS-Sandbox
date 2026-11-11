#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelAtlasPage.h"

namespace redsquirrel
{
	// Where a written text sits, which also sets how long it may be. Like a grid of 12 columns: Wide takes the panel's
	// width (and scrolls past a height), Half takes 6, Small takes 4 and is one sentence on a small rounded card.
	enum class AtlasSlotSize
	{
		Wide,
		Half,
		Small,
	};

	const char* AtlasSlotSizeName(AtlasSlotSize size);
	AtlasSlotSize AtlasSlotSizeFromName(const std::string& name);
	int AtlasSlotWords(AtlasSlotSize size);

	// One place in the Atlas a model may write: what is shown there, where, and the facts the text may use. The
	// fingerprint is a hash of those facts: when the index changes them, the text is stale and is written again.
	struct AtlasSlot
	{
		std::string id;      // "overview", "overview.start", "part:<module>", "file:<path>"
		std::string title;   // the card's heading
		AtlasSlotSize size = AtlasSlotSize::Half;
		std::string place;   // told to the model: where its text appears
		std::string facts;
		std::string fingerprint;
	};

	struct AtlasWritten
	{
		std::string title;
		std::string text;     // Markdown: `names` in code font
		AtlasSlotSize size = AtlasSlotSize::Half;
		std::string model;
		std::int64_t writtenAt = 0;   // seconds since 1970
		std::string fingerprint;
	};

	// The slots of the whole repository, from its overview page: the overview, where to start, what to keep in mind, one small card per
	// main part (also shown wide at the top of that part's page). One model call writes them all.
	std::vector<AtlasSlot> AtlasRepositorySlots(const AtlasPage& overview, std::size_t maxParts = 12);
	// One file's slot, from its page: written when the file is opened and its text is missing or stale.
	std::vector<AtlasSlot> AtlasFileSlots(const AtlasPage& filePage);

	// The model's instructions (the same every time, so a provider can cache them) and the request for these slots.
	std::string AtlasWriterInstructions();
	std::string AtlasWriterRequest(const std::vector<AtlasSlot>& slots);
	int AtlasWriterTokenBudget(const std::vector<AtlasSlot>& slots);

	// The texts in a reply: each under its own "[id]" line. Unknown ids and empty texts are dropped; a text longer
	// than its size allows is cut at a word and ends in "...".
	std::map<std::string, std::string> ParseAtlasWriting(const std::string& reply, const std::vector<AtlasSlot>& slots);

	// The texts written for one repository, kept in a JSON file next to its autosave. Not thread-safe: one owner.
	class AtlasWrittenStore
	{
	public:
		void Load(const std::filesystem::path& file);
		bool Save() const;
		const std::filesystem::path& File() const { return file; }

		const AtlasWritten* Get(const std::string& id) const;
		void Put(const std::string& id, AtlasWritten written);
		bool Empty() const { return written.empty(); }
		std::size_t Size() const { return written.size(); }
		// The slots with no text yet, or whose facts changed since theirs was written.
		std::vector<AtlasSlot> Missing(const std::vector<AtlasSlot>& slots) const;

		// Adds the other store's texts for places this one has no text for: the repository's shared texts under the person's own.
		void AddMissing(const AtlasWrittenStore& other);
		bool Asked() const { return asked; }   // the person answered the "set up the Atlas" question
		void SetAsked(bool value) { asked = value; }

		Json ToJson() const;
		void FromJson(const Json& json);

	private:
		std::filesystem::path file;
		std::map<std::string, AtlasWritten> written;
		bool asked = false;
	};

	// Where the texts written for a repository are kept in a data folder (DefaultDataFolder() for the app).
	std::filesystem::path AtlasWrittenFileIn(const std::filesystem::path& dataFolder, const std::string& repositoryId);

	// Sends the system text, the request and a token budget to a model; nothing when it failed.
	using AtlasCompleter = std::function<std::optional<std::string>(const std::string& system, const std::string& request, int maxTokens)>;

	struct AtlasWriteResult
	{
		int written = 0;      // texts stored
		int asked = 0;        // slots sent to the model (0: all were current, no call made)
		std::string error;
	};

	// Writes the missing or stale slots in one call and stores what came back. The model is called only when
	// something is missing, so opening a page twice costs nothing.
	AtlasWriteResult WriteAtlasSlots(const std::vector<AtlasSlot>& slots, const AtlasCompleter& complete, const std::string& model,
		AtlasWrittenStore& store, std::int64_t now);
}
