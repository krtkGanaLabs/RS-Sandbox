#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace redsquirrel
{
	// A branch name as the pull request will be compared against: origin/<name> when that remote-tracking
	// branch exists (a local copy may be behind it), else the name itself. Names with a slash or origin/ stay.
	std::string PreferRemoteBranch(const std::filesystem::path& root, const std::string& name);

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
		GitSnapshot Read() const;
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
		void RefreshSoon();                    // read again, e.g. after the window got the focus back
		void FetchNow();
		// 0 turns automatic fetch off. The fetch still waits for a quiet repository.
		void SetAutoFetch(std::chrono::seconds every);
		std::chrono::seconds AutoFetchEvery() const { return std::chrono::seconds(autoFetchSeconds.load()); }
		bool Fetching() const { return fetching.load(); }
		std::string LastError() const;

	private:
		void Run();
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
	};

	// "3 min ago" for a time point; for the status line.
	std::string Ago(std::chrono::system_clock::time_point when, std::chrono::system_clock::time_point now);
}
