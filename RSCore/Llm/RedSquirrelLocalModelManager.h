#pragma once

// The local model as the app uses it: one model at a time, started and watched in the background, asked over 127.0.0.1 only.
//
//   Start: Stopped/Failed -> Starting (a Background-lane job loads the model) -> Ready (the health check answers).
//   While Ready a watcher looks at the process every quarter second and asks GET /health every two seconds. A process that is gone is
//   restarted once ("The model stopped and was restarted."); a second crash within five minutes stays Failed ("The model stopped
//   again. Start it by hand."). Stop is at once; the process is ended by a job.
//   Every request goes through a transport that refuses an address that is not this PC, so nothing leaves the machine.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "RedSquirrelChat.h"
#include "RedSquirrelHttp.h"
#include "RedSquirrelLocalModel.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	// True for http(s)://127.0.0.1[:port][/path] and http(s)://localhost[:port][/path]; nothing else (no user info, no look-alike names).
	bool IsLoopbackUrl(std::string_view url);
	// "Refused: <address> is not on this PC; the local model only talks to 127.0.0.1", or empty when the address is fine.
	std::string LoopbackProblem(std::string_view url);

	// Wraps a transport and refuses every request whose address is not loopback, before it reaches the inner transport.
	class LoopbackOnlyTransport : public HttpTransport
	{
	public:
		explicit LoopbackOnlyTransport(std::shared_ptr<HttpTransport> inner) : inner(std::move(inner)) {}
		HttpResponse Post(const HttpRequest& request, const ChunkHandler& onChunk, const std::atomic<bool>* cancel) override;

	private:
		std::shared_ptr<HttpTransport> inner;
	};

	// What runs the model server. The app's is llama-server as a process; the walk and the tests use an in-process stand-in.
	class LocalModelBackend
	{
	public:
		virtual ~LocalModelBackend() = default;
		// Blocks until the server listens (or fails, or `cancel` is set).
		virtual bool Start(const LocalModelSettings& settings, std::string& error, const std::atomic<bool>& cancel) = 0;
		virtual void Stop() = 0;
		virtual bool Alive() const = 0;
		virtual void Crash() = 0;   // ends it as a crash would
	};
	std::unique_ptr<LocalModelBackend> MakeProcessBackend();   // llama-server through LocalModelServer

	// The reason in plain words: "Port 8080 is busy (another program listens there)", "The model did not load: <last line>".
	std::string PlainStartError(const std::string& error, int port);

	struct LocalModelOptions
	{
		double healthSeconds = 2.0;    // between two GET /health
		double watchSeconds = 0.25;    // between two looks at the process
		double loadSeconds = 180.0;    // how long the model may take to answer /health after the server listens
		double restartWindowSeconds = 300.0;   // a second crash inside this stays Failed
		int healthFailures = 3;        // GET /health that fail in a row (process alive) before the model counts as Failed
	};

	struct LocalAnswer
	{
		std::string text;
		int tokens = 0;
		double seconds = 0.0;
		bool stopped = false;   // cut by Stop; text is the part so far
		std::string error;
		double TokensPerSecond() const { return seconds > 0.0 ? tokens / seconds : 0.0; }
	};

	class LocalModelManager
	{
	public:
		enum class Status { Stopped, Starting, Ready, Failed };
		using BackendFactory = std::function<std::unique_ptr<LocalModelBackend>()>;

		LocalModelManager(TaskHub& hub, BackendFactory backend, std::shared_ptr<HttpTransport> transport, LocalModelOptions options = {});
		~LocalModelManager();
		LocalModelManager(const LocalModelManager&) = delete;
		LocalModelManager& operator=(const LocalModelManager&) = delete;

		// The app's manager: llama-server, the system transport and the app's task hub.
		static LocalModelManager& Shared();

		// Swaps what runs the server (the walk's stand-in). Stops the running model first.
		void UseBackend(BackendFactory backend, std::shared_ptr<HttpTransport> transport);

		// Starts the model; a second Start while one is Starting is ignored, a Start while another model is Ready stops that one first.
		// Returns at once: the job runs on the Background lane.
		void Start(const LocalModelSettings& settings);
		// Status is Stopped when this returns; the process is ended by a job.
		void Stop();
		// Test hook for the walk: the server ends as a crash would.
		void Crash();

		Status State() const { return status.load(); }
		static const char* StatusName(Status status);   // "Stopped", "Starting", "Ready", "Failed"
		int Restarts() const { return restarts.load(); }
		std::string Message() const;       // the line under Status: loading, the restart note or the reason
		std::string ModelName() const;     // the model file's name while Starting or Ready
		std::string Address() const;       // http://127.0.0.1:<port>/v1

		// One question over loopback, streamed: onText gets the pieces. cancel (Stop) ends it with the part so far.
		ModelTurn Complete(const ChatRequest& request, const TextHandler& onText, const std::atomic<bool>* cancel) const;
		LocalAnswer Ask(const std::string& question, const TextHandler& onText, const std::atomic<bool>* cancel, const std::string& system = {}) const;

		// model_status, model_restarts, model_network (always "no"), model_message.
		Json StateJson() const;
		// Waits until the status is `wanted` (tests); false on timeout.
		bool WaitFor(Status wanted, double seconds) const;

	private:
		void StartJob(std::uint64_t generation, LocalModelSettings settings, bool restart, TaskContext& task);
		void Fail(std::uint64_t generation, const std::string& reason);
		void WatchLoop(std::stop_token stop);
		void HandleCrash(std::uint64_t generation);
		void Submit(const std::string& title, std::function<void(TaskContext&)> job);
		std::shared_ptr<LocalModelBackend> Backend() const;
		bool GenerationIs(std::uint64_t generation) const { return generationNow.load() == generation; }
		bool HealthOk() const;
		static double Now();

		TaskHub& hub;
		LocalModelOptions options;
		mutable std::mutex mutex;   // guards the members below
		std::shared_ptr<LocalModelBackend> backend;
		std::shared_ptr<HttpTransport> transport;   // already loopback only
		BackendFactory makeBackend;
		LocalModelSettings current;
		std::string message;
		std::string notice;     // "The model stopped and was restarted."
		std::deque<double> restartTimes;
		std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
		std::atomic<Status> status{ Status::Stopped };
		std::atomic<int> restarts{ 0 };
		std::atomic<std::uint64_t> generationNow{ 0 };
		std::mutex jobMutex;       // one start or teardown at a time, so an old one never ends a newer server
		std::mutex flightMutex;
		std::condition_variable flightDone;
		int jobsInFlight = 0;      // submitted and not over; the destructor waits for them
		std::atomic<int> healthMisses{ 0 };        // the watcher's; reset when a start finishes
		std::atomic<double> lastHealthAt{ 0.0 };
		std::jthread watcher;      // last: stops before the rest goes away
	};

	// Where an answer comes from: the local model when the slot says so and it is Ready, else the rule-based path with its reason.
	struct AnswerChoice
	{
		bool local = false;
		std::string note;   // "Answered by rules (the local model is off)" when not local
	};
	// slot: "local" or "rules" ("" and anything else count as rules for this decision: the caller only asks when a slot is set).
	AnswerChoice ChooseAnswerSource(const std::string& slot, LocalModelManager::Status status, const std::string& reason = {});
}
