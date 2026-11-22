#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "RedSquirrelApaceLinkClient.h"
#include "RedSquirrelApaceProcessCatalog.h"
#include "RedSquirrelApaceRun.h"
#include "RedSquirrelApaceRunner.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	// What the app holds of the APACE link. The UI thread only asks (Show, Watch, Request...) and reads snapshots;
	// nothing here blocks it. All talking to APACE happens in ONE task of the task hub (key "apace.link"): it takes the
	// requests in order, polls the state in between while a card or the page shows, and ends when nobody looks any
	// more. So only one job ever holds the connection, and the Activity drawer shows one entry, not one per poll.
	class ApaceLinkService
	{
	public:
		struct Options
		{
			std::string program;                                  // the APACE .exe Run APACE starts (ApaceRunner::FindProgram)
			std::string workspace;                                // Settings > APACE workspace folder, may be empty
			int port = kApaceDefaultPort;                         // only for the messages
			std::chrono::milliseconds readyTimeout{ 20000 };      // how long a started APACE may take to answer
			std::chrono::milliseconds pollEvery{ 300 };
			std::chrono::milliseconds lookTimeout{ 2000 };        // without a Show for this long, polling ends
			std::filesystem::path catalogFile;                    // where the last process lists are kept; empty: not kept
		};

		ApaceLinkService(TaskHub& hubToUse, ApaceRunner& runnerToUse, std::unique_ptr<ApaceTransport> transport,
			const ApaceLinkClient::Timing& timing = ApaceLinkClient::Timing());
		~ApaceLinkService();
		ApaceLinkService(const ApaceLinkService&) = delete;
		ApaceLinkService& operator=(const ApaceLinkService&) = delete;

		void Configure(const Options& optionsToUse);
		// Called after every published change, on the task's thread: the app posts a redraw to the UI thread from it.
		void SetOnChanged(std::function<void()> listener);

		// A card or the page is on screen this frame: keeps the state fresh. Cheap; call it every frame it is drawn.
		void Show();
		void Watch(const std::string& process);
		void RequestCommand(const std::string& line);
		void RequestRun(const std::string& process);       // the checked chain; its report is RunReport()
		void RequestStart();                               // Run APACE and wait until it answers
		void RequestRestart();                             // quit, wait until it is gone, start again
		void RequestRefresh();                             // fetch the process names again now
		void RequestPoll();                                // read the state once (the status chip's glance)
		void SetCatalogFile(const std::filesystem::path& file);
		// The process names: fetched when the link connects and on RequestRefresh, else the kept list of this
		// workspace and port ("from last connect"). Never null.
		std::shared_ptr<const ApaceProcessCatalog> Catalog() const;

		std::shared_ptr<const ApaceLinkSnapshot> Snapshot() const { return client.Snapshot(); }
		std::shared_ptr<const ApaceRunReport> RunReport() const;   // the last chain, live while it runs; never null
		std::string LastStartProblem() const;                      // why the last start did not get an answer, or empty
		void ClearStartProblem();
		bool Busy() const { return working.load(); }
		// Tests and exit: true when the task has ended within the time.
		bool WaitUntilIdle(std::chrono::milliseconds timeout) const;
		void Shutdown();   // no new work, and the running task ends at its next step

	private:
		struct Request
		{
			enum class Kind { Command, Run, Start, Restart, Refresh, Poll };
			Kind kind = Kind::Command;
			std::string text;
		};

		void Enqueue(Request request);
		void EnsureTask();
		void Work(TaskContext& context);
		bool StartAndWait(std::string& error, const TaskContext& context);
		void Publish(const ApaceRunReport& report);
		void Changed();
		void KeepCatalog(const ApaceLinkSnapshot& snapshot, bool refreshAsked);   // on the task's thread
		std::shared_ptr<const ApaceProcessCatalog> catalog;
		std::string catalogKey;        // the workspace and port the catalog belongs to; "" until it was looked up
		bool catalogLoaded = false;
		bool wasReachable = false;

		TaskHub& hub;
		ApaceRunner& runner;
		ApaceLinkClient client;
		mutable std::mutex mutex;              // options, queue, report, listener, lastShown
		std::condition_variable wake;
		Options options;
		std::deque<Request> queue;
		std::shared_ptr<const ApaceRunReport> report;
		std::string startProblem;
		std::function<void()> onChanged;
		std::chrono::steady_clock::time_point lastShown{};
		std::atomic<bool> working{ false };
		std::atomic<bool> closing{ false };
	};
}
