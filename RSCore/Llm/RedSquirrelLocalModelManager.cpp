#include "RedSquirrelLocalModelManager.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <string>

#include "RedSquirrelLog.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProvider.h"

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
			return text;
		}

		bool StartsWith(const std::string& text, const char* prefix)
		{
			return text.rfind(prefix, 0) == 0;
		}

		// llama-server through LocalModelServer. A Stop (the cancel flag) during the load ends the wait within a second.
		class ProcessBackend : public LocalModelBackend
		{
		public:
			bool Start(const LocalModelSettings& settings, std::string& error, const std::atomic<bool>& cancel) override
			{
				std::atomic<bool> over{ false };
				std::jthread guard([&]
				{
					while (!over.load())
					{
						if (cancel.load())
						{
							server.Stop();
							return;
						}
						std::this_thread::sleep_for(std::chrono::milliseconds(50));
					}
				});
				const bool started = server.Start(settings, error);
				over = true;
				return started;
			}
			void Stop() override { server.Stop(); }
			bool Alive() const override { return server.State() == LocalModelServer::Status::Running && server.Alive(); }
			void Crash() override { server.Crash(); }

		private:
			LocalModelServer server;
		};
	}

	bool IsLoopbackUrl(std::string_view url)
	{
		std::size_t start = 0;
		if (url.substr(0, 7) == "http://")
			start = 7;
		else if (url.substr(0, 8) == "https://")
			start = 8;
		else
			return false;
		const std::size_t end = url.find_first_of("/?#", start);
		const std::string_view authority = url.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start);
		if (authority.empty() || authority.find('@') != std::string_view::npos || authority.front() == '[')
			return false;
		const std::size_t colon = authority.find(':');
		std::string host(authority.substr(0, colon));
		std::transform(host.begin(), host.end(), host.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		if (host != "127.0.0.1" && host != "localhost")
			return false;
		if (colon != std::string_view::npos)
		{
			const std::string_view port = authority.substr(colon + 1);
			if (port.empty() || !std::all_of(port.begin(), port.end(), [](unsigned char digit) { return std::isdigit(digit) != 0; }))
				return false;
		}
		return true;
	}

	std::string LoopbackProblem(std::string_view url)
	{
		if (IsLoopbackUrl(url))
			return {};
		return "Refused: " + std::string(url.substr(0, 80)) + " is not on this PC; the local model only talks to 127.0.0.1";
	}

	HttpResponse LoopbackOnlyTransport::Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel)
	{
		if (const std::string problem = LoopbackProblem(request.url); !problem.empty())
			return { 0, {}, problem };
		if (!inner)
			return { 0, {}, "No transport for the local model" };
		return inner->Post(request, onChunk, cancel);
	}

	std::unique_ptr<LocalModelBackend> MakeProcessBackend()
	{
		return std::make_unique<ProcessBackend>();
	}

	std::string PlainStartError(const std::string& error, int port)
	{
		const std::string lower = Lower(error);
		if (lower.find("address already in use") != std::string::npos || lower.find("couldn't bind") != std::string::npos
			|| lower.find("could not bind") != std::string::npos || lower.find("failed to bind") != std::string::npos)
			return "Port " + std::to_string(port) + " is busy (another program listens there)";
		if (StartsWith(error, "No llama-server at "))
			return "llama-server not found at " + error.substr(19);
		if (StartsWith(error, "llama-server stopped: "))
			return "The model did not load: " + error.substr(22);
		if (StartsWith(error, "llama-server did not start"))
			return "The model did not load: " + error;
		return error;
	}

	double LocalModelManager::Now()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	const char* LocalModelManager::StatusName(Status status)
	{
		switch (status)
		{
		case Status::Starting: return "Starting";
		case Status::Ready: return "Ready";
		case Status::Failed: return "Failed";
		default: return "Stopped";
		}
	}

	LocalModelManager::LocalModelManager(TaskHub& hub, BackendFactory factory, std::shared_ptr<HttpTransport> inner, LocalModelOptions options)
		: hub(hub), options(options), makeBackend(std::move(factory))
	{
		backend = makeBackend ? std::shared_ptr<LocalModelBackend>(makeBackend()) : std::shared_ptr<LocalModelBackend>();
		transport = std::make_shared<LoopbackOnlyTransport>(std::move(inner));
		watcher = std::jthread([this](std::stop_token stop) { WatchLoop(stop); });
	}

	LocalModelManager::~LocalModelManager()
	{
		watcher.request_stop();
		if (watcher.joinable())
			watcher.join();
		{
			const std::scoped_lock lock(mutex);
			++generationNow;
			cancel->store(true);
		}
		{
			std::unique_lock<std::mutex> lock(flightMutex);
			flightDone.wait(lock, [this] { return jobsInFlight == 0; });
		}
		if (const std::shared_ptr<LocalModelBackend> running = Backend())
			running->Stop();
	}

	LocalModelManager& LocalModelManager::Shared()
	{
		static LocalModelManager manager(TaskHub::Instance(), [] { return MakeProcessBackend(); }, std::shared_ptr<HttpTransport>(MakeSystemTransport()));
		return manager;
	}

	std::shared_ptr<LocalModelBackend> LocalModelManager::Backend() const
	{
		const std::scoped_lock lock(mutex);
		return backend;
	}

	void LocalModelManager::Submit(const std::string& title, std::function<void(TaskContext&)> job)
	{
		{
			const std::scoped_lock lock(flightMutex);
			++jobsInFlight;
		}
		SubmitOptions submit;
		submit.lane = TaskLane::Background;
		hub.Submit(title, TaskKind::Model, [this, job = std::move(job)](TaskContext& task)
		{
			struct Done
			{
				LocalModelManager& self;
				~Done()
				{
					const std::scoped_lock lock(self.flightMutex);
					--self.jobsInFlight;
					self.flightDone.notify_all();
				}
			} done{ *this };
			job(task);
		}, submit);
	}

	void LocalModelManager::UseBackend(BackendFactory factory, std::shared_ptr<HttpTransport> inner)
	{
		Stop();
		std::shared_ptr<LocalModelBackend> old;
		{
			const std::scoped_lock lock(jobMutex);   // after a teardown or start in progress
			const std::scoped_lock state(mutex);
			old = std::move(backend);
			makeBackend = std::move(factory);
			backend = makeBackend ? std::shared_ptr<LocalModelBackend>(makeBackend()) : std::shared_ptr<LocalModelBackend>();
			transport = std::make_shared<LoopbackOnlyTransport>(std::move(inner));
		}
		if (old)
			old->Stop();
	}

	void LocalModelManager::Start(const LocalModelSettings& settings)
	{
		std::uint64_t generation = 0;
		{
			const std::scoped_lock lock(mutex);
			if (status.load() == Status::Starting)
				return;   // a second Start while loading is ignored
			cancel->store(true);
			cancel = std::make_shared<std::atomic<bool>>(false);
			generation = ++generationNow;
			current = settings;
			restarts = 0;
			restartTimes.clear();
			notice.clear();
			message.clear();
			status = Status::Starting;
		}
		Submit("Start the local model", [this, generation, settings](TaskContext& task) { StartJob(generation, settings, false, task); });
	}

	void LocalModelManager::Stop()
	{
		std::uint64_t generation = 0;
		{
			const std::scoped_lock lock(mutex);
			cancel->store(true);
			cancel = std::make_shared<std::atomic<bool>>(false);
			generation = ++generationNow;
			notice.clear();
			message.clear();
			status = Status::Stopped;
		}
		Submit("Stop the local model", [this, generation](TaskContext&)
		{
			const std::scoped_lock lock(jobMutex);
			if (GenerationIs(generation))   // a newer Start ends the old process itself
				if (const std::shared_ptr<LocalModelBackend> running = Backend())
					running->Stop();
		});
	}

	void LocalModelManager::Crash()
	{
		if (const std::shared_ptr<LocalModelBackend> running = Backend())
			running->Crash();
	}

	void LocalModelManager::Fail(std::uint64_t generation, const std::string& reason)
	{
		{
			const std::scoped_lock lock(mutex);
			if (!GenerationIs(generation))
				return;
			message = reason;
			status = Status::Failed;
		}
		if (const std::shared_ptr<LocalModelBackend> running = Backend())
			running->Stop();
	}

	bool LocalModelManager::HealthOk() const
	{
		std::shared_ptr<HttpTransport> http;
		LocalModelSettings settings;
		{
			const std::scoped_lock lock(mutex);
			http = transport;
			settings = current;
		}
		HttpRequest request;
		request.method = "GET";
		request.url = "http://" + settings.host + ":" + std::to_string(settings.port) + "/health";
		request.timeoutSeconds = 2;
		const HttpResponse response = http->Post(request, nullptr, nullptr);
		return response.error.empty() && response.status == 200;
	}

	void LocalModelManager::StartJob(std::uint64_t generation, LocalModelSettings settings, bool restart, TaskContext& task)
	{
		(void)restart;
		const std::scoped_lock job(jobMutex);
		std::shared_ptr<std::atomic<bool>> token;
		{
			const std::scoped_lock lock(mutex);
			token = cancel;
		}
		const auto cancelled = [&] { return token->load() || !GenerationIs(generation) || task.Cancelled(); };
		const std::shared_ptr<LocalModelBackend> running = Backend();
		if (!running)
		{
			Fail(generation, "No model server is set up");
			return;
		}
		if (cancelled())
			return;
		running->Stop();   // one model at a time: whatever ran before ends first
		if (const std::string problem = LoopbackProblem("http://" + settings.host + ":" + std::to_string(settings.port)); !problem.empty())
		{
			Fail(generation, problem);
			return;
		}
		task.Message("Loading the model...");
		std::string error;
		const bool started = running->Start(settings, error, *token);
		if (cancelled())
		{
			running->Stop();
			if (task.Cancelled() && GenerationIs(generation))
				Stop();
			return;
		}
		if (!started)
		{
			Fail(generation, PlainStartError(error, settings.port));
			return;
		}
		// The server listens; it answers /health with 200 once the model is loaded.
		const double until = Now() + options.loadSeconds;
		while (!HealthOk())
		{
			if (cancelled())
			{
				running->Stop();
				if (task.Cancelled() && GenerationIs(generation))
					Stop();
				return;
			}
			if (!running->Alive())
			{
				Fail(generation, "The model did not load: the server ended");
				return;
			}
			if (Now() > until)
			{
				Fail(generation, "The model did not load: no answer from /health in " + std::to_string(static_cast<int>(options.loadSeconds)) + " s");
				return;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		const std::scoped_lock lock(mutex);
		if (!GenerationIs(generation))
			return;
		message.clear();
		healthMisses = 0;
		lastHealthAt = Now();
		status = Status::Ready;
		task.Message("Ready");
	}

	void LocalModelManager::HandleCrash(std::uint64_t generation)
	{
		LocalModelSettings settings;
		std::uint64_t restartGeneration = 0;
		{
			const std::scoped_lock lock(mutex);
			if (!GenerationIs(generation) || status.load() != Status::Ready)
				return;
			const double now = Now();
			while (!restartTimes.empty() && now - restartTimes.front() >= options.restartWindowSeconds)
				restartTimes.pop_front();
			if (!restartTimes.empty())
			{
				notice.clear();
				message = "The model stopped again. Start it by hand.";
				status = Status::Failed;
				return;
			}
			restartTimes.push_back(now);
			notice = "The model stopped and was restarted.";
			cancel->store(true);
			cancel = std::make_shared<std::atomic<bool>>(false);
			restartGeneration = ++generationNow;
			settings = current;
			status = Status::Starting;
			// After the status: whoever sees the new count must not still see Ready (a crash right then would be lost).
			++restarts;
		}
		Submit("Restart the local model", [this, restartGeneration, settings](TaskContext& task) { StartJob(restartGeneration, settings, true, task); });
	}

	void LocalModelManager::WatchLoop(std::stop_token stop)
	{
		while (!stop.stop_requested())
		{
			std::this_thread::sleep_for(std::chrono::duration<double>(options.watchSeconds));
			try
			{
				if (status.load() != Status::Ready)
					continue;
				const std::uint64_t generation = generationNow.load();
				const std::shared_ptr<LocalModelBackend> running = Backend();
				if (!running)
					continue;
				if (!running->Alive())
				{
					HandleCrash(generation);
					continue;
				}
				const double now = Now();
				if (now - lastHealthAt < options.healthSeconds)
					continue;
				lastHealthAt = now;
				if (HealthOk())
					healthMisses = 0;
				else if (++healthMisses >= options.healthFailures)
					Fail(generation, "The model does not answer /health any more");
			}
			catch (const std::exception& problem)
			{
				Log(LogLevel::Warning, std::string("Watching the local model failed once: ") + problem.what());   // a throw on this thread would end the process
			}
		}
	}

	std::string LocalModelManager::Message() const
	{
		const std::scoped_lock lock(mutex);
		switch (status.load())
		{
		case Status::Starting: return notice.empty() ? "Loading the model..." : notice + " Loading the model...";
		case Status::Failed: return message;
		case Status::Ready: return notice;
		default: return {};
		}
	}

	std::string LocalModelManager::ModelName() const
	{
		const std::scoped_lock lock(mutex);
		const Status now = status.load();
		return (now == Status::Starting || now == Status::Ready) ? ToUtf8(current.model.filename()) : std::string();
	}

	std::string LocalModelManager::Address() const
	{
		const std::scoped_lock lock(mutex);
		return "http://" + current.host + ":" + std::to_string(current.port) + "/v1";
	}

	ModelTurn LocalModelManager::Complete(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* stop) const
	{
		ModelTurn refused;
		if (status.load() != Status::Ready)
		{
			refused.error = "The local model is off";
			return refused;
		}
		ProviderSettings settings;
		settings.name = "Local model";
		settings.kind = ProviderKind::ChatCompletions;
		settings.baseUrl = Address();
		settings.model = "local";
		settings.apiKeyEnv.clear();
		settings.stream = true;
		settings.maxRetries = 0;
		settings.timeoutSeconds = 300;
		settings.tools = false;
		if (const std::string problem = LoopbackProblem(settings.baseUrl); !problem.empty())
		{
			refused.error = problem;
			return refused;
		}
		std::shared_ptr<HttpTransport> http;
		{
			const std::scoped_lock lock(mutex);
			http = transport;
		}
		return ChatProvider(settings, http).Complete(request, onText, stop);
	}

	LocalAnswer LocalModelManager::Ask(const std::string& question, const TextHandler& onText, const std::atomic<bool>* stop, const std::string& system) const
	{
		ChatRequest request;
		request.system = system.empty() ? "You answer questions about a code base briefly and exactly. Name only symbols and files you are sure of." : system;
		request.messages.push_back({ ChatRole::User, question, {}, {}, false });
		request.maxTokens = 512;
		LocalAnswer answer;
		int pieces = 0;
		const auto begin = std::chrono::steady_clock::now();
		const ModelTurn turn = Complete(request, [&](std::string_view piece)
		{
			answer.text.append(piece);
			++pieces;
			if (onText)
				onText(piece);
		}, stop);
		answer.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		answer.stopped = stop != nullptr && stop->load(std::memory_order_acquire);
		answer.tokens = (!answer.stopped && turn.usage.output > 0) ? turn.usage.output : pieces;
		if (!answer.stopped)
		{
			answer.error = turn.error;
			if (answer.error.empty() && answer.text.empty())
				answer.text = turn.text;
		}
		return answer;
	}

	Json LocalModelManager::StateJson() const
	{
		return { { "model_status", StatusName(status.load()) }, { "model_restarts", restarts.load() }, { "model_network", "no" }, { "model_message", Message() } };
	}

	bool LocalModelManager::WaitFor(Status wanted, double seconds) const
	{
		const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
		while (status.load() != wanted)
		{
			if (std::chrono::steady_clock::now() > until)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
		return true;
	}

	AnswerChoice ChooseAnswerSource(const std::string& slot, LocalModelManager::Status status, const std::string& reason)
	{
		if (slot == "local" && status == LocalModelManager::Status::Ready)
			return { true, {} };
		if (slot == "local" || status != LocalModelManager::Status::Ready)
			return { false, "Answered by rules (the local model is off" + (reason.empty() ? std::string() : ": " + reason) + ")" };
		return { false, "Answered by rules (the Rules slot is chosen)" };
	}
}
