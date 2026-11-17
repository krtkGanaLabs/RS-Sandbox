#include "RedSquirrelAdoSync.h"

#include <future>

#include "RedSquirrelLog.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel::ado
{
	AdoSyncMode AdoSyncModeFrom(const std::string& setting)
	{
		if (setting == "manual")
			return AdoSyncMode::Manual;
		if (setting == "off")
			return AdoSyncMode::Off;
		return AdoSyncMode::Auto;
	}

	const char* AdoSyncModeName(AdoSyncMode mode)
	{
		return mode == AdoSyncMode::Manual ? "manual" : mode == AdoSyncMode::Off ? "off" : "auto";
	}

	AdoSyncMode EffectiveAdoSyncMode(AdoSyncMode chosen, bool offline)
	{
		return (offline ? AdoSyncMode::Off : chosen);
	}

	AdoSync::AdoSync(AdoStore& storeToUse, AdoSyncSetup setupToUse, AdoSyncMode modeToUse)
		: store(storeToUse), setup(std::move(setupToUse)), mode(modeToUse), team(setup.team)
	{
		AdoSnapshot stored;
		try
		{
			if (std::optional<AdoSnapshot> loaded = store.Load(setup.repositoryId))
				stored = std::move(*loaded);
		}
		catch (const std::exception& problem)
		{
			Log(LogLevel::Warning, std::string("ADO copy not read: ") + problem.what());
		}
		stored.target = setup.target;
		published.Publish(std::make_shared<const AdoSnapshot>(std::move(stored)));
		off = mode == AdoSyncMode::Off;
		lastActivity = NowSeconds();
		worker = std::jthread([this](std::stop_token stop) { Run(stop); });
	}

	AdoSync::~AdoSync()
	{
		cancelFetch = true;   // a read in flight gives up at once
		worker.request_stop();
		wake.notify_all();
	}

	void AdoSync::SetMode(AdoSyncMode modeToUse)
	{
		{
			std::lock_guard lock(mutex);
			mode = modeToUse;
			off = modeToUse == AdoSyncMode::Off;
			if (off && !onceRunning)
				cancelFetch = true;
		}
		wake.notify_all();
	}

	void AdoSync::SetTeam(std::string teamToUse)
	{
		std::lock_guard lock(mutex);
		team = std::move(teamToUse);
	}

	void AdoSync::RefreshNow()
	{
		{
			std::lock_guard lock(mutex);
			if (mode == AdoSyncMode::Off)
				return;
			refreshAsked = true;
		}
		wake.notify_all();
	}

	void AdoSync::RefreshOnce()
	{
		{
			std::lock_guard lock(mutex);
			if (setup.fetch == nullptr)
				return;
			refreshAsked = true;
			onceAsked = true;
		}
		wake.notify_all();
	}

	void AdoSync::NoteActivity()
	{
		lastActivity = NowSeconds();
	}

	void AdoSync::Forget()
	{
		store.Forget(setup.repositoryId);
		AdoSnapshot empty;
		empty.target = setup.target;
		published.Publish(std::make_shared<const AdoSnapshot>(std::move(empty)));
	}

	std::shared_ptr<const AdoSnapshot> AdoSync::Snapshot() const
	{
		return published.Get();
	}

	AdoPassStats AdoSync::LastPassStats() const
	{
		std::lock_guard lock(mutex);
		return lastStats;
	}

	AdoSyncStatus AdoSync::Status() const
	{
		std::lock_guard lock(mutex);
		const std::shared_ptr<const AdoSnapshot> current = published.Get();
		return { mode, syncing, setup.fetch != nullptr, current->fetchedAt, current->triedAt, current->error, current->signedInAs };
	}

	bool AdoSync::ShouldRun(std::int64_t now) const
	{
		if (refreshAsked && onceAsked)
			return true;
		if (mode == AdoSyncMode::Off)
			return false;
		if (refreshAsked)
			return true;
		const bool due = now - published.Get()->triedAt >= setup.interval.count();
		const bool someoneThere = now - lastActivity.load() < setup.idleAfter.count();
		return (mode == AdoSyncMode::Auto && setup.fetch != nullptr && due && someoneThere);
	}

	void AdoSync::Run(std::stop_token stop)
	{
		SetThreadRoleName("ado network");
		SetFetchCancel(&cancelFetch);
		const std::stop_callback stopReads(stop, [this] { cancelFetch = true; });
		// The pool does the parsing; the job owns what it needs, so a pass that stops can leave one behind.
		const auto inPool = [](std::function<void()> work) -> std::future<void>
		{
			const auto done = std::make_shared<std::promise<void>>();
			std::future<void> result = done->get_future();
			TaskHub::Instance().Submit("Azure DevOps parse", TaskKind::Ado, [work = std::move(work), done](TaskContext&)
			{
				try
				{
					work();
					done->set_value();
				}
				catch (...)
				{
					done->set_exception(std::current_exception());
				}
			});   // dropped before it starts: the promise breaks and the pass sees a stop
			return result;
		};

		std::unique_lock lock(mutex);
		while (!stop.stop_requested())
		{
			if (mode == AdoSyncMode::Off && !onceAsked)
				refreshAsked = false;   // a Refresh asked before going off is dropped, or the wait below would never block
			if (!ShouldRun(NowSeconds()))
			{
				// Woken by Refresh, a mode change or stop; otherwise look again in a while (activity, the interval).
				wake.wait_for(lock, stop, std::chrono::seconds(15), [this] { return refreshAsked; });
				continue;
			}
			const bool once = onceAsked;
			const bool askedByPerson = refreshAsked;
			refreshAsked = false;
			onceAsked = false;
			syncing = true;
			onceRunning = once;
			cancelFetch = (stop.stop_requested() || (mode == AdoSyncMode::Off && !once));
			const std::shared_ptr<const AdoSnapshot> previous = published.Get();
			const std::string teamNow = team;
			lock.unlock();   // no lock across the network

			std::atomic<bool> stoppedFromDrawer{ false };
			AdoSnapshot next;
			AdoPassStats stats;
			{
				// Its own scope: the task ends (and takes the hub's lock) before this thread takes the sync lock again.
				ScopedTask task(TaskHub::Instance(), "Azure DevOps sync", TaskKind::Ado, [this, &stoppedFromDrawer]
				{
					stoppedFromDrawer = true;
					cancelFetch = true;
				});
				AdoSyncHooks hooks;
				hooks.stopped = [this, &stop, once, &stoppedFromDrawer] { return (stop.stop_requested() || stoppedFromDrawer.load() || (off.load() && !once)); };
				hooks.parseAsync = inPool;
				hooks.step = [this](const AdoSnapshot& partial) { published.Publish(std::make_shared<const AdoSnapshot>(partial)); };
				hooks.incremental = !askedByPerson;   // a person's Refresh reads everything
				hooks.reuseForSeconds = setup.reuseDetailsFor.count();
				hooks.stats = &stats;
				next = SyncPass(setup.target, teamNow, setup.fetch, *previous, hooks);
				if (stoppedFromDrawer.load())
					task.End(TaskState::Cancelled);   // checked first: a stopped sync usually carries an error text too
				else if (!next.error.empty())
					task.End(TaskState::Failed, next.error);
			}
			if (next.error == "stopped")
			{
				// A stopped pass changed nothing worth writing: the stored copy is still the last complete one.
				// Show it and end "syncing" at once, with no database write (a first connection on this thread,
				// a busy store or a slow disk must not keep the switch-off waiting).
				published.Publish(std::make_shared<const AdoSnapshot>(std::move(next)));
				lock.lock();
				lastStats = stats;
				onceRunning = false;
				syncing = false;
				continue;
			}
			const auto finished = std::make_shared<const AdoSnapshot>(std::move(next));
			try
			{
				// The JSON is built in the pool; this thread only hands it to the store.
				const auto json = std::make_shared<std::string>();
				std::future<void> building = inPool([json, finished] { *json = SnapshotToJson(*finished); });
				while (building.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready && !stop.stop_requested())
				{
				}
				if (building.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
				{
					building.get();
					store.SaveJson(setup.repositoryId, *json, finished->fetchedAt);
				}
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("ADO copy not saved: ") + problem.what());
			}
			if (!finished->error.empty())
				Log(LogLevel::Info, "ADO sync: " + finished->error);

			published.Publish(finished);
			lock.lock();
			lastStats = stats;
			onceRunning = false;
			syncing = false;
		}
		SetFetchCancel(nullptr);
	}
}
