#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "RedSquirrelAppSettings.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	struct PrContextSources
	{
		Database& database;
		std::string repositoryId;
		std::filesystem::path root;
		double minConfidence = 0.4;
		std::function<std::string()> guidelines;   // the pinned guidelines page (Markdown); empty when there is none
	};

	// The guidelines page of the Wiki settings (wiki_folder, wiki_guidelines), read on every call.
	std::function<std::string()> GuidelinesReader(AppConfigStore& config, const std::filesystem::path& root);

	// pr_context (area "review", Navigate): the packet of a pull request in one answer, the same the app's My PRs and Reviews
	// pages build. Arguments: branch (empty: checked out) or pr (id), flow (Review, Self-review, Describe, Test plan, Risk check or a
	// flow of .redsquirrel/flows/pr), depth (small, full), budget (tokens, 0 for the depth's own), checks_level (0 to 3).
	// The text is the packet as Markdown; the data is the packet JSON (schema "packet").
	void AddPrContextCommands(CommandRegistry& registry, const PrContextSources& sources);

	// The checks card: the findings of the changed lines at a level, as the My PRs Checks page copies them.
	std::string ChecksMarkdown(const std::filesystem::path& root, const std::string& branch, int level,
		const std::vector<std::pair<std::string, std::string>>& filesWithPatch);
}
