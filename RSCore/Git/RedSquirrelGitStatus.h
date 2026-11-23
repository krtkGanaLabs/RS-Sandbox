#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelGitService.h"

namespace redsquirrel
{
	// A branch name as the pull request will be compared against: origin/<name> when that remote-tracking
	// branch exists (a local copy may be behind it), else the name itself. Names with a slash or origin/ stay.
	// With a cache (one run's), the same question is asked of git once.
	class GitRunCache;
	std::string PreferRemoteBranch(const std::filesystem::path& root, const std::string& name, GitRunCache* cache = nullptr);
	// The full name of every local and remote branch ("refs/heads/x", "refs/remotes/origin/x") from one for-each-ref, which the
	// repository's service keeps until .git changes: asking whether many names exist costs one git process, not one per name.
	// False when git failed (names is then empty).
	bool ReadBranchRefNames(const std::filesystem::path& root, std::set<std::string>& names);

	struct GitBranch
	{
		std::string name;       // feature/x, or origin/feature/x for a remote one
		bool remote = false;
		bool current = false;
		int ahead = 0;          // against its upstream, when it has one
		int behind = 0;
		std::string when;       // the newest commit, relative: "2 hours ago"
	};

	// The local and remote branches of `git for-each-ref --format=%(refname)<TAB>%(upstream:track)<TAB>%(committerdate:relative)<TAB>%(HEAD)`.
	// Lines that are not that (too few fields, other ref kinds, origin/HEAD) are skipped; never throws.
	struct GitBranchList
	{
		std::vector<GitBranch> local;
		std::vector<GitBranch> remote;
	};
	GitBranchList ParseBranchRefs(const std::string& text);

	// Every local and remote branch with everything the Git place, the status line and the focus need, from ONE command
	// (so the three share one cached result): for-each-ref --sort=-committerdate, fields separated by \x1f.
	struct BranchRefRow
	{
		std::string reference;   // refs/heads/x or refs/remotes/origin/x
		std::string shortName;   // x or origin/x
		std::string commit;      // short sha
		std::string when;        // "3 days ago"
		std::string upstream;    // short name; empty when none
		std::string track;       // "[ahead 2, behind 1]"
		bool current = false;    // %(HEAD) is '*': the branch checked out
		bool Remote() const { return (reference.rfind("refs/remotes/", 0) == 0); }
	};
	GitRequest BranchRefsRequest();
	std::vector<BranchRefRow> ParseBranchRefRows(const std::string& text);
	// The rows through the repository's GitService (cached). ok is false when git failed; text then says why.
	std::vector<BranchRefRow> ReadBranchRefRows(const std::filesystem::path& root, GitPriority priority, bool& ok, std::string& text);

	// `git status --porcelain -b`: the branch of the "## " line (without upstream or counts) and the changed files (a rename gives its new name).
	struct PorcelainStatus
	{
		std::string branch;
		std::vector<std::string> files;
	};
	PorcelainStatus ParsePorcelainStatus(const std::string& text);

	// What the branch picker and the status line show. Read only; nothing here changes the repository.
	struct GitSnapshot
	{
		bool repository = false;
		std::string branch;          // the current branch, or a short commit when detached
		std::string base;            // main or master, what "ahead" is counted against
		int aheadOfBase = 0;
		int behindBase = 0;
		int uncommitted = 0;         // tracked files with changes
		std::vector<GitBranch> local;
		std::vector<GitBranch> remote;
		std::string lastFetch;       // "3 min ago", from FETCH_HEAD; empty when never fetched
		bool busy = false;           // a merge, rebase or another git command is running
		std::string error;
	};

	// The git commands RedSquirrel may run on the person's repository: reads, and fetch, which only
	// updates the remote branches. Pull and push are not here; the person does those in their own tool.
	// Blocks on git; call off the UI thread.
	class GitStatus
	{
	public:
		explicit GitStatus(std::filesystem::path root);
		GitSnapshot Read(GitPriority priority = GitPriority::Normal) const;
		bool Fetch(std::string& error) const;
		// Another git command is running, or a merge or rebase is in progress: wait before fetching.
		bool Busy() const;
		// Seconds since anything under .git changed; a fetch waits until the repository is quiet.
		double QuietSeconds() const;
		const std::filesystem::path& Root() const { return root; }

	private:
		std::filesystem::path root;
		std::filesystem::path gitFolder;
		std::string startProblem;   // why git could not be run at all; empty when it ran
	};

	// Keeps a snapshot fresh in the background and fetches now and then when the repository is quiet.
	// Snapshot() and Request() are safe from the UI thread; the work runs on its own thread.
	class GitWatcher
	{
	public:
		GitWatcher() = default;
		~GitWatcher();
		void Start(const std::filesystem::path& root);
		void Stop();
		GitSnapshot Snapshot() const;
		std::string LastFetch() const;         // snapshot.lastFetch alone: a mutex and one string, no copy of the branch lists
		void RefreshSoon();                    // read again, e.g. after the window got the focus back
		void FetchNow();
		// 0 turns automatic fetch off. The fetch still waits for a quiet repository.
		void SetAutoFetch(std::chrono::seconds every);
		std::chrono::seconds AutoFetchEvery() const { return std::chrono::seconds(autoFetchSeconds.load()); }
		bool Fetching() const { return fetching.load(); }
		std::string LastError() const;

	private:
		void Run();
		void StartFetch();   // the fetch on its own thread, so the snapshot reads do not wait for it
		std::unique_ptr<GitStatus> status;
		mutable std::mutex mutex;
		std::condition_variable wake;
		GitSnapshot snapshot;
		std::string lastError;
		bool refresh = true;
		bool fetchRequested = false;
		bool stopping = false;
		std::atomic<bool> fetching{ false };
		std::atomic<long long> autoFetchSeconds{ 120 };
		std::chrono::steady_clock::time_point lastFetchTry{};
		std::thread worker;
		std::thread fetchWorker;
	};

	// "3 min ago" for a time point; for the status line.
	std::string Ago(std::chrono::system_clock::time_point when, std::chrono::system_clock::time_point now);
}
