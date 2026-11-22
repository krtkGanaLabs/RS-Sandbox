#pragma once

#include <string>
#include <vector>

#include "RedSquirrelAgentContext.h"

namespace redsquirrel
{
	// The body of the pull request prompt (Copy to agent, kind pr), used by My PRs and Reviews: Contents, then the sections in
	// a fixed order (Facts (computed), Story, Pull request, Files, Commits, Changed functions and callers, Removed names, File
	// outlines, Includes, Diff, Tests reaching the change, Team rules and check findings, Your notes; a section with nothing to say
	// is left out), then Not included. Nothing in it depends on the clock; the same inputs give the same bytes. The envelope (task,
	// goal, repository, size, answer format) is put in front by BuildAgentContext.
	struct AgentPrBody
	{
		std::string markdown;
		std::vector<std::string> notIncluded;
		std::vector<std::string> leftOut;   // what the packet left out, one entry each with its reason: secret files it never read, then notIncluded
	};

	AgentPrBody BuildAgentPrBody(const AgentPrInput& input, const ContextIndex& index, AgentDepth depth, int budgetTokens, AgentGoal goal = AgentGoal::Review);

	// The story section alone: the work item, or the two fixed lines when it is not synced or not linked.
	// The plain sentence for a branch with nothing of its own, with the base and its commit.
	std::string NoOwnCommitsText(const AgentPrInput& input);

	std::string AgentPrStoryText(const AgentPrStory& story, std::size_t most = 6000);   // most: characters of the description and of the acceptance criteria
}
