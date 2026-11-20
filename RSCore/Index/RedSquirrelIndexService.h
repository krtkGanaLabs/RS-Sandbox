#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "RedSquirrelAtlas.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelIndexWatcher.h"
#include "RedSquirrelProfile.h"
#include "RedSquirrelSnapshot.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	struct IndexState
	{
		bool running = false;     // queued or running
		bool queued = false;      // waiting for the run of another repository
		int queuePosition = 0;    // while queued: how many runs are ahead of it (the ones going and the ones queued before it)
		bool stopping = false;    // Stop was asked; the run ends at its next safe point
		IndexProgress progress;
		std::optional<IndexRun> lastRun;
		int fileChanges = 0;      // counters the UI compares to know what to reload
		int projectChanges = 0;
	};

	// What the UI reads without a lock: the state of every repository as of the last change. Immutable.
	struct IndexStatusBoard
	{
		std::map<std::string, IndexState> byRepository;
	};

	// Runs index runs on the TaskHub, at most kMaxConcurrentRuns at a time (and never more than the hub has Background workers
	// for; the others wait in order), keeps the watcher and the
	// atlas of each repository, and refreshes the profile after every run. Any thread. Snapshot never touches the
	// database, so the UI can read it every frame while a run writes.
	class IndexService
	{
	public:
		IndexService(Database& database, RepositoryStore& repositories, const IndexStores& stores, ProfileStore& profiles,
			const IndexSettings& settings, TaskHub& hub = TaskHub::Instance());
		~IndexService();
		// How many repositories index at once. Two keep a big repository from holding the small ones back; more only fight
		// over the database writer.
		static constexpr int kMaxConcurrentRuns = 2;
		IndexService(const IndexService&) = delete;
		IndexService& operator=(const IndexService&) = delete;

		bool Start(const std::string& repositoryId, bool full = false);   // false while one runs or when unknown
		// The same, starting from facts (an imported pack): files whose content matches are taken, the others parsed.
		using SeedFacts = std::shared_ptr<const std::unordered_map<std::string, SharedFacts>>;
		bool StartFrom(const std::string& repositoryId, SeedFacts seed);
		// "Update all": each in turn, after what already runs; the ids already queued or running are left as they are.
		int StartAll(const std::vector<std::string>& repositoryIds, bool full = false);   // how many were queued
		void Cancel(const std::string& repositoryId);
		IndexState State(const std::string& repositoryId);      // may read the last run from the database
		IndexState Snapshot(const std::string& repositoryId);   // memory only, no lock (reads the board): for the UI, every frame
		// The published status of all repositories (counts, stage, progress); null before the first change. StatusVersion
		// grows by one with every publish, so a reader fetches the board again only when it moved.
		std::shared_ptr<const IndexStatusBoard> StatusBoard() const;
		std::uint64_t StatusVersion() const;
		// Reindex changes in the background from now on. Returns at once: the watcher's first look at the folder (seconds
		// on a big tree) runs on the TaskHub, never on the caller's thread nor under this service's lock.
		void Watch(const std::string& repositoryId);
		std::shared_ptr<const Atlas> AtlasOf(const std::string& repositoryId);
		void StopAll();

		// What each completed run changed (files, symbols), from the watcher's runs and from asked ones. The handler runs on
		// the indexing thread, so it should only record or post; it must not call Subscribe or Unsubscribe.
		// Unsubscribe returns only when no call of that handler is running, so it is safe to destroy what it uses after.
		int Subscribe(IndexChangeHandler handler);   // the id to unsubscribe with
		void Unsubscribe(int subscription);

	private:
		struct Repository
		{
			IndexState state;
			bool full = false;
			IndexOptions::SeedPointer seed;
			std::string name;          // for the task's title
			TaskId task = 0;           // the hub's task while submitted
			bool turnOpen = false;     // submitted and the hub has not let go of it yet
			bool watchAsked = false;   // the watcher is being set up on the hub
			TaskId watchTask = 0;
			bool cancelAsked = false;  // Stop was asked for this turn
			std::unique_ptr<IndexWatcher> watcher;
			std::shared_ptr<const Atlas> atlas;
		};
		struct Ticket;   // ends a submitted run's turn however the hub lets go of it (ran, dropped, stopped)

		Repository& Entry(const std::string& repositoryId);   // under the mutex
		bool QueueLocked(const std::string& repositoryId, const std::string& name, bool full, SeedFacts seed = nullptr);   // under the mutex
		void PublishStatusLocked();   // under the mutex, after any change to a state
		int RunCap() const;   // kMaxConcurrentRuns, less when the hub has fewer Background workers; takes the hub's lock, so not under the mutex
		void SubmitNext();   // without the mutex: the hub may drop a job (and end its turn) inside Submit
		void TurnEnded(const std::string& repositoryId, bool ran);
		void RunIndex(const std::string& repositoryId, bool full, SeedFacts seed, const TaskContext& context);

		Database& database;
		RepositoryStore& repositories;
		IndexStores stores;
		ProfileStore& profiles;
		const IndexSettings& settings;
		void Publish(const IndexChange& change);

		std::mutex subscriberMutex;
		struct Subscriber
		{
			IndexChangeHandler handler;
			std::mutex calling;      // held while the handler runs, so Unsubscribe can wait for a call in flight
			bool removed = false;    // under calling
		};
		std::map<int, std::shared_ptr<Subscriber>> subscribers;
		int nextSubscription = 1;
		TaskHub& hub;
		std::mutex mutex;
		redsquirrel::Snapshot<IndexStatusBoard> statusBoard;   // qualified: the method Snapshot hides the template here
		std::unordered_map<std::string, std::unique_ptr<Repository>> entries;
		std::deque<std::string> waiting;   // queued repositories, in order
		int activeRuns = 0;                // runs on the hub (queued there or running), at most the cap
		int outstanding = 0;               // tickets alive; StopAll waits for none
		bool stopping = false;
		std::condition_variable turnEnded;
	};
}
