#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"
#include "RedSquirrelStoryCheck.h"

namespace redsquirrel
{
	struct StorySources
	{
		Database& database;
		std::string repositoryId;
		std::filesystem::path root;
		double minConfidence = 0.4;
	};

	// A branch against its story, without a model (area "review", Navigate). The story is the one its pull request
	// links in the Azure DevOps copy, else the number in the branch's name ("story/1175-..."), else the one asked for.
	//   story_check   each requirement of the story as seen, partly, not seen or a person's call, with the evidence
	//   pr_draft      a pull request title and description from the change and the story, plain and short
	void AddStoryCommands(CommandRegistry& registry, const StorySources& sources);
	const std::vector<std::string>& StoryCommandNames();

	// The commands' JSON, shared with the app (its tour builds both from the demo story the same way).
	Json StoryCheckData(const StoryCheck& check, const std::string& branch, const std::string& base);
	Json PullRequestDraftData(const std::string& branch, const ado::WorkItem* story, const std::string& storyNote, const ChangeSet& changeSet, const StoryCheck* check);
}
