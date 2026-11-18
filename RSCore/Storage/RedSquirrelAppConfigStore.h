#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// Small per-user settings as text by key (the model list, ...). Never secrets: keys stay in the
	// environment or the Windows Credential Manager. Any thread.
	// The UI reads settings every frame and writes one when a switch is flipped, also while an index run writes for
	// minutes: so reads come from memory once read, and a change goes to memory at once and is queued on the writer of
	// app.db (fire and forget: that file holds only small, short writes, and the index never writes into it). A setting
	// is therefore never waited for on the UI thread; Flush waits (up to 2 s) for what is queued, the destructor for up
	// to 3 s when the database is busy. A change that failed to save stays marked and is queued again by the next Set or
	// Flush. Settings saved by another instance are picked up within about a second (PRAGMA data_version), except for
	// keys changed here and not saved yet: the last writer wins.
	class AppConfigStore
	{
	public:
		explicit AppConfigStore(Database& database);
		~AppConfigStore();
		AppConfigStore(const AppConfigStore&) = delete;
		AppConfigStore& operator=(const AppConfigStore&) = delete;

		std::optional<std::string> Get(const std::string& key);
		// Reads every setting in one query, off the UI thread (start-up). From then on a key that is not stored is known
		// to be absent, so Get never goes to the database on the calling thread. A Set that came meanwhile wins.
		void PreloadAll();
		void Set(const std::string& key, const std::string& value);
		void Remove(const std::string& key);
		// Waits until every change so far is in the database (tests, export). False when one could not be written.
		bool Flush();

	private:
		struct Change
		{
			std::optional<std::string> value;   // nullopt: remove
			std::uint64_t version = 0;          // which Set this is, so an older save never clears a newer change
			bool inFlight = false;
		};
		struct Save
		{
			std::future<void> done;
			std::string key;
			std::uint64_t version = 0;
		};

		void Queue(const std::string& key, std::optional<std::string> value);
		void QueueWrite(const std::string& key, Change& change);   // lock held
		void RequeueFailed();   // lock held: queues the changes whose last try failed
		void Reap();   // lock held: settles the saves that are done
		void RefresherLoop(std::stop_token stop);
		void RefreshFromDatabase(Connection& connection);   // refresher thread, without the lock

		Database& database;
		std::mutex mutex;
		std::map<std::string, std::optional<std::string>> cache;     // nullopt: known to be absent
		std::map<std::string, Change> pending;                      // not saved yet (or failed)
		std::deque<Save> saves;
		std::uint64_t versionCounter = 0;
		bool failed = false;
		bool allLoaded = false;          // PreloadAll ran: a key missing from the cache is not stored
		std::int64_t dataVersion = -1;   // refresher thread only
		std::condition_variable_any wakeRefresher;
		std::jthread refresher;          // last: stops before the rest goes
	};
}
