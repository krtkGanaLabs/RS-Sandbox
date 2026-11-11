#include "RedSquirrelAppConfigStore.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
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
		Statement row = database.ForThisThread().Prepare("SELECT value FROM app_config WHERE key = ?");
		row.Bind(1, key);
		if (row.Step())
			value = row.Text(0);
		std::lock_guard<std::mutex> lock(mutex);
		return cache.emplace(key, std::move(value)).first->second;   // a Set that came meanwhile wins
	}

	void AppConfigStore::Set(const std::string& key, const std::string& value)
	{
		{
			std::lock_guard<std::mutex> lock(mutex);
			cache[key] = value;
			pending[key] = value;
			++queued;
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
		}
		changed.notify_all();
	}

	bool AppConfigStore::Flush()
	{
		std::unique_lock<std::mutex> lock(mutex);
		const std::uint64_t target = queued;
		changed.notify_all();
		written.wait(lock, [&] { return (stored >= target || failed); });
		return !failed;
	}

	bool AppConfigStore::WritePending(std::unique_lock<std::mutex>& lock)
	{
		std::map<std::string, std::optional<std::string>> batch;
		batch.swap(pending);
		const std::uint64_t upTo = queued;
		lock.unlock();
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
		lock.lock();
		if (ok)
			stored = (std::max)(stored, upTo);
		else
			for (auto& [key, value] : batch)
				pending.emplace(key, std::move(value));   // a newer change made meanwhile stays
		return ok;
	}

	void AppConfigStore::WriterLoop(std::stop_token stop)
	{
		std::unique_lock<std::mutex> lock(mutex);
		int failures = 0;
		for (;;)
		{
			changed.wait_for(lock, stop, std::chrono::milliseconds(failures > 0 ? 500 : 60000), [this] { return !pending.empty(); });
			if (!pending.empty())
			{
				failures = WritePending(lock) ? 0 : failures + 1;
				failed = (failures >= 3);   // Flush stops waiting; the loop keeps trying while the store lives
				written.notify_all();
			}
			if (stop.stop_requested() && (pending.empty() || failures >= 3))
				return;
		}
	}
}
