#pragma once

#include <functional>
#include <string>
#include <utility>

#include "RedSquirrelGitStatus.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	class RedSquirrelBridge;

	// Parts shared by the PR panel, the Files tab and the Atlas: the branch picker, "Copy to agent"
	// with its size and its page switch, the git settings, and the start setup.

	// The current branch with its counts and the Fetch, Pull and Push buttons; the branch list under
	// it with a search box. Pull is greyed (the person pulls in their own tool, they may be mid-work)
	// and Push is locked in this phase. Returns the branch picked from the list, else empty.
	std::string DrawBranchCard(const RedSquirrelTheme& theme, GitWatcher& git, bool withList = true);

	// One line for the Files tab: branch, counts and a fetch button. A click opens the branch card as a popup.
	// Returns a branch picked there.
	std::string DrawBranchChip(const RedSquirrelTheme& theme, GitWatcher& git);

	// What the branch card and chip show under a branch: its story ("#1145 · title"). Set once by the PR panel.
	void SetBranchStoryNamer(std::function<std::string(const std::string& branch)> namer);
	std::string BranchStory(const std::string& branch);

	// What "Copy to agent" copies. full: Small or Full. askPage: with the request for an Atlas page back.
	using BriefMaker = std::function<std::string(bool full, bool askPage)>;

	// The "Copy to agent ≈ 12K" button and its popover: Small | Full, a switch for asking a page back
	// (remembered in brief_asks_page), Copy and Save .md. cacheKey names the content, so its size is
	// measured once and again only when the key changes. Returns true after a copy.
	// What every copied brief passes through: the prompt contexts' headers and footers. Set once by the window.
	void SetBriefWrapper(std::function<std::string(const std::string&)> wrap);
	// A brief through the wrapper (unchanged when none is set).
	std::string WrapBrief(const std::string& brief);

	// Puts a page into every brief as a context card, or takes it out again: a small toggle beside Copy to agent.
	// text is made only when added. Returns true when it changed.
	bool ContextCardButton(const RedSquirrelTheme& theme, const char* id, const std::string& key, const std::string& title,
		const std::function<std::string()>& text);

	bool AgentCopyButton(const RedSquirrelTheme& theme, const char* id, const std::string& cacheKey, const BriefMaker& make,
		const char* saveName = "brief");

	// The git settings as switch rows: automatic fetch and how often, pull and push (shown, not usable
	// here), review on branch switch. Used by the start setup and Settings › Mode & Git.
	void DrawGitSettings(const RedSquirrelTheme& theme, GitWatcher& git);

	// Applies the saved automatic fetch setting to the watcher.
	void ApplyGitSettings(GitWatcher& git);

	// The pop-up on start: one large switch for the mode, its meaning under it, and Advanced, which
	// opens the git settings in the same card. Shown at start while ask_at_start is yes.
	class GUI_RedSquirrelStartSetup
	{
	public:
		void OpenIfAsked();
		void Open() { wantOpen = true; }
		// modeChanged is called after the switch flips, so the window can rebuild its layout and models.
		void Draw(const RedSquirrelTheme& theme, GitWatcher& git, const std::function<void()>& modeChanged);
		// A recent item picked under "Continue where you left off"; taken once.
		std::string TakeContinue() { return std::exchange(continueKey, std::string()); }

	private:
		bool wantOpen = false;
		bool advanced = false;
		bool askAgain = true;
		std::string continueKey;
	};
}
