#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelGraphQueries.h"

namespace redsquirrel
{
	// A change ready for review, made from git and the index without a model: what was touched and
	// who calls it. Written as one Markdown file (.rsreview.md) a reviewer, Claude or Copilot reads
	// instead of asking for the diff, the callers and the team's rules one by one.
	struct ReviewCaller
	{
		std::string name;
		std::string relPath;
		int line = 0;
	};

	struct ReviewFunction
	{
		std::string name;
		std::string kind;
		int startLine = 0;
		int endLine = 0;
		std::vector<ReviewCaller> callers;   // outside the change, the places to check
	};

	struct ReviewFile
	{
		std::string relPath;
		std::string status;   // added, modified, deleted, renamed
		int added = 0;
		int removed = 0;
		std::vector<ReviewFunction> functions;
	};

	struct ReviewReport
	{
		std::string base;
		std::string head;   // short commit
		std::string branch;
		std::vector<ReviewFile> files;
		std::string instructions;   // the team's review rules, from .redsquirrel/review.md
		std::string error;
	};

	// The change from the merge base with `base` (main, then master, then the previous commit when
	// empty) to `head`, which need not be checked out: a fetched PR branch (origin/feature/x) works.
	// Touched functions are read from head's own files; callers come from the indexed checkout.
	// Blocks on git; call it off the UI thread.
	ReviewReport BuildReview(GraphQueries& graph, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& base = {}, int callersPerFunction = 8, const std::string& head = "HEAD");

	// A branch or commit name safe to hand to git: not an option, no spaces or control characters.
	bool IsSafeRef(const std::string& ref);

	std::string ReviewToMarkdown(const ReviewReport& report);
	Json ReviewToJson(const ReviewReport& report);

	// "@@ -12,3 +14,5 @@" -> the new-side lines it covers, as [first, last] pairs; for tests.
	std::vector<std::pair<int, int>> ChangedLines(const std::string& unifiedDiff, const std::string& relPath);
}
