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
	// Closing or restarting APACE without leaving its "Unsaved Changes" dialog behind: where that stands.
	struct ApaceCloseState
	{
		enum class Phase
		{
			None,            // nothing asked
			Asking,          // putting back what the link changed, asking APACE what is unsaved
			Dirty,           // APACE has unsaved changes: the person chooses Save, Discard or Cancel
			Closing,         // app.close sent, waiting for APACE to end
			AnswerInApace,   // this APACE cannot be asked: its own dialog may be open, the person answers it there
			Closed,
			Failed,
		};
		Phase phase = Phase::None;
		bool restart = false;
		std::vector<std::string> modules;   // Dirty: what APACE names as unsaved
		std::string message;                // Failed and AnswerInApace: what to tell the person
	};
	const char* ApaceClosePhaseName(ApaceCloseState::Phase phase);   // none, asking, dirty, closing, answer, closed, failed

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
		void RequestRestart();                             // the same as RequestClose(true)
		// Close (or restart) APACE cleanly, in this order: a running process stops it ("stop the run first"); simulation
		// the link switched on itself is switched back off (an axis still moving stops it); APACE is asked what is
		// unsaved; with nothing unsaved it is closed at once (app.close discard), else CloseState() becomes Dirty and
		// waits for AnswerClose. The link never sends APACE's plain quit, which can open its Unsaved Changes dialog. Otherwise CloseState() becomes Dirty and waits for AnswerClose.
		void RequestClose(bool restart);
		void AnswerClose(bool save);                       // Dirty: close with "save" or with "discard"
		void CancelClose();                                // Dirty or AnswerInApace: leave APACE open
		std::shared_ptr<const ApaceCloseState> CloseState() const;   // never null
		// What APACE named as unsaved when the link connected, before the link sent any command: for the notice
		// "APACE had unsaved changes before RedSquirrel started: save them in APACE". Empty when there was nothing, when
		// this APACE cannot be asked, or when not connected. Looked at again on RequestRefresh.
		std::vector<std::string> UnsavedAtStart() const;
		// The one connection to APACE. An integration run talks through it too (APACE may accept only one client): its
		// calls take turns with the link's own, one exchange at a time. Blocking: never from the UI thread.
		ApaceLinkClient& Client() { return client; }
		// The APACE page is on screen this frame: as Show(), and the page's parts are read too.
		void ShowPage();
		void CheckProcesses(const std::vector<std::string>& names) { client.CheckProcesses(names); }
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
			enum class Kind { Command, Run, Start, Restart, Refresh, Poll, Close };
			Kind kind = Kind::Command;
			std::string text;
		};

		void Enqueue(Request request);
		void EnsureTask();
		void Work(TaskContext& context);
		bool StartAndWait(std::string& error, const TaskContext& context);
		void CloseApace(std::string mode, const TaskContext& context);   // "ask", "save" or "discard"; on the task's thread
		void PublishClose(ApaceCloseState::Phase phase, const std::vector<std::string>& modules = {}, const std::string& message = {});
		bool WaitUntilGone(std::chrono::milliseconds timeout, const TaskContext& context);
		void NoteSession(const ApaceLinkSnapshot& snapshot, bool refreshAsked);   // on the task's thread, after every poll
		// What the link may change in APACE, as it was when the link connected: for putting it back before a close.
		struct Session
		{
			bool known = false;
			bool simulationWasOn = false;
			unsigned long long commandsAtStart = 0;   // the client's count when the link connected: until it moves, nothing was sent
		};
		Session session;                       // on the task's thread only
		std::vector<std::string> unsavedAtStart;   // under mutex
		std::shared_ptr<const ApaceCloseState> closeState = std::make_shared<const ApaceCloseState>();
		bool closeRestart = false;
		std::atomic<bool> closeCancelled{ false };
		std::chrono::steady_clock::time_point pageShown{};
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
