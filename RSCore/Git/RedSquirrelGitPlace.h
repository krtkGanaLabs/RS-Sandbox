#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace redsquirrel
{
	// What the Git place reads from a repository. Every function here only reads, except DeleteBackupBranch, which deletes
	// one local backup/ branch and nothing else (never a remote branch; nothing is ever pushed). git runs with argument
	// lists, never a shell line. Every call blocks, so call it off the UI thread.

	struct GitOverview
	{
		bool repository = false;
		std::string top;              // the repository's folder as git names it
		std::string branch;           // empty when detached
		std::string head;             // short commit
		std::string upstream;         // origin/feature/x; empty when the branch has none
		int ahead = 0;                // commits on the branch the upstream lacks
		int behind = 0;               // and the other way round
		std::vector<std::string> dirty;      // "M  src/a.cpp" lines of git status --porcelain (tracked and untracked)
		std::vector<std::string> backups;    // local backup/* branches
		std::string error;
	};
	GitOverview ReadGitOverview(const std::filesystem::path& root);

	struct GitLogEntry
	{
		std::string hash;
		std::string shortHash;
		std::string author;
		std::string date;      // YYYY-MM-DD
		std::string subject;
		bool merge = false;
	};
	struct GitHistoryFilter
	{
		std::string text;            // in the subject, the author or the hash, any case
		bool firstParent = true;
		bool noMerges = false;
		int most = 500;
	};
	// The commits of base..HEAD (or HEAD's last ones when base is empty), newest first.
	std::vector<GitLogEntry> ReadGitHistory(const std::filesystem::path& root, const std::string& base, const GitHistoryFilter& filter, std::string& error);
	// One commit: its header, the files with their counts and the patch (git show --stat --patch), at most 400 KB.
	std::string ReadGitCommit(const std::filesystem::path& root, const std::string& hash, std::string& error);

	struct GitBranchRow
	{
		std::string name;       // feature/x, or origin/feature/x for a remote one
		std::string commit;     // short
		std::string when;       // "3 days ago"
		std::string upstream;
		std::string track;      // "[ahead 2, behind 1]"
		bool remote = false;
		bool current = false;
		bool backup = false;    // a local backup/* branch: the only kind the Git place may delete
	};
	std::vector<GitBranchRow> ReadGitBranches(const std::filesystem::path& root, std::string& error);

	// Deletes one local branch under backup/ (git branch -D). Refuses any other name, a name that starts with '-', the
	// branch checked out and the backup of a replay that is under way. Empty when deleted, else why not.
	std::string DeleteBackupBranch(const std::filesystem::path& root, const std::string& name);
}
