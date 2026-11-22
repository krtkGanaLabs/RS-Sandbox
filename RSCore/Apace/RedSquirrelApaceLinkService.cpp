#include "RedSquirrelApaceLinkService.h"

#include <thread>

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
		Enqueue({ Request::Kind::Restart, {} });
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

			if (hasRequest && request.kind == Request::Kind::Command)
			{
				client.Send(request.text);
			}
			else if (hasRequest && request.kind == Request::Kind::Run)
			{
				ApaceRunHooks hooks;
				hooks.launch = [this, &context](std::string& error) { return StartAndWait(error, context); };
				hooks.progress = [this](const ApaceRunReport& soFar) { Publish(soFar); };
				Publish(RunApaceProcess(client, request.text, hooks));
			}
			else if (hasRequest && request.kind != Request::Kind::Refresh && request.kind != Request::Kind::Poll)
			{
				std::string error;
				if (request.kind == Request::Kind::Restart && client.Ping())
				{
					client.Send("quit");   // never saves: what is unsaved in APACE is lost, as the page says
					client.Close();
					for (int waited = 0; waited < 40 && runner.Active() && !context.Cancelled(); ++waited)
						std::this_thread::sleep_for(std::chrono::milliseconds(250));
					if (runner.Active())
					{
						runner.Stop();
						runner.WaitUntilDone(std::chrono::seconds(10));
					}
				}
				StartAndWait(error, context);
			}
			KeepCatalog(*client.Poll(), hasRequest && request.kind == Request::Kind::Refresh);
			Changed();

			std::unique_lock lock(mutex);
			wake.wait_for(lock, pollEvery, [this] { return !queue.empty() || closing.load(); });
		}
	}
}
