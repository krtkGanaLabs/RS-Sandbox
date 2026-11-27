#pragma once

#include <functional>
#include <string>
#include <vector>

#include "GUI_RedSquirrelAgentCopy.h"
#include "GUI_RedSquirrelUiCall.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// The Agent card: one widget for Code, Git, PR and Tests (the AgentCard mockup). Compact by default: an Ask field with Ask, and
	// "Copy to agent · <size> · <tokens>" as a split button. The arrow (tooltip "Advanced") opens two levels under it:
	//   1 Packet   Small | Large | Custom, every part of the packet as a switch with its size, the budget bar, the template, Preview.
	//   2 Route    where the packet goes: Clipboard and Shared folder work now; Copilot (MCP), Approved API and Local model are
	//              greyed with the reason and "Settings ›"; the playbook that wraps it; "Remember for <page>".
	// The text and the token count come from the same agent_context slots as every Copy to agent button (AgentCopySlotFor), and the
	// parts are the "## " sections of that text, so a switch changes exactly what is copied. Size, switches and route are remembered
	// per page (code, git, pr, tests) in UserData/prompts.json under "agent_card". Nothing here blocks the UI thread.
	enum class AgentCardLayout { Card, Row };   // Card: titled, the Ask field above its buttons (docked on PR); Row: one line (Git's commit header)

	struct AgentCardOptions
	{
		std::string page;                       // "code", "git", "pr", "tests": what is remembered
		std::string pageLabel;                  // "PR": "Remember for PR"
		std::string subject;                    // "pull request": "Ask about this pull request"
		std::string placeholder;                // the Ask field's hint, also the question Ask sends when the field is empty
		std::string templateName;               // "Review": what the packet asks the agent to do (PR also offers Test)
		std::string contextTitle;               // the card's name in Ask's "In context" list
		std::string saveName;                   // the file name in the Share folder, without .md
		std::vector<std::string> chips;         // "!1173", "7 files": what the card is about
		std::string cacheId;                    // names the content, as for CopyToAgentButton
		std::function<Json()> arguments;        // the arguments of agent_context without depth
		AgentCopyExtras extras;                 // the Atlas-page request and a local text, as for CopyToAgentButton
		AgentCardLayout layout = AgentCardLayout::Card;
		bool eager = true;                      // false: the packet is asked for only once the mouse is on the buttons or the card is open (a page whose arguments are heavy to make)
		UiCall uiCall;                          // opens Settings pages and the Ask place (the default one below when empty)
		std::function<void(const std::string& question)> prefill;   // puts the question in the chat box (the chat's own Prefill)
	};

	// The options of a page with its defaults: code (Explain), git (What changed), pr (Review), tests (Why it failed).
	AgentCardOptions AgentCardPage(const std::string& page, const std::string& cacheId, std::function<Json()> arguments);

	// Draws the card where the cursor is. Returns true after a copy. Draws nothing when handing a question to an agent is off.
	bool AgentCard(const RedSquirrelTheme& theme, const char* id, const AgentCardOptions& options);

	// Docks the card at the right of the page's content: the content goes between the two calls. fillHeight: the left side takes the
	// height that is left (a page with a scrolling body of its own), else it grows with its content. Returns false when the window is too
	// narrow: the card is drawn in a row here instead and EndAgentCardDock must not be called.
	bool BeginAgentCardDock(const RedSquirrelTheme& theme, const char* id, const AgentCardOptions& options, bool fillHeight = false);
	void EndAgentCardDock(const RedSquirrelTheme& theme);

	// For call sites that have no UiCall of their own; the main window sets it once.
	void AgentCardSetUiCall(UiCall call);

	// agent_card_* for ui_state: page, size, open, tab, parts, off (switched off), tokens, full_tokens, shrunk, remember, route, asked (hand-offs to Ask).
	Json AgentCardStateJson();
}
