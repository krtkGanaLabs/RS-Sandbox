#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "RedSquirrelAdoStore.h"
#include "RedSquirrelSnapshot.h"

namespace redsquirrel::ado
{
	// Auto: a pass on open and every interval while someone uses the window. Manual: only on Refresh.
	// Off: no pass at all, nothing leaves this PC; the stored copy still shows.
	enum class AdoSyncMode { Auto, Manual, Off };
	AdoSyncMode AdoSyncModeFrom(const std::string& setting);   // the ado_sync setting; unknown is Auto
	const char* AdoSyncModeName(AdoSyncMode mode);
	// The mode that runs: Offline (no model, nothing leaves this PC) holds the sync off whatever ado_sync says;
	// the person's choice comes back once connected.
	AdoSyncMode EffectiveAdoSyncMode(AdoSyncMode chosen, bool offline);

	struct AdoSyncSetup
	{
		std::string repositoryId;
		AdoTarget target;
		std::string team;                        // empty: "<project> Team"
		AdoFetch fetch;                          // null when this build has no ADO reader
		std::chrono::seconds interval{ 300 };
		std::chrono::seconds idleAfter{ 600 };   // Auto pauses when the window had no input for this long
		std::chrono::seconds reuseDetailsFor{ 900 };   // timed passes re-read only changed pull requests, and all of them after this long
	};

	struct AdoSyncStatus
	{
		AdoSyncMode mode = AdoSyncMode::Auto;
		bool syncing = false;
		bool canFetch = false;     // a reader is built in
		std::int64_t fetchedAt = 0;
		std::int64_t triedAt = 0;
		std::string error;
		std::string signedInAs;
	};

	// The one place RedSquirrel reads Azure DevOps. One network owner thread runs the passes and does only the reads
	// (and the store write); parsing and the copy's JSON run in the TaskHub pool. Callers only ask (Refresh, a mode)
	// and read the published Snapshot without a lock or a query. The copy is published after each stage of a pass
	// (pull requests, then the finished pass); only a finished pass is saved, and it is saved before it is shown.
	class AdoSync
	{
	public:
		AdoSync(AdoStore& store, AdoSyncSetup setup, AdoSyncMode mode);
		~AdoSync();
		AdoSync(const AdoSync&) = delete;
		AdoSync& operator=(const AdoSync&) = delete;

		void SetMode(AdoSyncMode mode);   // Off also stops a running pass between two calls
		void SetTeam(std::string team);
		void RefreshNow();                // a person pressed Refresh; nothing happens when Off
		// One read on a person's click even when Off (offline holds the sync off): the copy is brought up to date
		// once and the mode stays as it was. Nothing happens without a reader.
		void RefreshOnce();
		void NoteActivity();              // the window got input
		void Forget();                    // drops the stored copy and the one on show

		std::shared_ptr<const AdoSnapshot> Snapshot() const;
		AdoSyncStatus Status() const;
		std::uint64_t Version() const { return published.Version(); }   // grows with every published copy (a stage or a pass)
		AdoPassStats LastPassStats() const;
		const AdoTarget& Target() const { return setup.target; }

	private:
		void Run(std::stop_token stop);
		bool ShouldRun(std::int64_t now) const;   // under the lock

		AdoStore& store;
		const AdoSyncSetup setup;
		mutable std::mutex mutex;
		std::condition_variable_any wake;
		redsquirrel::Snapshot<AdoSnapshot> published;
		AdoPassStats lastStats;
		AdoSyncMode mode;
		std::string team;
		bool refreshAsked = false;
		bool onceAsked = false;   // RefreshOnce: this pass runs whatever the mode
		bool syncing = false;
		std::atomic<bool> off{ false };
		std::atomic<bool> onceRunning{ false };
		std::atomic<bool> cancelFetch{ false };   // watched by the reader on the network thread (SetFetchCancel)
		std::atomic<std::int64_t> lastActivity{ 0 };
		std::jthread worker;   // last: joined before the rest goes
	};
}
