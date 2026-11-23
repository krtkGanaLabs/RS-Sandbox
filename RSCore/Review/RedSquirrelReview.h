#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelGraphQueries.h"
#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	class GitRunCache;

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
		bool signatureChanged = false;       // the change touches the function's first line (and it was there before)
		bool isNew = false;                  // every line of it came with the change
		bool startsThread = false;           // an added line hands work to another thread
		bool lockSeen = false;               // the function takes a lock somewhere
	};

	struct ReviewFile
	{
		std::string relPath;
		std::string status;   // added, modified, deleted, renamed
		int added = 0;
		int removed = 0;
		std::vector<ReviewFunction> functions;
		std::string patch;   // the file's diff with 3 lines of context, cut at kPatchLimit
	};

	// Something the checks found, without a model: a changed signature with callers left as they
	// were, a new thread, no test touched.
	struct ReviewCheck
	{
		std::string tone;     // watch, thread, info
		std::string text;     // Markdown, `names` in code font
		std::string relPath;
		int line = 0;
	};

	struct ReviewReport
	{
		std::string base;
		std::string head;   // short commit
		std::string baseSha;   // short commit of the base the change is compared with
		std::string baseTip;   // full commits of the base and of the head when built: a cached review is stale when either moved
		std::string headTip;
		std::string branch;
		std::string about;   // what the repository is, in a few sentences, for a reader who has never seen it (filled by the caller)
		std::vector<ReviewFile> files;
		std::vector<std::string> commits;   // subjects, oldest first
		std::vector<ReviewCheck> checks;
		int mergesCleanly = -1;             // 1 clean, 0 conflicts, -1 not known (old git)
		std::string pullRequest;    // the Azure DevOps pull request (checks, people's threads as data, stories) from the stored copy (filled by the caller)
		std::string changeSet;      // the change symbol by symbol, as Markdown sections (filled by the caller, see ChangeSetSection)
		std::string instructions;   // the team's review rules, from .redsquirrel/review.md
		std::string error;
	};

	// The change from the merge base with `base` (main, then master, then the previous commit when
	// empty) to `head`, which need not be checked out: a fetched PR branch (origin/feature/x) works.
	// Touched functions are read from head's own files; callers come from the indexed checkout.
	// Blocks on git; call it off the UI thread.
	ReviewReport BuildReview(GraphQueries& graph, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& base = {}, int callersPerFunction = 8, const std::string& head = "HEAD", GitRunCache* gitCache = nullptr,
		bool checkMergeCleanliness = true);

	// The full commits a review of `head` against `base` (empty: the usual one) would start from. A cached review whose
	// two differ is stale. Two quick git calls; empty strings when git cannot tell.
	struct ReviewTips
	{
		std::string baseTip;
		std::string headTip;
	};
	ReviewTips CurrentReviewTips(const std::filesystem::path& root, const std::string& base = {}, const std::string& head = "HEAD");

	// Findings about a whole function (long-function, complexity, many-parameters) belong to a branch only when the function
	// is new in it or the change took it over the limit. FunctionFindingsAtBase lists the keys the base version of a file
	// already had; a finding of the branch whose key is there was not made by the branch. Empty when the file is not on
	// the base (new files: every function is new) or git cannot tell.
	bool IsFunctionFinding(const std::string& check);
	std::string FunctionFindingKey(const StaticFinding& finding);
	std::set<std::string> FunctionFindingsAtBase(const std::filesystem::path& root, const std::string& base, const std::string& relPath,
		const std::vector<std::string>& checks, const RuleSet* rules, GitRunCache* gitCache = nullptr);

	// A branch or commit name safe to hand to git: not an option, no spaces or control characters.
	bool IsSafeRef(const std::string& ref);

	// What `git show <revision>:<path>` prints, as asked of a set of files at once.
	struct ShownFile
	{
		bool ok = false;   // false: the file is not in that revision
		std::string text;
	};
	// Reads many `<revision>:<path>` files with ONE `git cat-file --batch` that exists only for this call (stdin closed and the
	// process gone before it returns, so the repository folder is never held open). The result is keyed "<revision>:<path>". Files
	// the run cache already holds are not asked again; what is read is put into the cache under the key of the plain `git show`, so
	// the code that then asks `git show` one by one finds the answers. A file that is not a blob, or a batch that fails, is simply
	// absent from the result and from the cache: its own `git show` answers as before. Fewer than two files to read: nothing is
	// done (one `git show` costs the same). Blocks on git; never on the UI thread.
	std::map<std::string, ShownFile> ShowFilesAt(const std::filesystem::path& root, const std::vector<std::pair<std::string, std::string>>& revisionAndPath,
		GitRunCache* gitCache = nullptr);

	std::string ReviewToMarkdown(const ReviewReport& report);
	constexpr std::size_t kPatchLimit = 60000;
	Json ReviewToJson(const ReviewReport& report);

	// "@@ -12,3 +14,5 @@" -> the new-side lines it covers, as [first, last] pairs; for tests.
	std::vector<std::pair<int, int>> ChangedLines(const std::string& unifiedDiff, const std::string& relPath);
}
