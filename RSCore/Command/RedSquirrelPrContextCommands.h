#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include "RedSquirrelAppSettings.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	class GitRunCache;

	struct PrContextSources
	{
		Database& database;
		std::string repositoryId;
		std::filesystem::path root;
		double minConfidence = 0.4;
		std::function<std::string()> guidelines;   // the pinned guidelines page (Markdown); empty when there is none
		std::filesystem::path reportsFolder;       // where Tests › Static keeps its runs; empty: no analyser findings in the PR prompt
	};

	// The guidelines page of the Wiki settings (wiki_folder, wiki_guidelines), read on every call.
	std::function<std::string()> GuidelinesReader(AppConfigStore& config, const std::filesystem::path& root);

	// pr_context (area "review", Navigate): the packet of a pull request in one answer, the same the app's My PRs and Reviews
	// pages build. Arguments: branch (empty: checked out) or pr (id), flow (Review, Self-review, Describe, Test plan, Risk check or a
	// flow of .redsquirrel/flows/pr), depth (small, full), budget (tokens, 0 for the depth's own), checks_level (0 to 3).
	// The text is the packet as Markdown; the data is the packet JSON (schema "packet").
	//
	// pr_check (area "review", Navigate): the pull request rules (kind "pr" in rules.json) on a range of commits, from git and
	// the Azure DevOps copy, no network. Arguments: range (base..head; empty: the default branch..HEAD), pr (id; 0: the
	// active pull request of the head branch in the copy), level (0 to 3), format (md, html, sarif, junit, csv, json).
	// The text is the report; the data is the static-report JSON plus "errors" (findings of severity error) and "notes".
	// rs -C <repo> prcheck [base..head] runs it and exits with 1 when there is an error.
	void AddPrContextCommands(CommandRegistry& registry, const PrContextSources& sources);

	struct RuleSet;

	// The checks card: the findings of the changed lines at a level, as the My PRs Checks page copies them. With rules,
	// their limits, severities and own rules apply, and a finding names the rule's source ("Style guide §3.2").
	std::string ChecksMarkdown(const std::filesystem::path& root, const std::string& branch, int level,
		const std::vector<std::pair<std::string, std::string>>& filesWithPatch, const RuleSet* rules = nullptr, const std::string& base = {},
		GitRunCache* gitCache = nullptr);

	// The rules a command uses: the built-in ones, the team's file of the repository, and the person's file when the
	// app's UserData is open (the app and rs open it; a test that does not gets the team's file only).
	RuleSet CommandRules(const std::filesystem::path& root);
}
