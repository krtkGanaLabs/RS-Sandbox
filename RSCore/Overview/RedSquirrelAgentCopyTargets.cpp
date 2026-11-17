#include "RedSquirrelAgentCopyTargets.h"

#include <algorithm>

namespace redsquirrel
{
	namespace
	{
		constexpr int kLinesBeforeHit = 3;
		constexpr int kLinesAfterHit = 6;
	}

	AgentCopyRequest AgentCopyForCard(const std::string& key)
	{
		return { "card|" + key, Json{ { "kind", "symbol" }, { "key", key } } };
	}

	AgentCopyRequest AgentCopyForCommit(const std::string& hash)
	{
		return { "commit|" + hash, Json{ { "kind", "commit" }, { "key", hash } } };
	}

	AgentCopyRequest AgentCopyForBranch(const std::string& branch)
	{
		return { "branch|" + branch, Json{ { "kind", "pr" }, { "key", branch } } };
	}

	AgentCopyRequest AgentCopyForCodeHit(const std::string& relPath, int line)
	{
		const int first = (std::max)(1, line - kLinesBeforeHit);
		const int last = (std::max)(first, line + kLinesAfterHit);
		return { "hit|" + relPath + "|" + std::to_string(line), Json{ { "kind", "selection" }, { "path", relPath }, { "first_line", first }, { "last_line", last } } };
	}

	AgentCopyRequest AgentCopyForJobFinding(const std::string& check, const std::string& relPath, int line, const std::string& message)
	{
		return { "jobfinding|" + check + "|" + relPath + "|" + std::to_string(line),
			Json{ { "kind", "finding" }, { "check", check }, { "path", relPath }, { "line", line }, { "message", message } } };
	}
}
