#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelGitService.h"

namespace redsquirrel
{
	// What the Git place reads from a repository. Every function here only reads, except DeleteBackupBranch, which deletes
	// one local backup/ branch and nothing else (never a remote branch; nothing is ever pushed). git runs with argument
	// lists, never a shell line. Every call blocks, so call it off the UI thread. Reads go through the repository's GitService: batched, run a few at a time and
	// kept until .git changes. priority: Interactive for what the person just asked, Normal for a page's data, Background for refreshes.

	struct GitRemoteInfo
	{
		std::string name;   // origin
		std::string url;    // without a user name, password or token
	};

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
		std::vector<GitRemoteInfo> remotes;
		std::string lastFetch;               // "3 min ago", from FETCH_HEAD; empty when never fetched
		std::string error;
	};
	GitOverview ReadGitOverview(const std::filesystem::path& root, GitPriority priority = GitPriority::Normal);

	struct GitLogEntry
	{
		std::string hash;
		std::string shortHash;
		std::string author;
		std::string date;      // YYYY-MM-DD
		std::string subject;
		bool merge = false;
		long long when = 0;    // the author time in seconds since 1970; 0 when unknown
	};
	// A short age for a list: "just now", "5 min ago", "3 h ago", "4 d ago", "2 w ago", "5 mo ago", "2 y ago"; empty when the time is unknown.
	std::string ShortAge(long long then, long long now);
	struct GitHistoryFilter
	{
		std::string text;            // in the subject, the author or the hash, any case
		bool firstParent = true;
		bool noMerges = false;
		int most = 500;
	};
	// The commits of base..HEAD (or HEAD's last ones when base is empty), newest first.
	std::vector<GitLogEntry> ReadGitHistory(const std::filesystem::path& root, const std::string& base, const GitHistoryFilter& filter, std::string& error,
		GitPriority priority = GitPriority::Normal);
	// One commit: its header, the files with their counts and the patch (git show --stat --patch), at most 400 KB.
	std::string ReadGitCommit(const std::filesystem::path& root, const std::string& hash, std::string& error, GitPriority priority = GitPriority::Interactive);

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
		int unique = 0;         // backup only: its commits on no other branch (-1 unknown)
	};
	std::vector<GitBranchRow> ReadGitBranches(const std::filesystem::path& root, std::string& error, GitPriority priority = GitPriority::Normal);

	// A remote's address without what signs in: https://user:token@host/x -> https://host/x. scp-like ssh addresses
	// (git@host:org/repo) keep their user, which is not a secret.
	std::string StripCredentials(const std::string& url);

	// git fetch <remote> through the person's own git and credential manager, never asking on a terminal. It only moves
	// the remote's branches. Stopped when cancelled says so. message says plainly what went wrong.
	struct GitFetchResult
	{
		bool ok = false;
		bool cancelled = false;
		std::string output;
		std::string message;
	};
	GitFetchResult FetchRemote(const std::filesystem::path& root, const std::string& remote, const std::function<bool()>& cancelled = nullptr);
	// What git's fetch output means for a person: "authentication needed: run a fetch once in your terminal", ...
	std::string FetchProblem(const std::string& output);

	// Deletes one local branch under backup/ (git branch -D). Refuses any other name, a name that starts with '-', the
	// branch checked out and the backup of a replay that is under way. Empty when deleted, else why not.
	std::string DeleteBackupBranch(const std::filesystem::path& root, const std::string& name);
}
