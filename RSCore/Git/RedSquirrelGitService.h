#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	// Interactive: what the person just clicked. Normal: a page's data. Background: warming, prefetch.
	// A higher priority starts first; within one priority the order is first come first served.
	enum class GitPriority { Interactive = 0, Normal = 1, Background = 2 };

	// One git command. Defaults match the plain Run(): 30 s, LC_ALL=C, no input.
	struct GitRequest
	{
		std::vector<std::string> args;
		std::string input;                                   // stdin
		std::chrono::milliseconds timeout = std::chrono::seconds(30);
		ProcessEnvironment environment;                      // empty: LC_ALL=C
		// For a read that follows edits to files (status): a kept result of the same arguments at most this old may answer it,
		// when nothing changed in .git or went through the service since. 0 (the default): always run. Only callers that can
		// show a few seconds old data set it (the status line); the person's own Refresh does not.
		std::chrono::milliseconds reuseFor{ 0 };
	};

	// One object read through the persistent `git cat-file --batch`.
	struct GitObject
	{
		bool found = false;      // the spec named an object
		bool failed = false;     // git could not be asked (not a repository, process died)
		std::string type;        // blob, tree, commit, tag
		std::string content;     // the bytes exactly as stored
	};

	// All git work for one repository root (threading model, rule 2). Callers never start `git` themselves: they
	// queue arguments and get a future. At most kMostWorkers git processes run at once, on threads this service
	// owns (not the TaskHub, which is for CPU work). Never call Run().get() on the UI thread; post a continuation.
	//
	// On top of Run: Submit/Execute (stdin, timeout, environment), ExecuteCached (read-only results kept per
	// CacheGeneration (commands that depend only on refs and objects; not status or a working-tree diff), dropped by Invalidate() and when .git/HEAD, the index, packed-refs, FETCH_HEAD or a refs folder
	// changes), ReadObject (one persistent `git cat-file --batch`, started on first use, restarted on failure).
	// Any command that is not on the read-only list invalidates the cache when it finishes.
	// Locks (mutex, cacheMutex, catMutex, the registry) are never held together; none is held while a git command runs, except
	// catMutex while one cat-file request is answered (that process is one stream).
	class GitService
	{
	public:
		static constexpr int kMostWorkers = 3;

		// How one git command runs. The default runs RunProcess("git", args, root) with LC_ALL=C; tests pass their own.
		// cancel becomes true when the service stops.
		using Runner = std::function<ProcessResult(const std::vector<std::string>& args, const std::atomic<bool>& cancel)>;

		explicit GitService(std::filesystem::path repositoryRoot, int workers = kMostWorkers, Runner runner = {});
		~GitService();   // cancels queued and running commands, joins the workers
		GitService(const GitService&) = delete;
		GitService& operator=(const GitService&) = delete;

		const std::filesystem::path& Root() const { return root; }

		// Queue `git <args>` in the root. A command queued after the service stopped completes at once with
		// exitCode -1 and errors "git service stopped".
		std::future<ProcessResult> Run(std::vector<std::string> args, GitPriority priority = GitPriority::Normal);
		std::future<ProcessResult> Submit(GitRequest request, GitPriority priority = GitPriority::Normal);
		// Submit and wait. Never on the UI thread.
		ProcessResult Execute(GitRequest request, GitPriority priority = GitPriority::Normal);
		ProcessResult Execute(std::vector<std::string> args, GitPriority priority = GitPriority::Normal);
		// For a read-only command: the kept result of the same arguments in this CacheGeneration, else run and keep it
		// (successful runs only). A command that is not read-only is run uncached.
		ProcessResult ExecuteCached(GitRequest request, GitPriority priority = GitPriority::Normal);
		ProcessResult ExecuteCached(std::vector<std::string> args, GitPriority priority = GitPriority::Normal);
		// Several independent commands at once (at most kMostWorkers run together); results in request order. With cached
		// set, the read-only ones are looked up and kept as in ExecuteCached.
		std::vector<ProcessResult> ExecuteMany(std::vector<GitRequest> requests, GitPriority priority = GitPriority::Normal, bool cached = true);

		// Drops every kept result, bumps CacheGeneration() and restarts cat-file on next use (refs may have moved).
		void Invalidate();
		std::uint64_t CacheGeneration() const { return generation.load(); }

		// One object by spec (`<sha>`, `HEAD:path`, `origin/main:src/a.cpp`). Serialized: one request at a time.
		GitObject ReadObject(const std::string& spec);
		// Many objects with ONE `git cat-file --batch` that is started for this call only: every request is written, every answer read,
		// stdin closed and the process has ended before this returns, so nothing stays open (a long-lived process would keep the
		// repository folder locked on Windows). Answers are in request order; a spec git cannot be asked (empty, a line break, starts
		// with '-') or a batch that fails gives failed objects, and the caller reads those on its own. Blocks; never on the UI thread.
		std::vector<GitObject> ReadObjectsOnce(const std::vector<std::string>& specs);
		std::vector<GitObject> ReadObjects(const std::vector<std::string>& specs);   // = ReadObjectsOnce

		// Counters for tests and measuring: git processes started (queued commands and cat-file starts), cache hits.
		std::uint64_t SpawnCount() const { return spawns.load(); }
		std::uint64_t CacheHitCount() const { return cacheHits.load(); }
		std::uint64_t CatFileStartCount() const { return catStarts.load(); }
		// Test hook: ends this service's own cat-file process (and nothing else) without marking it stale, as if it had died.
		void KillCatFileForTest();
		// Ends the persistent cat-file process (it restarts on the next object read).
		void StopCatFile();
		int PeakRunningCount() const { return peakRunning.load(); }

		int RunningCount() const { return running.load(); }
		std::size_t QueuedCount() const;

	private:
		struct Task
		{
			GitRequest request;
			std::promise<ProcessResult> done;
		};
		struct CacheEntry
		{
			std::uint64_t generation = 0;
			ProcessResult result;
			std::chrono::steady_clock::time_point storedAt{};
		};

		void WorkerLoop();
		bool DropIfRepositoryChanged();   // true while the repository changed a moment ago

		std::filesystem::path root;
		int workerLimit;
		Runner runner;
		mutable std::mutex mutex;
		std::condition_variable wake;
		std::deque<Task> queues[3];
		std::vector<std::thread> workers;
		int idleWorkers = 0;
		bool stopping = false;
		std::atomic<bool> cancel{ false };
		std::atomic<int> running{ 0 };
		std::atomic<std::uint64_t> generation{ 0 };
		bool customRunner = false;

		mutable std::mutex cacheMutex;
		std::map<std::string, CacheEntry> cache;
		std::uint64_t repositoryStamp = 0;
		std::atomic<std::uint64_t> spawns{ 0 };
		std::atomic<std::uint64_t> cacheHits{ 0 };
		std::atomic<int> peakRunning{ 0 };

		std::mutex catMutex;
		std::unique_ptr<ChildProcess> catFile;
		std::atomic<bool> catStale{ false };
		std::atomic<std::uint64_t> catStarts{ 0 };
	};

	// One service per repository root, created on first use and kept for the life of the program.
	// Roots are compared as normalized paths (case-insensitive on Windows). Safe from any thread.
	std::shared_ptr<GitService> GitServiceFor(const std::filesystem::path& root);
	// Call when .git/HEAD, a ref or the index of this root changed (the index watcher, after a git command).
	// Does nothing when no service exists for the root yet. GitInvalidateAll for every known root.
	void GitInvalidateRepository(const std::filesystem::path& root);
	void GitInvalidateAll();
	// Forget the service of this root and of every root below it and end their cat-file processes. Call before deleting a
	// repository or worktree folder: on Windows a running process with that folder as its directory blocks the deletion.
	void GitReleaseRepository(const std::filesystem::path& root);
	// True for a command that only reads (status, log, rev-parse, for-each-ref, ...): its result may be cached.
	bool GitCommandIsReadOnly(const std::vector<std::string>& args);
	// A read-only command whose answer depends only on refs, objects and the index: kept until .git changes. Not status,
	// ls-files, grep, blame, or a diff without a revision range: those follow edits to files, which .git does not show.
	bool GitCommandIsCacheable(const std::vector<std::string>& args);
}
