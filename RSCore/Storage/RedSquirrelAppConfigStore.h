#pragma once

#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// Small per-user settings as text by key (the model list, ...). Never secrets: keys stay in the
	// environment or the Windows Credential Manager. Any thread.
	// The UI reads settings every frame and writes one when a switch is flipped, also while an index run writes for
	// minutes: so reads come from memory once read, and writes go to memory at once and to the database from a writer
	// thread of this store. A setting is therefore never waited for on the UI thread; the destructor (and Flush)
	// writes what is still pending (trying for up to 3 s when the database is busy). Settings saved by another instance
	// are picked up within about a second (PRAGMA data_version), except for keys changed here and not saved yet: the
	// last writer wins.
	class AppConfigStore
	{
	public:
		explicit AppConfigStore(Database& database);
		~AppConfigStore();
		AppConfigStore(const AppConfigStore&) = delete;
		AppConfigStore& operator=(const AppConfigStore&) = delete;

		std::optional<std::string> Get(const std::string& key);
		void Set(const std::string& key, const std::string& value);
		void Remove(const std::string& key);
		// Waits until every change so far is in the database (tests, export). False when one could not be written.
		bool Flush();

	private:
		void WriterLoop(std::stop_token stop);
		void RefreshFromDatabase(Connection& connection);   // writer thread, without the lock
		bool WritePending(std::unique_lock<std::mutex>& lock);   // takes the pending changes, writes them without the lock

		Database& database;
		std::mutex mutex;
		std::condition_variable_any changed;
		std::condition_variable written;
		std::map<std::string, std::optional<std::string>> cache;     // nullopt: known to be absent
		std::map<std::string, std::optional<std::string>> pending;   // nullopt: remove
		std::uint64_t queued = 0;   // changes asked for so far
		std::uint64_t stored = 0;   // changes written so far
		bool failed = false;
		std::int64_t dataVersion = -1;   // writer thread only
		std::jthread writer;        // last: stops before the rest goes
	};
}
