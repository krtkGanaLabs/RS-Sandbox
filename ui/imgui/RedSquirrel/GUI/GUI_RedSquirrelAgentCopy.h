#pragma once

#include <utility>
#include <vector>
#include <functional>
#include <string>

#include "RedSquirrelAgentContext.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Copy to agent: the one shared button (Small | Large) that copies only the context a thing needs, as Markdown, for an
	// external agent while RedSquirrel is offline. The text comes from the agent_context command (RSCore), asked in the
	// background; the size on the tooltip is the size that is copied. The same path serves the agent.copy action.
	void AttachAgentCopy(RedSquirrelBridge& bridge);
	void AgentCopyOnEvent(const Event& event);
	// Once per frame: finishes a clipboard write that another program blocked.
	void AgentCopyPump();

	// What a Copy to agent button may offer besides Small | Large and Copy now. All of it lives in the one shared popover.
	//   pageRequest: when set, the popover has the switch "Ask the agent for an Atlas page" (remembered in brief_asks_page) and its text
	//                (a "## What to send back" section) goes into the copy before the Content id line when the switch is on.
	//   saveName:    when set, the popover has "Save .md": the copy goes to RedSquirrel's Share folder as <saveName>.md and its path to the clipboard.
	//   local:       when set, the text comes from here (large or not) and not from agent_context, for things the command does not know.
	struct AgentCopyExtras
	{
		std::function<std::string()> pageRequest;
		std::string saveName;
		std::function<std::string(bool large)> local;
	};

	// The arguments of agent_context without depth (kind, key, path, ...), made only when the context is asked for. cacheId
	// names the content, so the answer is reused until the id changes or half a minute passes. compact: an icon only.
	// Returns true after a copy.
	bool CopyToAgentButton(const RedSquirrelTheme& theme, const char* id, const std::string& cacheId, const std::function<Json()>& arguments, bool compact = false,
		const AgentCopyExtras& extras = AgentCopyExtras());

	// One answer of agent_context as the shared buttons keep it, by the arguments and the size. The Agent card reads these too, so a button and
	// the card on one page never ask twice for the same packet. UI thread.
	struct AgentCopySlot
	{
		bool waiting = false;
		bool ok = false;
		std::string error;
		std::string markdown;        // with its "Content id:" line
		std::string title;
		std::string kind;            // symbol, pr, conflict, ...
		int tokens = 0;
		int budget = 0;
		std::vector<std::string> notIncluded;
		std::string depth;           // small, large
		AgentOrigin origin;
		std::string notes;
		double asked = -1000.0;
	};

	// The slot of a thing at one size, asked in the background when it is older than half a minute (the same cache as CopyToAgentButton).
	// goalTest: the pull request packet asks for tests, not for a review.
	const AgentCopySlot& AgentCopySlotFor(const std::string& cacheId, bool large, bool goalTest, const std::function<Json()>& arguments, const AgentCopyExtras& extras);
	// Puts `markdown` (the slot's text, or the same with parts left out) on the clipboard like the button does, with the page request at its end.
	void AgentCopyPutText(const AgentCopySlot& slot, const std::string& markdown, const std::string& pageRequest);
	// Writes it to RedSquirrel's Share folder as <name>.md (on the Interactive lane) and puts the file's path on the clipboard; returns the path.
	std::string AgentCopySaveShared(const AgentCopySlot& slot, const std::string& markdown, const std::string& pageRequest, const std::string& name);

	// The page header (Blocks PageHeader) with Copy to agent (Small | Large) at its right end: the pull request prompt of `branch`, with the
	// person's notes. canCopy false draws the plain header (nothing to copy yet). cacheId names the content (see CopyToAgentButton).
	void PageHeaderWithAgentCopy(const RedSquirrelTheme& theme, const char* icon, const char* title, const char* oneLine, bool canCopy, const std::string& cacheId, const std::string& branch,
		const std::string& notes);

	// agent.copy: asks for the context and puts it on the clipboard when it arrives. Returns the reason it cannot, else empty.
	std::string AgentCopyStart(const Json& arguments);
	// The last clipboard copy by the action or the button, for scripts and tests.
	std::string AgentCopyLastKind();
	// agent_copy_last: "waiting", "ok" or "failed:<reason>" for the last agent.copy (absent before the first).
	Json AgentCopyStateJson();
	// The Ask panel's "In context" items (title, text) as one agent prompt, copied to the clipboard.
	std::string AgentCopyContext(const std::vector<std::pair<std::string, std::string>>& items, const std::string& sessionName, const std::string& question = {});
}
