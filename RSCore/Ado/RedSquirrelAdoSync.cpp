#include "RedSquirrelAdoSync.h"

#include "RedSquirrelLog.h"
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
		published = std::make_shared<const AdoSnapshot>(std::move(stored));
		off = mode == AdoSyncMode::Off;
		lastActivity = NowSeconds();
		worker = std::jthread([this](std::stop_token stop) { Run(stop); });
	}

	AdoSync::~AdoSync()
	{
		worker.request_stop();
		wake.notify_all();
	}

	void AdoSync::SetMode(AdoSyncMode modeToUse)
	{
		{
			std::lock_guard lock(mutex);
			mode = modeToUse;
			off = modeToUse == AdoSyncMode::Off;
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
		std::lock_guard lock(mutex);
		published = std::make_shared<const AdoSnapshot>(std::move(empty));
	}

	std::shared_ptr<const AdoSnapshot> AdoSync::Snapshot() const
	{
		std::lock_guard lock(mutex);
		return published;
	}

	AdoSyncStatus AdoSync::Status() const
	{
		std::lock_guard lock(mutex);
		return { mode, syncing, setup.fetch != nullptr, published->fetchedAt, published->triedAt, published->error, published->signedInAs };
	}

	bool AdoSync::ShouldRun(std::int64_t now) const
	{
		if (refreshAsked && onceAsked)
			return true;
		if (mode == AdoSyncMode::Off)
			return false;
		if (refreshAsked)
			return true;
		const bool due = now - published->triedAt >= setup.interval.count();
		const bool someoneThere = now - lastActivity.load() < setup.idleAfter.count();
		return (mode == AdoSyncMode::Auto && setup.fetch != nullptr && due && someoneThere);
	}

	void AdoSync::Run(std::stop_token stop)
	{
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
			refreshAsked = false;
			onceAsked = false;
			syncing = true;
			const std::shared_ptr<const AdoSnapshot> previous = published;
			const std::string teamNow = team;
			lock.unlock();   // no lock across the network

			std::atomic<bool> stoppedFromDrawer{ false };
			AdoSnapshot next;
			{
				// Its own scope: the task ends (and takes the hub's lock) before this thread takes the sync lock again.
				ScopedTask task(TaskHub::Instance(), "Azure DevOps sync", TaskKind::Ado, [&stoppedFromDrawer] { stoppedFromDrawer = true; });
				next = SyncOnce(setup.target, teamNow, setup.fetch, *previous,
					[this, &stop, once, &stoppedFromDrawer] { return (stop.stop_requested() || stoppedFromDrawer.load() || (off.load() && !once)); });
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
				lock.lock();
				published = std::make_shared<const AdoSnapshot>(std::move(next));
				syncing = false;
				continue;
			}
			try
			{
				store.Save(setup.repositoryId, next);
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("ADO copy not saved: ") + problem.what());
			}
			if (!next.error.empty())
				Log(LogLevel::Info, "ADO sync: " + next.error);

			lock.lock();
			published = std::make_shared<const AdoSnapshot>(std::move(next));
			syncing = false;
		}
	}
}
