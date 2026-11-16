#include "RedSquirrelAppConfigStore.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "RedSquirrelLog.h"

namespace redsquirrel
{
	AppConfigStore::AppConfigStore(Database& database)
		: database(database)
	{
		writer = std::jthread([this](std::stop_token stop) { WriterLoop(stop); });
	}

	AppConfigStore::~AppConfigStore()
	{
		writer.request_stop();
		changed.notify_all();
		if (writer.joinable())
			writer.join();   // the loop writes what is pending before it ends
	}

	std::optional<std::string> AppConfigStore::Get(const std::string& key)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = cache.find(key);
			if (found != cache.end())
				return found->second;
		}
		// The first read of a key goes to the database, without the lock (a WAL read never waits for a writer).
		std::optional<std::string> value;
		try
		{
			Statement row = database.ForThisThread().Prepare("SELECT value FROM app_config WHERE key = ?");
			row.Bind(1, key);
			if (row.Step())
				value = row.Text(0);
		}
		catch (const std::exception& problem)
		{
			// Called on the UI thread: a busy or damaged database must not end the program. Not cached, so the next call tries again.
			Log(LogLevel::Warning, "Reading setting \"" + key + "\" failed: " + problem.what());
			return std::nullopt;
		}
		std::lock_guard<std::mutex> lock(mutex);
		return cache.emplace(key, std::move(value)).first->second;   // a Set that came meanwhile wins
	}

	void AppConfigStore::Set(const std::string& key, const std::string& value)
	{
		{   // no log line here: Log takes a process-wide lock that a slow sink (a file on a slow disk) can hold for a long time
			std::lock_guard<std::mutex> lock(mutex);
			cache[key] = value;
			pending[key] = value;
			++queued;
			failed = false;   // a Flush from now on waits for this change's own try
		}
		changed.notify_all();
	}

	void AppConfigStore::Remove(const std::string& key)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			cache[key] = std::nullopt;
			pending[key] = std::nullopt;
			++queued;
			failed = false;
		}
		changed.notify_all();
	}

	bool AppConfigStore::Flush()
	{
		std::unique_lock<std::mutex> lock(mutex);
		const std::uint64_t target = queued;
		changed.notify_all();
		// Bounded: a caller on the UI thread never waits longer than this for a busy database.
		const bool done = written.wait_for(lock, std::chrono::seconds(2), [&] { return (stored >= target || failed); });
		if (!done)
			Log(LogLevel::Warning, "Settings: saving is still going on after 2 s; not waiting any longer");
		return (done && !failed);
	}

	bool AppConfigStore::WritePending(std::unique_lock<std::mutex>& lock)
	{
		std::map<std::string, std::optional<std::string>> batch;
		batch.swap(pending);
		const std::uint64_t upTo = queued;
		lock.unlock();
		std::string keys;   // the changes are named here, on the writer thread, so the UI thread never logs
		for (const auto& [key, value] : batch)
			keys += (keys.empty() ? "" : ", ") + key;
		Log(LogLevel::Debug, "Settings: saving " + std::to_string(batch.size()) + " change(s): " + keys);
		bool ok = true;
		try
		{
			Connection& connection = database.ForThisThread();
			Transaction transaction(connection);
			Statement upsert = connection.Prepare(
				"INSERT INTO app_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value");
			Statement remove = connection.Prepare("DELETE FROM app_config WHERE key = ?");
			for (const auto& [key, value] : batch)
			{
				Statement& statement = value ? upsert : remove;
				statement.Bind(1, key);
				if (value)
					statement.Bind(2, *value);
				statement.Run();
				statement.Reset();
			}
			transaction.Commit();
		}
		catch (const std::exception& problem)
		{
			ok = false;
			Log(LogLevel::Warning, std::string("Saving settings failed; tried again shortly: ") + problem.what());
		}
		catch (...)
		{
			ok = false;   // whatever it was, the writer thread lives on and tries again
			Log(LogLevel::Warning, "Saving settings failed; tried again shortly");
		}
		lock.lock();
		if (ok)
		{
			stored = (std::max)(stored, upTo);
			Log(LogLevel::Debug, "Settings: saved " + std::to_string(batch.size()) + " change(s)");
		}
		else
			for (auto& [key, value] : batch)
				pending.emplace(key, std::move(value));   // a newer change made meanwhile stays
		return ok;
	}

	void AppConfigStore::RefreshFromDatabase(Connection& connection)
	{
		// Another instance (or the CLI) may have saved settings: data_version moves when any other connection commits.
		// The index's writes move it too, so this costs one small read now and then while an index run writes.
		Statement version = connection.Prepare("PRAGMA data_version");
		const std::int64_t now = version.Step() ? version.Int(0) : 0;
		if (now == dataVersion)
			return;
		dataVersion = now;
		std::map<std::string, std::string> stored;
		Statement rows = connection.Prepare("SELECT key, value FROM app_config");
		while (rows.Step())
			stored[rows.Text(0)] = rows.Text(1);
		std::lock_guard<std::mutex> lock(mutex);
		for (auto& [key, value] : cache)
		{
			if (pending.count(key) > 0)
				continue;   // changed here and not saved yet: this instance's change is the newer one
			const auto found = stored.find(key);
			value = found == stored.end() ? std::optional<std::string>() : std::optional<std::string>(found->second);
		}
	}

	void AppConfigStore::WriterLoop(std::stop_token stop)
	{
		SetBusyBudgetForThisThread(std::chrono::milliseconds(500));   // short tries, so closing is never held for long
		std::unique_lock<std::mutex> lock(mutex);
		int failures = 0;
		std::optional<std::chrono::steady_clock::time_point> giveUpAt;   // set when the store is going away
		for (;;)
		{
			if (!stop.stop_requested())
				changed.wait_for(lock, stop, std::chrono::seconds(1), [this] { return !pending.empty(); });
			if (stop.stop_requested() && !giveUpAt)
				giveUpAt = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			if (!pending.empty())
			{
				bool ok = false;
				try
				{
					ok = WritePending(lock);
				}
				catch (...)
				{
					if (!lock.owns_lock())
						lock.lock();
				}
				failures = ok ? 0 : failures + 1;
				failed = (failures >= 3);   // Flush stops waiting; the loop keeps trying while the store lives
				written.notify_all();
				if (!ok)
				{
					// A real pause before the next try, also while stopping (the database may be busy for a moment).
					lock.unlock();
					std::this_thread::sleep_for(std::chrono::milliseconds(stop.stop_requested() ? 100 : 500));
					lock.lock();
				}
			}
			if (stop.stop_requested())
			{
				if (!giveUpAt)   // the stop came while a try was running
					giveUpAt = std::chrono::steady_clock::now() + std::chrono::seconds(3);
				if (pending.empty())
					return;
				if (std::chrono::steady_clock::now() >= *giveUpAt)
				{
					Log(LogLevel::Warning, std::to_string(pending.size()) + " setting changes could not be saved before closing");
					return;
				}
				continue;
			}
			if (pending.empty())
			{
				lock.unlock();
				try
				{
					RefreshFromDatabase(database.ForThisThread());
				}
				catch (...)
				{
					// the cache stays as it is; the next second tries again
				}
				lock.lock();
			}
		}
	}
}
