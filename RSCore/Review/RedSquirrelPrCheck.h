#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	struct RuleSet;
	namespace ado { struct MergeView; }

	// Checks of a pull request and its commits instead of its code: the rules of kind "pr" in rules.json. Nothing is
	// fetched: the commits and the diff come from git, the pull request from the Azure DevOps copy the app synced.
	//
	//   commit-subject  every commit subject matches "pattern"; without one: ^(feat|fix|refactor|test|docs|chore)\([a-z0-9-]+\): .+
	//   subject-length  no commit subject is longer than options.limit characters (72)
	//   work-item       the pull request links a work item, or the branch name or a commit names one ("pattern", #123 or AB#123)
	//   pr-description  the pull request's description has at least options.limit characters (1: not empty)
	//   work-item-title the titles of the linked User Stories and Bugs match "pattern" (default "<Component> - <Short description>")
	//   tests-touched   a change to "sources" (globs) also changes "tests" (globs)
	//   branch-name     the branch name matches "pattern"
	//   diff-content    no added line matches "forbidden" (regular expressions) or has a word of "names" (any case);
	//                   with neither: private keys, passwords and keys in quotes, cloud key ids, absolute user folder paths
	// A finding says which rule (check), its severity and the rule's source; a diff finding has the file and line.
	struct PrData
	{
		bool known = false;          // a pull request was found; without one, pr-description is not checked
		int id = 0;
		std::string title;
		std::string description;
		std::string sourceBranch;    // without refs/heads/
		std::string targetBranch;
		std::vector<int> workItems;
		std::vector<std::string> workItemTitles;   // titles of the linked User Stories and Bugs, for work-item-title; empty: not known
	};
	PrData PrDataFromMergeView(const ado::MergeView& view);

	struct PrCommit
	{
		std::string hash;
		std::string subject;
		std::string body;
	};

	// branch: the branch checked by branch-name and work-item when prData has no source branch (empty: branch-name is not
	// checked). changedPaths: the paths the change touches (PrGitRange::paths); null: read from the diff.
	// A subject is searched in its first 2000 characters; a subject that looks like it holds a secret is not shown.
	std::vector<StaticFinding> CheckPullRequest(const PrData& prData, const std::vector<PrCommit>& commits, const std::string& diff, const RuleSet& rules,
		const std::string& branch = std::string(), int level = 3, std::vector<std::string>* notes = nullptr,
		const std::vector<std::string>* changedPaths = nullptr);

	// The enabled pr rules at or below the level, in rule order.
	std::vector<std::string> PrChecksUpTo(const RuleSet& rules, int level = 3);
	// The findings as a run, so every static report (Markdown, HTML, SARIF, JUnit, CSV, JSON) can show them.
	StaticRun PrCheckRun(const std::string& scope, const std::vector<StaticFinding>& findings, const RuleSet& rules, int level = 3);

	// From git alone: the commits of base..head (no merges, oldest first, at most the newest 1000), the diff of base...head
	// (fixed a/ b/ prefixes, no textconv, at most 8 MB), the paths it touches and head's local branch name (empty when head
	// is a remote ref or a commit). What was cut is said in notes.
	struct PrGitRange
	{
		std::string base;
		std::string head;
		std::string branch;
		std::vector<PrCommit> commits;
		std::string diff;
		std::vector<std::string> paths;   // git diff --name-only -z
		std::vector<std::string> notes;
		std::string error;    // empty: read
	};
	// A branch head may be compared against: its name, where head left it (git merge-base) and how many commits head has since.
	struct BaseCandidate
	{
		std::string name;        // "origin/main", "develop"
		std::string mergeBase;   // full hash
		int commits = 0;         // in mergeBase..head
		std::string why;         // "upstream", "origin/HEAD", "main branch"
	};
	// The bases head can be checked against, in this order: the upstream of head's branch (unless it is the same branch on
	// the server), origin/HEAD, then main, master and develop (on origin, then local). Only refs that exist, without repeats
	// and without head's own branch.
	std::vector<BaseCandidate> FindBaseCandidates(const std::filesystem::path& root, const std::string& head = "HEAD");
	// The first candidate head has commits on top of, else the first one; empty when there is none.
	std::string PickBase(const std::vector<BaseCandidate>& candidates);

	// "base..head", "base...head", "base" (base..HEAD) or empty (PickBase of FindBaseCandidates, ..HEAD).
	PrGitRange ReadGitRange(const std::filesystem::path& root, const std::string& range);
	// The output of git log --format=%H%x1f%s%x1f%b%x1e.
	std::vector<PrCommit> ParseGitLog(const std::string& text);
	// The paths a unified diff touches (the new name of a moved file; the old one of a deleted file).
	std::vector<std::string> DiffPaths(const std::string& diff);
}
