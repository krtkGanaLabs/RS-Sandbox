#pragma once

#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelAdo.h"
#include "RedSquirrelChangeSet.h"

namespace redsquirrel
{
	// The story number a branch carries: "story/1175-gripper-commands" → 1175, "feature/US-1175_x" → 1175,
	// "bug/1181" → 1181; 0 when the branch names none. The first number of 2 to 7 digits after a '/' or "US-".
	int StoryFromBranch(const std::string& branch);

	// How far the change shows a requirement. Seen and Partly are evidence, never proof: a person decides.
	enum class CriterionState { Seen, Partly, NotSeen, PersonsCall };
	const char* CriterionStateName(CriterionState state);   // "seen", "partly", "not seen", "a person's call"

	struct CriterionCheck
	{
		std::string text;                    // the requirement as the story words it
		std::string from;                    // "acceptance" or the scope heading it came from
		CriterionState state = CriterionState::NotSeen;
		std::vector<std::string> evidence;   // changed symbols, files or tests that match it
	};

	struct StoryCheck
	{
		int storyId = 0;
		std::string storyTitle;
		std::vector<CriterionCheck> criteria;
		std::vector<std::string> namedAndChanged;     // code names in the story that the change touches
		std::vector<std::string> namedNotChanged;     // code names in the story that exist but the change leaves alone
		std::vector<std::string> testsReaching;       // tests at the top of the changed code's caller paths
		std::vector<std::string> testFilesChanged;
	};

	// Checks a story's requirements against a change, without a model: the acceptance criteria and scope bullets of three words or more under
	// a scope heading ("Included", "Scope", "Requirements"; "Not included" is left out) are matched against the changed
	// symbols, files and tests by the code names and words they share. knownSymbol says whether a name the story uses
	// is in the index, so plain words are not mistaken for code.
	StoryCheck CheckStory(const ado::WorkItem& story, const ChangeSet& changeSet, const std::function<bool(const std::string&)>& knownSymbol);
	std::string StoryCheckToMarkdown(const StoryCheck& check);

	// A pull request description to start from: short and plain, the story's goal in a sentence, what changed, the
	// tests, the work item. Written from the facts alone; a model may reword it from PullRequestFacts.
	struct PullRequestDraft
	{
		std::string title;
		std::string body;
	};
	PullRequestDraft DraftPullRequest(const std::string& branch, const ado::WorkItem* story, const ChangeSet& changeSet, const StoryCheck* check);
	std::string PullRequestFacts(const std::string& branch, const ado::WorkItem* story, const ChangeSet& changeSet, const StoryCheck* check);
	extern const char* const pullRequestDraftInstructions;   // for the quick model: short, human, no boilerplate
}
