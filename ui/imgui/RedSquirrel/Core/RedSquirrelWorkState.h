#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// One thing the person worked on: a page, a file, a note, a review, a chat. Every first view (the Atlas home,
	// the Files tab, Memory, the start setup) shows the same list, so they always agree.
	struct RecentItem
	{
		std::string key;      // what opens it: "file:path", "symbol:name", "note:id", "review:branch", "chat:id"
		std::string kind;     // file, page, note, review, chat
		std::string title;
		std::string detail;
		long long when = 0;   // seconds since 1970
	};

	// What the person has open and has made, kept on disk while they work so a crash loses nothing: the recent
	// items, and named blobs the panels hand over (the notebook, the open tabs, built reviews, drafts). Saved a
	// few seconds after a change, written beside and moved over. One per repository. UI thread.
	class WorkState
	{
	public:
		static WorkState& Instance();
		~WorkState() { SaveNow(); }
		void Open(const std::filesystem::path& folder);   // the repository's autosave folder; loads what is there
		bool IsOpen() const { return !folder.empty(); }
		void Touch(RecentItem item);                       // to the front of the recent list
		std::vector<RecentItem> Recent(const std::string& kind = {}, std::size_t most = 8) const;
		void Put(const std::string& name, nlohmann::json value);
		nlohmann::json Get(const std::string& name) const;
		// Once a frame: when something changed and a moment has passed, takes a copy of what is kept and has the UI
		// background worker write it (the write is a disk flush and a virus scan on Windows; it must not stall a frame).
		void SaveIfDue();
		void SaveNow();   // written before it returns: exit, or switching to another repository
		std::string LastSaved() const;   // "saved 12 s ago", for the status line
		// Prompts the person sent or copied lately (a chat question, a brief for an agent), newest first, at most 20.
		void RememberPrompt(const std::string& kind, const std::string& text);
		nlohmann::json Prompts() const;   // [{kind, text, when}]
		// Context cards: pages and texts that go into every brief between the headers and the brief itself, until
		// taken out. key is what opens the source again ("symbol:x", "file:y"), empty for a card typed by hand.
		nlohmann::json ContextCards() const;   // [{title, text, key}]
		bool HasContextCard(const std::string& key) const;
		void AddContextCard(const std::string& title, const std::string& text, const std::string& key);
		void RemoveContextCard(std::size_t index);
		void RemoveContextCardFor(const std::string& key);
		std::string ContextBlock() const;   // the cards as Markdown, "" when there are none

		// For tests: blocks until every write handed to the background worker has finished.
		static void WaitForBackgroundWrites();

	private:
		nlohmann::json SavedForm() const;   // the recent items and blobs as they are written
		std::filesystem::path folder;
		std::vector<RecentItem> recent;
		nlohmann::json blobs = nlohmann::json::object();
		bool dirty = false;
		std::chrono::steady_clock::time_point changedAt{};
		std::chrono::steady_clock::time_point savedAt{};
		std::uint64_t writeSequence = 0;   // each copy handed out gets the next number; an older one never overwrites a newer
		std::shared_ptr<std::atomic<bool>> writeFailed = std::make_shared<std::atomic<bool>>(false);
	};
}
