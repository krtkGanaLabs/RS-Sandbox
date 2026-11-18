#pragma once

// Executors: what takes an AgentPacket and runs the job. Local (the existing agent loop, offline), Stub (a scripted Local for
// tests and click scripts), API (off by default, no network in this build) and MCP (a stdio stub that waits for a client).
// Every executor answers with the same events and the same result format (see AgentResult). A job ends with exactly one
// terminal event (Done, Failed or Stopped). Nothing here pushes, writes to Azure DevOps or opens a network connection.

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

#include "RedSquirrelAgentLoop.h"
#include "RedSquirrelAgentPacket.h"

namespace redsquirrel
{
	class TaskHub;

	struct JobEvent
	{
		enum class Kind { Step, Finding, Commit, Journal, Done, Failed, Stopped };
		Kind kind = Kind::Step;
		int step = 0;
		std::string text;
		nlohmann::json data;
	};
	const char* JobEventKindName(JobEvent::Kind kind);
	bool IsTerminal(JobEvent::Kind kind);

	enum class JobStatus { Running, Done, Failed, Stopped };
	const char* JobStatusName(JobStatus status);   // "Running", "Done", "Failed", "Stopped"

	// What a running job is: the events so far, folded into findings, commits and a journal. Thread safe; shared by the
	// executor's worker and the UI.
	class JobCore
	{
	public:
		JobCore(std::string id, std::string executor, std::string packetContentId, AgentJobKind kind, std::function<void(const JobEvent&)> onEvent);

		// Records the event and tells the listener. After a terminal event every further event is dropped.
		void Emit(const JobEvent& event);
		bool Stopping() const { return stopRequested.load(); }
		const std::atomic<bool>* StopFlag() const { return &stopRequested; }
		void RequestStop();
		// For a job with no worker of its own (MCP): what Stop does besides setting the flag.
		void SetStopHook(std::function<void()> hook) { stopHook = std::move(hook); }
		void RequestContinue();
		// Blocks until Continue or Stop is asked; true for Continue.
		bool WaitForPerson();

		std::string Id() const { return id; }
		std::string Executor() const { return executor; }
		std::string PacketContentId() const { return packetContentId; }
		JobStatus Status() const;
		std::string Error() const;
		AgentResult Result() const;   // the intake format of what the job has so far
		std::vector<AgentResultFinding> Findings() const;
		std::vector<AgentResultCommit> Commits() const;
		std::vector<AgentResultStep> Journal() const;
		std::vector<std::string> Steps() const;   // the step texts, in order
		bool WaitUntilOver(int milliseconds) const;

	private:
		std::string id;
		std::string executor;
		std::string packetContentId;
		AgentJobKind kind;
		std::function<void(const JobEvent&)> listener;
		mutable std::mutex lock;
		mutable std::condition_variable changed;
		JobStatus status = JobStatus::Running;
		std::string error;
		std::vector<AgentResultFinding> findings;
		std::vector<AgentResultCommit> commits;
		std::vector<AgentResultStep> journal;
		std::vector<std::string> steps;
		std::atomic<bool> stopRequested{ false };
		bool continueAsked = false;
		std::function<void()> stopHook;
	};

	class JobHandle
	{
	public:
		JobHandle() = default;
		explicit JobHandle(std::shared_ptr<JobCore> core) : core(std::move(core)) {}
		bool Valid() const { return core != nullptr; }
		void Stop() const { if (core) core->RequestStop(); }
		void Continue() const { if (core) core->RequestContinue(); }
		JobStatus Status() const { return (core ? core->Status() : JobStatus::Failed); }
		std::string Id() const { return (core ? core->Id() : std::string()); }
		std::string Executor() const { return (core ? core->Executor() : std::string()); }
		std::string PacketContentId() const { return (core ? core->PacketContentId() : std::string()); }
		std::string Error() const { return (core ? core->Error() : std::string()); }
		std::vector<AgentResultFinding> Findings() const { return (core ? core->Findings() : std::vector<AgentResultFinding>()); }
		std::vector<AgentResultCommit> Commits() const { return (core ? core->Commits() : std::vector<AgentResultCommit>()); }
		std::vector<AgentResultStep> Journal() const { return (core ? core->Journal() : std::vector<AgentResultStep>()); }
		std::vector<std::string> Steps() const { return (core ? core->Steps() : std::vector<std::string>()); }
		AgentResult Result() const { return (core ? core->Result() : AgentResult()); }
		// True when the job ended within the time; for tests and scripts.
		bool WaitUntilOver(int milliseconds) const { return (core ? core->WaitUntilOver(milliseconds) : true); }
		std::shared_ptr<JobCore> Core() const { return core; }

	private:
		std::shared_ptr<JobCore> core;
	};

	enum class ExecutorStateKind { Ready, Off, Waiting };
	struct ExecutorState
	{
		ExecutorStateKind kind = ExecutorStateKind::Ready;
		std::string reason;   // Off and Waiting: why
	};
	const char* ExecutorStateName(ExecutorStateKind kind);   // "ready", "off", "waiting"

	// Where a job's work runs: inline (the default, for tests) or on the Background lane of the task hub (MakeTaskHubRunner).
	// The work gets a flag that is set when the task is cancelled.
	using AgentWorkRunner = std::function<void(const std::string& title, std::function<void(const std::atomic<bool>& cancelled)> work)>;
	AgentWorkRunner InlineRunner();
	AgentWorkRunner MakeTaskHubRunner(TaskHub& hub);

	class Executor
	{
	public:
		virtual ~Executor() = default;
		virtual std::string Name() const = 0;   // "local", "api", "mcp"
		virtual ExecutorState State() const = 0;
		virtual JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) = 0;
		void SetRunner(AgentWorkRunner value) { runner = std::move(value); }
		bool UsesNetwork() const { return false; }   // none of these opens a connection

	protected:
		AgentWorkRunner Runner() const { return (runner ? runner : InlineRunner()); }
		// A job that failed before it started: one Failed event, already over.
		static JobHandle Refuse(const AgentPacket& packet, const std::string& executor, const std::string& reason, const std::string& code,
			const std::function<void(const JobEvent&)>& onEvent);
		// Why a packet cannot run at all (version, auto mode); empty when it can.
		static std::string PacketProblem(const AgentPacket& packet);
		static std::string NewJobId(const AgentPacket& packet);

	private:
		AgentWorkRunner runner;
	};

	// Runs the existing AgentLoop with a model of the Local slot. The default model is the offline stub model; a host passes a
	// factory for the local model. Review: the packet's findings, then the loop's journal. Task: needs the agent worktree (not built).
	class LocalExecutor : public Executor
	{
	public:
		using ModelFactory = std::function<std::unique_ptr<AgentLoopModel>()>;
		explicit LocalExecutor(ModelFactory factory = nullptr) : factory(std::move(factory)) {}
		std::string Name() const override { return "local"; }
		ExecutorState State() const override { return { ExecutorStateKind::Ready, "" }; }
		JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) override;

	private:
		ModelFactory factory;
	};

	// Deterministic, for the click script and tests: no model, no files. 3 journal steps, 2 findings (Stub finding 1 at
	// src/Axis.cpp:12 and Stub finding 2 at src/Axis.cpp:40), status Done, no commits.
	class StubExecutor : public Executor
	{
	public:
		std::string Name() const override { return "local"; }
		ExecutorState State() const override { return { ExecutorStateKind::Ready, "" }; }
		JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) override;
	};

	// Off by default (setting agent_api). This build has no provider: even when on, a job fails at once and says so.
	class ApiExecutor : public Executor
	{
	public:
		static constexpr const char* kOffReason = "API models are off in Settings";
		explicit ApiExecutor(bool enabled = false) : enabled(enabled) {}
		void SetEnabled(bool value) { enabled = value; }
		std::string Name() const override { return "api"; }
		ExecutorState State() const override;
		JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) override;

	private:
		bool enabled;
	};

	// RedSquirrel as the MCP server over stdio: nothing listens on any port, an MCP host starts the program by its file path. This
	// stub opens no socket: it holds the packet for a client in this
	// process (PacketGet), takes the client's result (ResultSubmit) and says "Waiting for a client" until then. A bind that is
	// not loopback (127.x.x.x, ::1, localhost) is refused, as a guard against a future network setting.
	class McpStdioExecutor : public Executor
	{
	public:
		static constexpr const char* kWaiting = "Waiting for a client";
		explicit McpStdioExecutor(std::string bindAddress = "127.0.0.1") : bind(std::move(bindAddress)) {}
		static bool IsLoopback(const std::string& address);   // 127.x.x.x, ::1 or localhost
		std::string Bind() const { return bind; }
		std::string BindLabel() const { return (IsLoopback(bind) ? bind + " (loopback)" : bind + " (refused: not loopback)"); }
		std::string Name() const override { return "mcp"; }
		ExecutorState State() const override;
		JobHandle Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent) override;
		// The tools a client calls: packet_get gives the packet JSON of the running job (empty text: none); result_submit takes
		// the intake format. A refused result leaves the job waiting and says why.
		std::string PacketGet(std::string& error) const;
		bool ResultSubmit(const std::string& resultJson, std::string& error);

	private:
		std::string bind;
		AgentPacket held;
		bool hasPacket = false;
		JobHandle job;
	};

	// The MCP server commands (rs mcp, rs mcp-agent, rs host) exist only in a build with REDSQUIRREL_WITH_MCP_SERVER. The define only feeds
	// McpServerInThisBuild(); everything else takes the flag as a parameter so a test can try both values.
	constexpr const char* kMcpNotInBuild = "MCP server is not in this build";
	bool McpServerInThisBuild();
	bool IsMcpCommand(const std::string& command);   // "mcp", "mcp-agent" or "host"
	// Empty when the MCP part may be used; otherwise kMcpNotInBuild. For the command line (non-zero exit) and Settings > Agents (greyed).
	std::string McpBuildRefusal(bool mcpServerInBuild);

	// The result a job has as a JobEvent stream: findings, commits, journal, then the terminal event. Used by the MCP intake.
	void EmitResult(JobCore& core, const AgentResult& result);
}
