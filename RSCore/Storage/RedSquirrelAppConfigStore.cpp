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
		: database(database.ForApp())
	{
		refresher = std::jthread([this](std::stop_token stop) { RefresherLoop(stop); });
	}

	AppConfigStore::~AppConfigStore()
	{
		refresher.request_stop();
		wakeRefresher.notify_all();
		if (refresher.joinable())
			refresher.join();
		// What is queued is written by the writer of the file; wait for it for a while, trying again what failed.
		const auto giveUpAt = std::chrono::steady_clock::now() + std::chrono::seconds(3);
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lock(mutex);
				Reap();
				if (pending.empty())
					return;
				RequeueFailed();
				if (std::chrono::steady_clock::now() >= giveUpAt)
				{
					Log(LogLevel::Warning, std::to_string(pending.size()) + " setting changes could not be saved before closing");
					return;
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}

	std::optional<std::string> AppConfigStore::Get(const std::string& key)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			const auto found = cache.find(key);
			if (found != cache.end())
				return found->second;
			if (allLoaded)
				return std::nullopt;   // everything stored was loaded: this key is not stored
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

	void AppConfigStore::PreloadAll()
	{
		std::map<std::string, std::string> stored;
		Statement rows = database.ForThisThread().Prepare("SELECT key, value FROM app_config");
		while (rows.Step())
			stored[rows.Text(0)] = rows.Text(1);
		std::lock_guard<std::mutex> lock(mutex);
		for (const auto& [key, value] : stored)
			cache.emplace(key, value);   // a Set that came meanwhile (already in the cache) wins
		allLoaded = true;
	}

	void AppConfigStore::Queue(const std::string& key, std::optional<std::string> value)
	{
		// No log line here: Log takes a process-wide lock that a slow sink (a file on a slow disk) can hold for a long time.
		std::lock_guard<std::mutex> lock(mutex);
		cache[key] = value;
		Change& change = pending[key];
		change.value = std::move(value);
		change.version = ++versionCounter;
		change.inFlight = false;
		failed = false;   // a Flush from now on waits for this change's own try
		Reap();
		RequeueFailed();   // also what an earlier try could not write
	}

	void AppConfigStore::Set(const std::string& key, const std::string& value)
	{
		Queue(key, value);
	}

	void AppConfigStore::Remove(const std::string& key)
	{
		Queue(key, std::nullopt);
	}

	void AppConfigStore::QueueWrite(const std::string& key, Change& change)
	{
		change.inFlight = true;
		Save save;
		save.key = key;
		save.version = change.version;
		save.done = database.WriteAsync("settings.save", [key, value = change.value](Connection& connection)
		{
			if (value)
				connection.Prepare("INSERT INTO app_config(key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value")
					.Bind(1, key).Bind(2, *value).Run();
			else
				connection.Prepare("DELETE FROM app_config WHERE key = ?").Bind(1, key).Run();
		});
		saves.push_back(std::move(save));
	}

	void AppConfigStore::RequeueFailed()
	{
		for (auto& [key, change] : pending)
			if (!change.inFlight)
				QueueWrite(key, change);
	}

	void AppConfigStore::Reap()
	{
		for (auto save = saves.begin(); save != saves.end();)
		{
			if (save->done.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
			{
				++save;
				continue;
			}
			bool saved = true;
			try
			{
				save->done.get();
			}
			catch (const std::exception& problem)
			{
				saved = false;
				Log(LogLevel::Warning, std::string("Saving settings failed; tried again shortly: ") + problem.what());
			}
			catch (...)
			{
				saved = false;   // whatever it was, the next try comes
			}
			const auto found = pending.find(save->key);
			if (found != pending.end() && found->second.version == save->version)
			{
				if (saved)
					pending.erase(found);
				else
				{
					found->second.inFlight = false;   // stays pending; the next Set or Flush queues it again
					failed = true;
				}
			}
			save = saves.erase(save);
		}
	}

	bool AppConfigStore::Flush()
	{
		// Bounded: a caller on the UI thread never waits longer than this for a busy database.
		const auto giveUpAt = std::chrono::steady_clock::now() + std::chrono::seconds(2);
		{
			std::unique_lock<std::mutex> lock(mutex);
			failed = false;
			RequeueFailed();
		}
		for (;;)
		{
			{
				std::unique_lock<std::mutex> lock(mutex);
				Reap();
				if (pending.empty())
					return true;
				const bool anyInFlight = std::any_of(pending.begin(), pending.end(), [](const auto& item) { return item.second.inFlight; });
				if (!anyInFlight)
					return false;   // every try failed; a later Set or Flush tries again
				if (std::chrono::steady_clock::now() >= giveUpAt)
				{
					Log(LogLevel::Warning, "Settings: saving is still going on after 2 s; not waiting any longer");
					return false;
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}

	void AppConfigStore::RefreshFromDatabase(Connection& connection)
	{
		// Another instance (or the CLI) may have saved settings: data_version moves when any other connection commits to
		// this file. Only settings and the like are in it, so it moves rarely.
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
		if (allLoaded)
			for (const auto& [key, text] : stored)
				if (pending.count(key) == 0)
					cache.emplace(key, text);   // saved by another instance: a key not cached is read as absent after PreloadAll
	}

	void AppConfigStore::RefresherLoop(std::stop_token stop)
	{
		SetBusyBudgetForThisThread(std::chrono::milliseconds(500));   // short tries, so closing is never held for long
		std::unique_lock<std::mutex> lock(mutex);
		while (!stop.stop_requested())
		{
			wakeRefresher.wait_for(lock, stop, std::chrono::seconds(1), [] { return false; });
			if (stop.stop_requested())
				return;
			const bool idle = pending.empty();
			lock.unlock();
			if (idle)
			{
				try
				{
					RefreshFromDatabase(database.ForThisThread());
				}
				catch (...)
				{
					// the cache stays as it is; the next second tries again
				}
			}
			lock.lock();
		}
	}
}
