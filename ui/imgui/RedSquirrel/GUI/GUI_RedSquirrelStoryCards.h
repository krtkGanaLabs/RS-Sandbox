#pragma once

#include <functional>
#include <future>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

#include "RedSquirrelChat.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	class QuickModel;

	// A branch checked against its story (story_check's JSON): each requirement with its state chip and its evidence
	// as links (a symbol opens its Atlas page, a file opens in the reader), then the names the story uses that the
	// change leaves alone and the tests that reach it. Story text is drawn as plain text: it is data.
	struct StoryCheckLinks
	{
		std::function<void(const std::string& name)> openSymbol;
		std::function<void(const std::string& relPath)> openFile;
	};
	// onDraft: the "Draft PR description" button on the card's title line.
	void DrawStoryCheckCard(const RedSquirrelTheme& theme, const Json& check, const StoryCheckLinks& links, const std::function<void()>& onDraft = nullptr);

	// "#1145 · Motion profile - Improve ..." for a branch chip; empty when the copy knows no story for it.
	std::string StoryChipText(int story, const std::string& title, std::size_t maxTitle = 48);

	// The pull request description to start from (pr_draft's JSON): title and body to edit, Copy in one click, and
	// rewording by the quick model when RedSquirrel is connected and has one. The rewording runs off the UI thread.
	class GUI_RedSquirrelPullRequestDraft
	{
	public:
		void Open(const Json& draft);
		void Draw(const RedSquirrelTheme& theme, const std::shared_ptr<const QuickModel>& quick, bool connected);
		bool IsOpen() const { return open; }
		void Close() { open = false; }

	private:
		bool open = false;
		std::string title;
		std::string body;
		std::string facts;
		std::string instructions;
		std::string story;
		std::string note;      // the last thing that happened: copied, reworded, why rewording failed
		struct RewordSlot
		{
			std::mutex mutex;
			bool ready = false;
			std::optional<std::string> answer;   // set by the task, taken by Draw
		};
		std::shared_ptr<RewordSlot> rewording;   // non-null while a rewording is queued or running
		std::uint64_t rewordTask = 0;            // the TaskHub id, cancelled when the card closes
	};
}
