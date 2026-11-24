#include "RedSquirrelApaceLinkService.h"

#include <algorithm>
#include <thread>

#include "RedSquirrelActionLog.h"

namespace redsquirrel
{
	ApaceLinkService::ApaceLinkService(TaskHub& hubToUse, ApaceRunner& runnerToUse, std::unique_ptr<ApaceTransport> transport,
		const ApaceLinkClient::Timing& timing)
		: hub(hubToUse), runner(runnerToUse), client(std::move(transport), timing), report(std::make_shared<const ApaceRunReport>()),
		catalog(std::make_shared<const ApaceProcessCatalog>())
	{
	}

	ApaceLinkService::~ApaceLinkService()
	{
		Shutdown();
		WaitUntilIdle(std::chrono::seconds(3));
	}

	void ApaceLinkService::Shutdown()
	{
		closing = true;
		wake.notify_all();
	}

	void ApaceLinkService::Configure(const Options& optionsToUse)
	{
		std::scoped_lock lock(mutex);
		options = optionsToUse;
	}

	void ApaceLinkService::SetOnChanged(std::function<void()> listener)
	{
		std::scoped_lock lock(mutex);
		onChanged = std::move(listener);
	}

	void ApaceLinkService::Show()
	{
		{
			std::scoped_lock lock(mutex);
			lastShown = std::chrono::steady_clock::now();
		}
		EnsureTask();
	}

	void ApaceLinkService::Watch(const std::string& process)
	{
		client.Watch(process);
	}

	void ApaceLinkService::RequestCommand(const std::string& line)
	{
		Enqueue({ Request::Kind::Command, line });
	}

	void ApaceLinkService::RequestRun(const std::string& process)
	{
		Enqueue({ Request::Kind::Run, process });
	}

	void ApaceLinkService::RequestStart()
	{
		Enqueue({ Request::Kind::Start, {} });
	}

	void ApaceLinkService::RequestRestart()
	{
		RequestClose(true);
	}

	const char* ApaceClosePhaseName(ApaceCloseState::Phase phase)
	{
		switch (phase)
		{
		case ApaceCloseState::Phase::Asking: return "asking";
		case ApaceCloseState::Phase::Dirty: return "dirty";
		case ApaceCloseState::Phase::Closing: return "closing";
		case ApaceCloseState::Phase::AnswerInApace: return "answer";
		case ApaceCloseState::Phase::Closed: return "closed";
		case ApaceCloseState::Phase::Failed: return "failed";
		case ApaceCloseState::Phase::None: break;
		}
		return "none";
	}

	void ApaceLinkService::RequestClose(bool restart)
	{
		{
			std::scoped_lock lock(mutex);
			closeRestart = restart;
		}
		closeCancelled = false;
		Enqueue({ Request::Kind::Close, "ask" });
	}

	void ApaceLinkService::AnswerClose(bool save)
	{
		closeCancelled = false;
		Enqueue({ Request::Kind::Close, save ? "save" : "discard" });
	}

	void ApaceLinkService::CancelClose()
	{
		closeCancelled = true;
		PublishClose(ApaceCloseState::Phase::None);
		wake.notify_all();
	}

	std::shared_ptr<const ApaceCloseState> ApaceLinkService::CloseState() const
	{
		std::scoped_lock lock(mutex);
		return closeState;
	}

	void ApaceLinkService::ShowPage()
	{
		{
			std::scoped_lock lock(mutex);
			pageShown = std::chrono::steady_clock::now();
		}
		Show();
	}

	void ApaceLinkService::PublishClose(ApaceCloseState::Phase phase, const std::vector<std::string>& modules, const std::string& message)
	{
		{
			std::scoped_lock lock(mutex);
			auto next = std::make_shared<ApaceCloseState>();
			next->phase = phase;
			next->restart = closeRestart;
			next->modules = modules;
			next->message = message;
			closeState = next;
		}
		Changed();
	}

	// True once APACE is gone: the program this app started has ended, or, for an APACE started elsewhere, nothing answers.
	bool ApaceLinkService::WaitUntilGone(std::chrono::milliseconds timeout, const TaskContext& context)
	{
		const auto until = std::chrono::steady_clock::now() + timeout;
		for (;;)
		{
			if (!runner.Active() && !client.Ping())
				return true;
			if (context.Cancelled() || closing.load() || closeCancelled.load() || std::chrono::steady_clock::now() >= until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(250));
		}
	}

	std::vector<std::string> ApaceLinkService::UnsavedAtStart() const
	{
		std::scoped_lock lock(mutex);
		return unsavedAtStart;
	}

	// After every poll. When the link has just connected (or Refresh was asked): how simulation stands and what is
	// unsaved, before the link sends anything. When the connection is gone, the session is over.
	void ApaceLinkService::NoteSession(const ApaceLinkSnapshot& snapshot, bool refreshAsked)
	{
		if (!snapshot.reachable)
		{
			if (session.known)
			{
				session = Session();
				std::scoped_lock lock(mutex);
				unsavedAtStart.clear();
			}
			return;
		}
		if (snapshot.stalled || !snapshot.app.known)
			return;
		// Until the first command goes out (the link's, or an integration run's on the same connection), simulation is
		// as the person left it: that is the state a close puts back.
		if (session.known && client.CommandsSent() == session.commandsAtStart)
			session.simulationWasOn = snapshot.app.simulation;
		if (session.known && !refreshAsked)
			return;
		if (!session.known)
		{
			session.known = true;
			session.simulationWasOn = snapshot.app.simulation;
			session.commandsAtStart = client.CommandsSent();
			ActionRecordAt(ActionKind::Apace, "session", "connected", ActionClock(),
				std::string("before the link's first command: global simulation is ") + (session.simulationWasOn ? "on" : "off"));
		}
		// APACE refuses app.dirty while an execution is active, and an older APACE does not have it: then nothing is said.
		std::vector<std::string> modules;
		const ApaceReply dirty = client.Read("app.dirty");
		if (KindOfApaceReply(dirty) != ApaceReplyKind::Ok || !ParseApaceDirty(dirty.text, modules))
			modules.clear();
		// What the link itself left unsaved (McPar after it switched simulation on) is not the person's to save.
		if (!session.simulationWasOn && snapshot.app.simulation)
			modules.erase(std::remove(modules.begin(), modules.end(), std::string("McPar")), modules.end());
		std::scoped_lock lock(mutex);
		unsavedAtStart = modules;
	}

	void ApaceLinkService::CloseApace(std::string mode, const TaskContext& context)
	{
		const std::chrono::steady_clock::time_point started = ActionClock();
		bool restart = false;
		{
			std::scoped_lock lock(mutex);
			restart = closeRestart;
		}
		const std::string what = restart ? "restart APACE" : "close APACE";
		const auto fail = [this, &what, &started](const std::string& message)
		{
			ActionRecordAt(ActionKind::Apace, what, "not closed", started, message);
			PublishClose(ApaceCloseState::Phase::Failed, {}, message);
		};
		// APACE stays open and the person ends it there: said once, then waited for without an error.
		const auto waitForThePerson = [this, &what, &started, &context](const std::string& message)
		{
			PublishClose(ApaceCloseState::Phase::AnswerInApace, {}, message);
			ActionRecordAt(ActionKind::Apace, what, "waiting", started, message);
			client.Close();
			const bool gone = WaitUntilGone(std::chrono::minutes(30), context);
			if (!gone && !closeCancelled.load())
				PublishClose(ApaceCloseState::Phase::None);
			return gone;
		};
		bool gone = false;
		if (mode == "ask")
		{
			PublishClose(ApaceCloseState::Phase::Asking);
			if (!client.Ping())
			{
				// Nothing answers: a program this app started is ended as before; there is nothing to ask.
				if (runner.Active())
				{
					runner.Stop();
					runner.WaitUntilDone(std::chrono::seconds(10));
				}
				gone = true;
			}
			else
			{
				// 1. A run is active: the person stops it first. An execution that is over but still held is reset.
				std::shared_ptr<const ApaceLinkSnapshot> before = client.Poll();
				if (before->app.known && !before->app.running.empty())
				{
					fail(before->app.running.front() + " is running: stop the run first");
					return;
				}
				if (before->app.known && before->app.executionActive)
				{
					client.Send("process.resetall");
					before = client.Poll();
				}
				// 2. Simulation the link switched on itself is switched back off. An APACE that does not have sim.off is
				// closed with simulation as it is; any other refusal (an axis still moving, nobody logged in) stops here.
				if (session.known && !session.simulationWasOn && before->app.known && before->app.simulation)
				{
					const ApaceCommandRecord off = client.Send("sim.off", [](const ApaceLinkSnapshot& after) { return (!after.app.simulation); });
					if (off.outcome == ApaceCommandOutcome::Refused && off.detail != kApaceUnsupportedText)
					{
						fail("APACE cannot be closed now: " + ApaceRefusalInWords(off.detail));
						return;
					}
				}
				// 3. What is unsaved. Nothing: close without a question. Something: the person chooses.
				const ApaceReply dirty = client.Read("app.dirty");
				std::vector<std::string> modules;
				if (KindOfApaceReply(dirty) == ApaceReplyKind::Ok && ParseApaceDirty(dirty.text, modules))
				{
					if (!modules.empty())
					{
						std::string names;
						for (const std::string& module : modules)
							names += (names.empty() ? "" : ", ") + module;
						ActionRecordAt(ActionKind::Apace, what, "unsaved changes", started, names);
						PublishClose(ApaceCloseState::Phase::Dirty, modules);
						return;   // AnswerClose comes back here with "save" or "discard"
					}
					mode = "discard";
				}
				else if (KindOfApaceReply(dirty) == ApaceReplyKind::Refused)
				{
					fail("APACE cannot be closed now: " + ApaceRefusalInWords(ApaceReplyReason(dirty)));
					return;
				}
				else
				{
					// An APACE that cannot be asked what is unsaved has no close message either. Its own close can show
					// the Unsaved Changes dialog, so the link does not trigger it.
					gone = waitForThePerson("This APACE cannot be closed from RedSquirrel (it needs a newer APACE remote control): close it in APACE");
					if (!gone)
						return;
				}
			}
		}
		if (!gone)
		{
			PublishClose(ApaceCloseState::Phase::Closing);
			const ApaceCommandRecord sent = client.Send("app.close " + mode);
			if (sent.outcome == ApaceCommandOutcome::Refused && sent.detail == "simulation-off")
			{
				// An older APACE still refuses a close with simulation off: the person closes it there; no error.
				gone = waitForThePerson("APACE is asking about unsaved changes: answer it in APACE");
				if (!gone)
					return;
			}
			else if (sent.outcome == ApaceCommandOutcome::Refused)
			{
				// APACE's own reason, in words: nobody logged in, a process running, a save that failed.
				fail("APACE did not close: " + ApaceRefusalInWords(sent.detail));
				return;
			}
			else
			{
				client.Close();
				if (!WaitUntilGone(std::chrono::seconds(20), context))
				{
					fail("APACE did not end within 20 s after it was asked to close");
					return;
				}
			}
		}
		session = Session();   // the session is over
		ActionRecordAt(ActionKind::Apace, what, "closed", started, mode == "save" ? "unsaved changes saved" : mode == "discard" ? "nothing saved" : "");
		std::string error;
		if (restart && !StartAndWait(error, context))
		{
			PublishClose(ApaceCloseState::Phase::Failed, {}, error);
			return;
		}
		PublishClose(ApaceCloseState::Phase::Closed);
	}

	void ApaceLinkService::RequestRefresh()
	{
		Enqueue({ Request::Kind::Refresh, {} });
	}

	void ApaceLinkService::RequestPoll()
	{
		{
			std::scoped_lock lock(mutex);
			for (const Request& waiting : queue)
				if (waiting.kind == Request::Kind::Poll)
					return;   // one glance is enough
		}
		Enqueue({ Request::Kind::Poll, {} });
	}

	void ApaceLinkService::SetCatalogFile(const std::filesystem::path& file)
	{
		std::scoped_lock lock(mutex);
		options.catalogFile = file;
		catalogLoaded = false;   // looked up again from the new place
	}

	std::shared_ptr<const ApaceProcessCatalog> ApaceLinkService::Catalog() const
	{
		std::scoped_lock lock(mutex);
		return catalog;
	}

	void ApaceLinkService::KeepCatalog(const ApaceLinkSnapshot& snapshot, bool refreshAsked)
	{
		std::filesystem::path file;
		std::string key;
		bool load = false;
		std::shared_ptr<const ApaceProcessCatalog> current;
		{
			std::scoped_lock lock(mutex);
			file = options.catalogFile;
			key = ApaceCatalogKey(options.workspace, options.port);
			load = !catalogLoaded || key != catalogKey;
			catalogLoaded = true;
			catalogKey = key;
			current = catalog;
		}
		std::shared_ptr<const ApaceProcessCatalog> next;
		const bool answers = snapshot.reachable && !snapshot.stalled;
		if (answers && (!wasReachable || refreshAsked || load))
		{
			// Connected just now, or asked to refresh: the names as APACE lists them, kept for the next time.
			auto fetched = std::make_shared<ApaceProcessCatalog>();
			for (const ApaceProcessRow& row : snapshot.processes)
				fetched->names.push_back(row.name);
			fetched->fetchedAt = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
			fetched->simulator = (snapshot.app.user == "simulator");
			WriteApaceCatalog(file, key, *fetched);
			next = fetched;
		}
		else if (!answers && load)
		{
			next = std::make_shared<const ApaceProcessCatalog>(ReadApaceCatalog(file, key));   // the list of the last connect, if any
		}
		else if (!answers && !current->fromCache && current->Known())
		{
			auto kept = std::make_shared<ApaceProcessCatalog>(*current);   // the connection is gone: the same names, marked as kept
			kept->fromCache = true;
			next = kept;
		}
		wasReachable = answers;
		if (next)
		{
			std::scoped_lock lock(mutex);
			catalog = next;
		}
	}

	std::shared_ptr<const ApaceRunReport> ApaceLinkService::RunReport() const
	{
		std::scoped_lock lock(mutex);
		return report;
	}

	std::string ApaceLinkService::LastStartProblem() const
	{
		std::scoped_lock lock(mutex);
		return startProblem;
	}

	void ApaceLinkService::ClearStartProblem()
	{
		std::scoped_lock lock(mutex);
		startProblem.clear();
	}

	bool ApaceLinkService::WaitUntilIdle(std::chrono::milliseconds timeout) const
	{
		const auto until = std::chrono::steady_clock::now() + timeout;
		while (working.load())
		{
			if (std::chrono::steady_clock::now() >= until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}

	void ApaceLinkService::Enqueue(Request request)
	{
		{
			std::scoped_lock lock(mutex);
			queue.push_back(std::move(request));
		}
		wake.notify_all();
		EnsureTask();
	}

	void ApaceLinkService::EnsureTask()
	{
		if (closing.load() || working.exchange(true))
			return;   // the one task is there already
		SubmitOptions submit;
		submit.lane = TaskLane::Interactive;
		submit.key = "apace.link";
		hub.Submit("APACE link", TaskKind::Flow, [this](TaskContext& context)
		{
			Work(context);
			working = false;
			bool left = false;
			{
				std::scoped_lock lock(mutex);
				left = !queue.empty();
			}
			if (left)
				EnsureTask();   // a request came in while the task was ending
		}, submit);
	}

	void ApaceLinkService::Publish(const ApaceRunReport& newReport)
	{
		{
			std::scoped_lock lock(mutex);
			report = std::make_shared<const ApaceRunReport>(newReport);
		}
		Changed();
	}

	void ApaceLinkService::Changed()
	{
		std::function<void()> listener;
		{
			std::scoped_lock lock(mutex);
			listener = onChanged;
		}
		if (listener)
			listener();
	}

	bool ApaceLinkService::StartAndWait(std::string& error, const TaskContext& context)
	{
		Options current;
		{
			std::scoped_lock lock(mutex);
			current = options;
		}
		error = ApaceRunner::Check(current.program);
		ApaceRunner::RunOptions runOptions;
		runOptions.workspace = current.workspace;
		runOptions.remoteControl = true;   // this service exists only in a build with the link
		runOptions.remoteControlPort = current.port;   // APACE listens where the link will ask
		if (error.empty() && !runner.Active())
			runner.Run(current.program, runOptions, error);
		const auto until = std::chrono::steady_clock::now() + current.readyTimeout;
		while (error.empty())
		{
			if (client.Ping())
				break;
			if (!runner.Active())
				error = "APACE ended before it answered. " + runner.State().message;
			else if (context.Cancelled() || closing.load())
				error = "Stopped waiting for APACE.";
			else if (std::chrono::steady_clock::now() >= until)
				error = "APACE started but remote control isn't listening; is this a build with remote control compiled in? (port "
					+ std::to_string(current.port) + ", waited " + std::to_string(current.readyTimeout.count() / 1000) + " s)";
			else
				std::this_thread::sleep_for(std::chrono::milliseconds(250));
		}
		std::scoped_lock lock(mutex);
		startProblem = error;
		return error.empty();
	}

	void ApaceLinkService::Work(TaskContext& context)
	{
		while (!context.Cancelled() && !closing.load())
		{
			Request request;
			bool hasRequest = false;
			bool looking = false;
			std::chrono::milliseconds pollEvery{ 300 };
			{
				std::scoped_lock lock(mutex);
				if (!queue.empty())
				{
					request = std::move(queue.front());
					queue.pop_front();
					hasRequest = true;
				}
				looking = (std::chrono::steady_clock::now() - lastShown) < options.lookTimeout;
				pollEvery = options.pollEvery;
			}
			if (!hasRequest && !looking)
				return;   // nobody looks and nothing is asked: the task ends; the next Show or request starts a new one

			{
				std::scoped_lock lock(mutex);
				client.ShowPage((std::chrono::steady_clock::now() - pageShown) < options.lookTimeout);
			}
			if (hasRequest && request.kind == Request::Kind::Close)
			{
				CloseApace(request.text, context);
			}
			else if (hasRequest && request.kind == Request::Kind::Command)
			{
				if (ApaceLinkVerbTable().ClassOf(request.text) != "read")
					NoteSession(*client.Poll(), false);   // before the link's first command
				client.Send(request.text);
			}
			else if (hasRequest && request.kind == Request::Kind::Run)
			{
				ApaceRunHooks hooks;
				hooks.launch = [this, &context](std::string& error) { return StartAndWait(error, context); };
				hooks.progress = [this](const ApaceRunReport& soFar)
				{
					// After the state was checked and before simulation is switched on: how APACE stood before the link's first command.
					if (soFar.steps.size() > 2 && soFar.steps[2].state == ApaceRunStep::State::Done)
						NoteSession(*client.Snapshot(), false);
					Publish(soFar);
				};
				Publish(RunApaceProcess(client, request.text, hooks));
			}
			else if (hasRequest && request.kind != Request::Kind::Refresh && request.kind != Request::Kind::Poll)
			{
				std::string error;
				StartAndWait(error, context);
			}
			const std::shared_ptr<const ApaceLinkSnapshot> polled = client.Poll();
			KeepCatalog(*polled, hasRequest && request.kind == Request::Kind::Refresh);
			NoteSession(*polled, hasRequest && request.kind == Request::Kind::Refresh);
			Changed();

			std::unique_lock lock(mutex);
			wake.wait_for(lock, pollEvery, [this] { return !queue.empty() || closing.load(); });
		}
	}
}
