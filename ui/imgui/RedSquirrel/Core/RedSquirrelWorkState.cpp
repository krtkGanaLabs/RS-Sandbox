#include "RedSquirrelWorkState.h"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>

#include "RedSquirrelUiBackground.h"

namespace redsquirrel
{
	namespace
	{
		long long Now()
		{
			return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		}

		// One file write at a time, newest copy wins. Never destroyed: a write still queued at exit may run after statics end.
		std::mutex& WriteMutex()
		{
			static std::mutex* const mutex = new std::mutex;
			return *mutex;
		}

		// Beside and moved over, so a crash in the middle leaves the old file whole. False when it could not be written.
		bool WriteWorkFile(const std::filesystem::path& folder, const nlohmann::json& saved, std::uint64_t sequence)
		{
			static std::uint64_t newestWritten = 0;
			const std::scoped_lock lock(WriteMutex());
			if (sequence < newestWritten)
				return true;   // a newer copy is already on disk
			std::error_code error;
			std::filesystem::create_directories(folder, error);
			const std::filesystem::path temporary = folder / "work.json.tmp";
			{
				std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
				stream << saved.dump();
				if (!stream)
					return false;
			}
			std::filesystem::rename(temporary, folder / "work.json", error);
			if (error)
				return false;
			newestWritten = sequence;
			return true;
		}
	}

	WorkState& WorkState::Instance()
	{
		static WorkState state;
		return state;
	}

	void WorkState::Open(const std::filesystem::path& where)
	{
		if (where == folder)
			return;
		if (!folder.empty())
			SaveNow();
		folder = where;
		recent.clear();
		blobs = nlohmann::json::object();
		dirty = false;
		std::ifstream stream(folder / "work.json", std::ios::binary);
		std::stringstream text;
		text << stream.rdbuf();
		const nlohmann::json saved = nlohmann::json::parse(text.str(), nullptr, false);
		if (!saved.is_object())
			return;
		for (const nlohmann::json& item : saved.value("recent", nlohmann::json::array()))
			recent.push_back({ item.value("key", ""), item.value("kind", ""), item.value("title", ""), item.value("detail", ""), item.value("when", 0LL) });
		if (saved.contains("blobs") && saved.at("blobs").is_object())
			blobs = saved.at("blobs");
	}

	void WorkState::Touch(RecentItem item)
	{
		if (item.key.empty())
			return;
		if (item.title.empty())
			item.title = item.key.substr(item.key.find(':') + 1);   // never a card without a name
		item.when = Now();
		std::erase_if(recent, [&](const RecentItem& each) { return each.key == item.key; });
		recent.insert(recent.begin(), std::move(item));
		if (recent.size() > 60)
			recent.resize(60);
		dirty = true;
		changedAt = std::chrono::steady_clock::now();
	}

	std::vector<RecentItem> WorkState::Recent(const std::string& kind, std::size_t most) const
	{
		std::vector<RecentItem> found;
		for (const RecentItem& item : recent)
			if ((kind.empty() || item.kind == kind) && found.size() < most)
			{
				found.push_back(item);
				if (found.back().title.empty())
					found.back().title = item.key.substr(item.key.find(':') + 1);   // saved before titles were required
			}
		return found;
	}

	void WorkState::Put(const std::string& name, nlohmann::json value)
	{
		if (blobs.contains(name) && blobs.at(name) == value)
			return;
		blobs[name] = std::move(value);
		dirty = true;
		changedAt = std::chrono::steady_clock::now();
	}

	void WorkState::RememberPrompt(const std::string& kind, const std::string& text)
	{
		if (text.empty())
			return;
		// Cut at a character boundary: half a character is not UTF-8, and the file could not be written with it.
		std::size_t keep = (std::min)(text.size(), std::size_t(4000));
		while (keep > 0 && keep < text.size() && (static_cast<unsigned char>(text[keep]) & 0xC0) == 0x80)
			--keep;
		nlohmann::json kept = nlohmann::json::array();
		kept.push_back({ { "kind", kind }, { "text", text.substr(0, keep) }, { "when", Now() } });
		for (const nlohmann::json& prompt : Prompts())
			if (prompt.value("text", "") != text && kept.size() < 20)
				kept.push_back(prompt);
		Put("prompts", std::move(kept));
	}

	nlohmann::json WorkState::Prompts() const
	{
		const nlohmann::json prompts = Get("prompts");
		return (prompts.is_array() ? prompts : nlohmann::json::array());
	}

	nlohmann::json WorkState::ContextCards() const
	{
		const nlohmann::json cards = Get("contextCards");
		return (cards.is_array() ? cards : nlohmann::json::array());
	}

	bool WorkState::HasContextCard(const std::string& key) const
	{
		if (key.empty())
			return false;
		for (const nlohmann::json& card : ContextCards())
			if (card.value("key", "") == key)
				return true;
		return false;
	}

	void WorkState::AddContextCard(const std::string& title, const std::string& text, const std::string& key)
	{
		if (text.empty() || HasContextCard(key))
			return;
		nlohmann::json cards = ContextCards();
		cards.push_back({ { "title", title }, { "text", text.substr(0, 60000) }, { "key", key } });
		Put("contextCards", std::move(cards));
	}

	void WorkState::RemoveContextCard(std::size_t index)
	{
		nlohmann::json cards = ContextCards();
		if (index < cards.size())
			cards.erase(cards.begin() + static_cast<long>(index));
		Put("contextCards", std::move(cards));
	}

	void WorkState::RemoveContextCardFor(const std::string& key)
	{
		nlohmann::json cards = ContextCards();
		for (std::size_t index = 0; index < cards.size(); ++index)
			if (cards[index].value("key", "") == key)
			{
				cards.erase(cards.begin() + static_cast<long>(index));
				break;
			}
		Put("contextCards", std::move(cards));
	}

	std::string WorkState::ContextBlock() const
	{
		const nlohmann::json cards = ContextCards();
		if (cards.empty())
			return {};
		std::string block = "## Context\n\n";
		for (const nlohmann::json& card : cards)
			block += "### " + card.value("title", "Context") + "\n\n" + card.value("text", "") + "\n\n";
		return block;
	}

	nlohmann::json WorkState::Get(const std::string& name) const
	{
		return (blobs.contains(name) ? blobs.at(name) : nlohmann::json());
	}

	void WorkState::SaveIfDue()
	{
		// A couple of seconds after the last change, at most every few seconds while typing goes on.
		if (writeFailed->exchange(false))
			dirty = true;   // the last background write did not land: due again
		const auto now = std::chrono::steady_clock::now();
		const bool neverSaved = (savedAt == std::chrono::steady_clock::time_point{});
		if (folder.empty() || !dirty || (now - changedAt <= std::chrono::seconds(2) && !neverSaved && now - savedAt <= std::chrono::seconds(8)))
			return;
		dirty = false;
		savedAt = now;
		UiBackground::Instance().Post([target = folder, saved = SavedForm(), sequence = ++writeSequence, failed = writeFailed]
		{
			if (!WriteWorkFile(target, saved, sequence))
				failed->store(true);
		});
	}

	void WorkState::WaitForBackgroundWrites()
	{
		UiBackground::Instance().WaitIdle();
	}

	nlohmann::json WorkState::SavedForm() const
	{
		nlohmann::json items = nlohmann::json::array();
		for (const RecentItem& item : recent)
			items.push_back({ { "key", item.key }, { "kind", item.kind }, { "title", item.title }, { "detail", item.detail }, { "when", item.when } });
		return nlohmann::json{ { "recent", items }, { "blobs", blobs } };
	}

	void WorkState::SaveNow()
	{
		if (folder.empty() || !dirty)
			return;
		if (WriteWorkFile(folder, SavedForm(), ++writeSequence))
		{
			dirty = false;
			savedAt = std::chrono::steady_clock::now();
		}
	}

	std::string WorkState::LastSaved() const
	{
		if (savedAt == std::chrono::steady_clock::time_point{})
			return dirty ? "not saved yet" : "nothing to save";
		const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - savedAt).count();
		return ((dirty ? "saving... · saved " : "saved ") + (seconds < 60 ? std::to_string(seconds) + " s ago" : std::to_string(seconds / 60) + " min ago"));
	}
}
