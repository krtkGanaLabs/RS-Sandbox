#pragma once

#include <functional>
#include <string>

#include "RedSquirrelBridge.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Copy to agent: the one shared button (Small | Large) that copies only the context a thing needs, as Markdown, for an
	// external agent while RedSquirrel is offline. The text comes from the agent_context command (RSCore), asked in the
	// background; the size on the tooltip is the size that is copied. The same path serves the agent.copy action.
	void AttachAgentCopy(RedSquirrelBridge& bridge);
	void AgentCopyOnEvent(const Event& event);

	// The arguments of agent_context without depth (kind, key, path, ...), made only when the context is asked for. cacheId
	// names the content, so the answer is reused until the id changes or half a minute passes. compact: an icon only.
	// Returns true after a copy.
	bool CopyToAgentButton(const RedSquirrelTheme& theme, const char* id, const std::string& cacheId, const std::function<Json()>& arguments, bool compact = false);

	// agent.copy: asks for the context and puts it on the clipboard when it arrives. Returns the reason it cannot, else empty.
	std::string AgentCopyStart(const Json& arguments);
	// The last clipboard copy by the action or the button, for scripts and tests.
	std::string AgentCopyLastKind();
}
