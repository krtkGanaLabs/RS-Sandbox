#pragma once

#include <string>

#include "RedSquirrelChat.h"

namespace redsquirrel
{
	// What a Copy to agent button asks agent_context for, one place per kind of thing it sits on. The UI passes `arguments` to the
	// command (depth is added by the popover) and `cacheId` names the content, so the answer is reused until the id changes. The same
	// thing gives the same arguments and the same id wherever its button is drawn, so the packet's content id is stable too.
	struct AgentCopyRequest
	{
		std::string cacheId;
		Json arguments;
	};

	// An Atlas card (an Ask answer's, a result's): key is symbol:x, file:y or module:z.
	AgentCopyRequest AgentCopyForCard(const std::string& key);
	// A commit row or the commit on show (the hash as the history has it, full or short).
	AgentCopyRequest AgentCopyForCommit(const std::string& hash);
	// A branch row: the pull request prompt of that branch.
	AgentCopyRequest AgentCopyForBranch(const std::string& branch);
	// A search or grep hit: the lines around it (and the function they are in).
	AgentCopyRequest AgentCopyForCodeHit(const std::string& relPath, int line);
	// A finding of a Review or Fix job: the check, the place and its message.
	AgentCopyRequest AgentCopyForJobFinding(const std::string& check, const std::string& relPath, int line, const std::string& message);
}
