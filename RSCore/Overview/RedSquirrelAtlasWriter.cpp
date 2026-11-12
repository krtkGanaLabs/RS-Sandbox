#include "RedSquirrelAtlasWriter.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "RedSquirrelHash.h"

namespace redsquirrel
{
	namespace
	{
		std::string Trim(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t\r\n");
			if (first == std::string::npos)
				return {};
			const std::size_t last = text.find_last_not_of(" \t\r\n");
			return text.substr(first, last - first + 1);
		}

		std::string Fingerprint(const std::string& facts)
		{
			Sha256 hash;
			hash.Update(facts);
			return hash.HexDigest().substr(0, 16);
		}

		AtlasSlot MakeSlot(std::string id, std::string title, AtlasSlotSize size, std::string place, std::string facts)
		{
			AtlasSlot slot{ std::move(id), std::move(title), size, std::move(place), std::move(facts), std::string() };
			slot.fingerprint = Fingerprint(slot.id + "\n" + slot.facts);
			return slot;
		}

		// The page's own words as facts: its title, sentences and the first rows of each section.
		std::string PageFacts(const AtlasPage& page, std::size_t rowsPerSection)
		{
			std::string facts = page.title + (page.subtitle.empty() ? "" : " (" + page.subtitle + ")") + "\n";
			for (const std::string& sentence : page.sentences)
				facts += sentence + "\n";
			for (const AtlasSection& section : page.sections)
			{
				facts += section.title + ":";
				for (std::size_t index = 0; index < section.rows.size() && index < rowsPerSection; ++index)
				{
					const AtlasRow& row = section.rows[index];
					facts += (index == 0 ? " " : "; ") + row.label + (row.detail.empty() ? "" : " - " + row.detail);
				}
				facts += "\n";
			}
			return facts;
		}

		// Cuts a text to its slot: at most the size's words, and at most 12 characters per word of the limit (one very long word
		// has no space to cut at). The cut ends in "…" and never splits a UTF-8 character.
		std::string Capped(const std::string& text, AtlasSlotSize size)
		{
			const int limit = AtlasSlotWords(size);
			const std::size_t maxChars = static_cast<std::size_t>(limit) * 12;
			std::istringstream words(text);
			std::string word;
			std::string kept;
			int count = 0;
			bool cut = false;
			while (words >> word)
			{
				if (count == limit)
				{
					cut = true;
					break;
				}
				kept += (count == 0 ? "" : " ") + word;
				++count;
				if (kept.size() > maxChars)
				{
					cut = true;
					break;
				}
			}
			if (kept.size() > maxChars)
			{
				std::size_t end = maxChars;
				while (end > 0 && (static_cast<unsigned char>(kept[end]) & 0xC0) == 0x80)
					--end;   // back to the start of a character
				const std::size_t space = kept.rfind(' ', end);
				kept.resize(space != std::string::npos && space > end / 2 ? space : end);
			}
			return (cut ? kept + "\xE2\x80\xA6" : kept);
		}
	}

	const char* AtlasSlotSizeName(AtlasSlotSize size)
	{
		return (size == AtlasSlotSize::Wide ? "wide" : size == AtlasSlotSize::Small ? "small" : "half");
	}

	AtlasSlotSize AtlasSlotSizeFromName(const std::string& name)
	{
		return (name == "wide" ? AtlasSlotSize::Wide : name == "small" ? AtlasSlotSize::Small : AtlasSlotSize::Half);
	}

	int AtlasSlotWords(AtlasSlotSize size)
	{
		return (size == AtlasSlotSize::Wide ? 90 : size == AtlasSlotSize::Small ? 18 : 45);
	}

	std::vector<AtlasSlot> AtlasRepositorySlots(const AtlasPage& overview, std::size_t maxParts)
	{
		std::vector<AtlasSlot> slots;
		const std::string facts = PageFacts(overview, 12);
		slots.push_back(MakeSlot("overview", "What this repository is", AtlasSlotSize::Wide,
			"the top of the Atlas overview, across the whole panel", facts));
		slots.push_back(MakeSlot("overview.start", "Where to start", AtlasSlotSize::Half,
			"a half-width card on the overview: which parts or classes a newcomer should read first, and why", facts));
		slots.push_back(MakeSlot("overview.watch", "Keep in mind", AtlasSlotSize::Half,
			"a half-width card beside Where to start: what to keep in mind before changing code here", facts));
		if (!overview.sections.empty())
		{
			const AtlasSection& parts = overview.sections.front();
			for (std::size_t index = 0; index < parts.rows.size() && index < maxParts; ++index)
			{
				const AtlasRow& row = parts.rows[index];
				slots.push_back(MakeSlot("part:" + row.name, row.label, AtlasSlotSize::Small,
					"the small card of the part " + row.label + " on the overview: what it is for",
					row.label + " (" + row.meta + "): " + row.detail + (row.extra.empty() ? "" : "; key classes: " + row.extra)));
			}
		}
		return slots;
	}

	std::vector<AtlasSlot> AtlasFileSlots(const AtlasPage& filePage)
	{
		if (!filePage.error.empty() || filePage.relPath.empty())
			return {};
		return { MakeSlot("file:" + filePage.relPath, "What this file is for", AtlasSlotSize::Half,
			"a half-width card at the top of the file's page", PageFacts(filePage, 20)) };
	}

	std::string AtlasWriterInstructions()
	{
		return "You write short texts for the Atlas, a map of a C++ repository that a developer reads in an app. "
			"Each text fills one place whose size is fixed:\n"
			"- wide: a block across the whole panel; 2 to 4 sentences, at most 90 words.\n"
			"- half: a half-width card; 1 or 2 sentences, at most 45 words.\n"
			"- small: a small rounded card; one sentence, at most 18 words.\n"
			"Use only the facts given and never invent names. Put names from the code in `backticks`. "
			"No headings, lists, greetings or questions. Answer with every text under its own line [id], "
			"in the order asked, and nothing else.";
	}

	std::string AtlasWriterRequest(const std::vector<AtlasSlot>& slots)
	{
		std::string request;
		std::string lastFacts;
		for (const AtlasSlot& slot : slots)
		{
			request += "[" + slot.id + "] size: " + AtlasSlotSizeName(slot.size) + "; shown in " + slot.place + ".\n";
			if (slot.facts == lastFacts)
				request += "Facts: as above.\n\n";
			else
				request += "Facts:\n" + slot.facts + "\n\n";
			lastFacts = slot.facts;
		}
		return request;
	}

	int AtlasWriterTokenBudget(const std::vector<AtlasSlot>& slots)
	{
		int words = 0;
		for (const AtlasSlot& slot : slots)
			words += AtlasSlotWords(slot.size) + 8;   // the [id] line and some slack
		return ((std::max)(200, (std::min)(words * 2, 6000)));   // a floor: some models spend tokens before the first word
	}

	std::map<std::string, std::string> ParseAtlasWriting(const std::string& reply, const std::vector<AtlasSlot>& slots)
	{
		std::map<std::string, const AtlasSlot*> byId;
		for (const AtlasSlot& slot : slots)
			byId[slot.id] = &slot;
		std::map<std::string, std::string> texts;
		const AtlasSlot* current = nullptr;
		std::string text;
		const auto finish = [&] {
			if (current != nullptr)
			{
				const std::string kept = Capped(Trim(text), current->size);
				if (!kept.empty())
					texts[current->id] = kept;
			}
			text.clear();
		};
		std::istringstream lines(reply);
		std::string line;
		while (std::getline(lines, line))
		{
			const std::string trimmed = Trim(line);
			if (trimmed.size() > 2 && trimmed.front() == '[' && trimmed.find(']') != std::string::npos)
			{
				const std::size_t close = trimmed.find(']');
				const auto found = byId.find(trimmed.substr(1, close - 1));
				if (found != byId.end())
				{
					finish();
					current = found->second;
					text = trimmed.substr(close + 1);   // a text may start on the [id] line itself
					continue;
				}
			}
			text += (text.empty() ? "" : " ") + trimmed;
		}
		finish();
		return texts;
	}

	void AtlasWrittenStore::AddMissing(const AtlasWrittenStore& other)
	{
		for (const auto& [id, text] : other.written)
			written.emplace(id, text);   // a text of its own stays
	}

	void AtlasWrittenStore::Load(const std::filesystem::path& where)
	{
		file = where;
		written.clear();
		asked = false;
		std::ifstream stream(file, std::ios::binary);
		std::stringstream text;
		text << stream.rdbuf();
		const Json saved = Json::parse(text.str(), nullptr, false);
		if (saved.is_object())
			FromJson(saved);
	}

	bool AtlasWrittenStore::Save() const
	{
		if (file.empty())
			return false;
		std::error_code error;
		std::filesystem::create_directories(file.parent_path(), error);
		std::filesystem::path temporary = file;
		temporary += ".tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			stream << ToJson().dump(1);
			if (!stream)
				return false;
		}
		std::filesystem::rename(temporary, file, error);
		return !error;
	}

	const AtlasWritten* AtlasWrittenStore::Get(const std::string& id) const
	{
		const auto found = written.find(id);
		return (found == written.end() ? nullptr : &found->second);
	}

	void AtlasWrittenStore::Put(const std::string& id, AtlasWritten text)
	{
		written[id] = std::move(text);
	}

	std::vector<AtlasSlot> AtlasWrittenStore::Missing(const std::vector<AtlasSlot>& slots) const
	{
		std::vector<AtlasSlot> missing;
		for (const AtlasSlot& slot : slots)
		{
			const AtlasWritten* text = Get(slot.id);
			if (text == nullptr || text->fingerprint != slot.fingerprint)
				missing.push_back(slot);
		}
		return missing;
	}

	Json AtlasWrittenStore::ToJson() const
	{
		Json slots = Json::object();
		for (const auto& [id, text] : written)
			slots[id] = { { "title", text.title }, { "text", text.text }, { "size", AtlasSlotSizeName(text.size) }, { "model", text.model },
				{ "at", text.writtenAt }, { "fp", text.fingerprint } };
		return { { "asked", asked }, { "slots", slots } };
	}

	void AtlasWrittenStore::FromJson(const Json& json)
	{
		asked = json.value("asked", false);
		written.clear();
		const Json slots = json.value("slots", Json::object());
		for (auto item = slots.begin(); item != slots.end(); ++item)
			if (item.value().is_object())
				written[item.key()] = { item.value().value("title", ""), item.value().value("text", ""),
					AtlasSlotSizeFromName(item.value().value("size", "half")), item.value().value("model", ""),
					item.value().value("at", std::int64_t(0)), item.value().value("fp", "") };
	}

	AtlasWriteResult WriteAtlasSlots(const std::vector<AtlasSlot>& slots, const AtlasCompleter& complete, const std::string& model,
		AtlasWrittenStore& store, std::int64_t now)
	{
		AtlasWriteResult result;
		const std::vector<AtlasSlot> missing = store.Missing(slots);
		result.asked = static_cast<int>(missing.size());
		if (missing.empty())
			return result;
		if (!complete)
		{
			result.error = "No model is connected.";
			return result;
		}
		const std::optional<std::string> reply = complete(AtlasWriterInstructions(), AtlasWriterRequest(missing), AtlasWriterTokenBudget(missing));
		if (!reply)
		{
			result.error = "The model gave no answer.";
			return result;
		}
		for (const auto& [id, text] : ParseAtlasWriting(*reply, missing))
			for (const AtlasSlot& slot : missing)
				if (slot.id == id)
				{
					store.Put(id, { slot.title, text, slot.size, model, now, slot.fingerprint });
					++result.written;
				}
		return result;
	}

	std::filesystem::path AtlasWrittenFileIn(const std::filesystem::path& dataFolder, const std::string& repositoryId)
	{
		return (dataFolder / "Atlas" / repositoryId / "written.json");
	}
}
