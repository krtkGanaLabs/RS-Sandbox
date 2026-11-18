#include "RedSquirrelAgentExecutor.h"

#include <algorithm>
#include <chrono>

#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	using Json = nlohmann::json;

	const char* JobEventKindName(JobEvent::Kind kind)
	{
		switch (kind)
		{
		case JobEvent::Kind::Step: return "step";
		case JobEvent::Kind::Finding: return "finding";
		case JobEvent::Kind::Commit: return "commit";
		case JobEvent::Kind::Journal: return "journal";
		case JobEvent::Kind::Done: return "done";
		case JobEvent::Kind::Failed: return "failed";
		case JobEvent::Kind::Stopped: return "stopped";
		}
		return "step";
	}

	bool IsTerminal(JobEvent::Kind kind)
	{
		return (kind == JobEvent::Kind::Done || kind == JobEvent::Kind::Failed || kind == JobEvent::Kind::Stopped);
	}

	const char* JobStatusName(JobStatus status)
	{
		switch (status)
		{
		case JobStatus::Running: return "Running";
		case JobStatus::Done: return "Done";
		case JobStatus::Failed: return "Failed";
		case JobStatus::Stopped: return "Stopped";
		}
		return "Running";
	}

	const char* ExecutorStateName(ExecutorStateKind kind)
	{
		switch (kind)
		{
		case ExecutorStateKind::Ready: return "ready";
		case ExecutorStateKind::Off: return "off";
		case ExecutorStateKind::Waiting: return "waiting";
		}
		return "off";
	}

	// ---- JobCore ----------------------------------------------------------------------------------------------------------

	JobCore::JobCore(std::string id, std::string executor, std::string packetContentId, AgentJobKind kind, std::function<void(const JobEvent&)> onEvent)
		: id(std::move(id)), executor(std::move(executor)), packetContentId(std::move(packetContentId)), kind(kind), listener(std::move(onEvent))
	{
	}

	void JobCore::Emit(const JobEvent& event)
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			if (status != JobStatus::Running)
				return;   // exactly one terminal event ends a job
			switch (event.kind)
			{
			case JobEvent::Kind::Step:
				steps.push_back(event.text);
				break;
			case JobEvent::Kind::Finding:
				findings.push_back({ event.data.value("check", std::string()), event.data.value("path", std::string()), event.data.value("line", 0),
					event.data.value("severity", std::string()), event.data.value("text", event.text) });
				break;
			case JobEvent::Kind::Commit:
				commits.push_back({ event.data.value("sha", std::string()), event.data.value("subject", event.text) });
				break;
			case JobEvent::Kind::Journal:
				journal.push_back({ event.step, event.data.value("attempt", 1), event.data.value("state", std::string("done")), event.data.value("tokens", 0),
					event.data.value("note", event.text) });
				break;
			case JobEvent::Kind::Done:
				status = JobStatus::Done;
				break;
			case JobEvent::Kind::Failed:
				status = JobStatus::Failed;
				error = event.text;
				break;
			case JobEvent::Kind::Stopped:
				status = JobStatus::Stopped;
				break;
			}
		}
		changed.notify_all();
		if (listener)
			listener(event);
	}

	void JobCore::RequestStop()
	{
		stopRequested = true;
		{
			std::lock_guard<std::mutex> guard(lock);
		}
		changed.notify_all();
		if (stopHook)
			stopHook();
	}

	void JobCore::RequestContinue()
	{
		{
			std::lock_guard<std::mutex> guard(lock);
			continueAsked = true;
		}
		changed.notify_all();
	}

	bool JobCore::WaitForPerson()
	{
		std::unique_lock<std::mutex> guard(lock);
		changed.wait(guard, [this] { return (continueAsked || stopRequested.load()); });
		if (stopRequested.load())
			return false;
		continueAsked = false;
		return true;
	}

	JobStatus JobCore::Status() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return status;
	}

	std::string JobCore::Error() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return error;
	}

	std::vector<AgentResultFinding> JobCore::Findings() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return findings;
	}

	std::vector<AgentResultCommit> JobCore::Commits() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return commits;
	}

	std::vector<AgentResultStep> JobCore::Journal() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return journal;
	}

	std::vector<std::string> JobCore::Steps() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return steps;
	}

	AgentResult JobCore::Result() const
	{
		std::lock_guard<std::mutex> guard(lock);
		AgentResult result;
		result.job = id;
		result.packetContentId = packetContentId;
		result.status = (status == JobStatus::Done ? "done" : status == JobStatus::Stopped ? "stopped" : "failed");
		result.findings = findings;
		result.commits = commits;
		result.journal = journal;
		result.error = error;
		return result;
	}

	bool JobCore::WaitUntilOver(int milliseconds) const
	{
		std::unique_lock<std::mutex> guard(lock);
		return changed.wait_for(guard, std::chrono::milliseconds(milliseconds), [this] { return (status != JobStatus::Running); });
	}

	// ---- Runners ----------------------------------------------------------------------------------------------------------

	AgentWorkRunner InlineRunner()
	{
		return [](const std::string&, std::function<void(const std::atomic<bool>&)> work)
		{
			const std::atomic<bool> never(false);
			work(never);
		};
	}

	AgentWorkRunner MakeTaskHubRunner(TaskHub& hub)
	{
		return [&hub](const std::string& title, std::function<void(const std::atomic<bool>&)> work)
		{
			SubmitOptions options;
			options.lane = TaskLane::Background;
			hub.Submit(title, TaskKind::Model, [work](TaskContext& context)
				{
					const std::atomic<bool> never(false);
					const std::atomic<bool>* flag = context.CancelFlag();
					work(flag != nullptr ? *flag : never);
				}, options);
		};
	}

	// ---- Executor ---------------------------------------------------------------------------------------------------------

	std::string Executor::NewJobId(const AgentPacket& packet)
	{
		static std::atomic<int> serial{ 0 };
		return ("job-" + packet.contentId + "-" + std::to_string(++serial));
	}

	std::string Executor::PacketProblem(const AgentPacket& packet)
	{
		if (packet.version != kAgentPacketVersion)
			return "The packet is version " + std::to_string(packet.version) + "; this build runs version " + std::to_string(kAgentPacketVersion);
		if (packet.contentId.empty() || packet.contentId != AgentPacketContentId(packet))
			return "The packet's content id does not match its content";
		if (packet.jobMode == "auto")
			return "Auto mode is not built yet; use step by step";
		return std::string();
	}

	JobHandle Executor::Refuse(const AgentPacket& packet, const std::string& executor, const std::string& reason, const std::string& code,
		const std::function<void(const JobEvent&)>& onEvent)
	{
		auto core = std::make_shared<JobCore>(NewJobId(packet), executor, packet.contentId, packet.jobKind, onEvent);
		core->Emit({ JobEvent::Kind::Failed, 0, reason, { { "reason", code } } });
		return JobHandle(core);
	}

	namespace
	{
		JobEvent FindingEvent(const AgentPacketFinding& finding)
		{
			return { JobEvent::Kind::Finding, 0, finding.text, { { "check", finding.check }, { "path", finding.path }, { "line", finding.line },
				{ "severity", finding.severity }, { "text", finding.text } } };
		}

		JobEvent JournalEvent(const AgentJournalEntry& entry)
		{
			return { JobEvent::Kind::Journal, entry.step, entry.note, { { "attempt", entry.attempt }, { "state", AgentStepStateName(entry.state) },
				{ "tokens", entry.tokens }, { "note", entry.note } } };
		}
	}

	// ---- Local ------------------------------------------------------------------------------------------------------------

	JobHandle LocalExecutor::Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent)
	{
		const std::string problem = PacketProblem(packet);
		if (!problem.empty())
			return Refuse(packet, Name(), problem, "packet", onEvent);
		if (packet.jobKind == AgentJobKind::Task)
			return Refuse(packet, Name(), "A task job needs the agent worktree, which is not built yet; nothing was run", "task", onEvent);
		auto core = std::make_shared<JobCore>(NewJobId(packet), Name(), packet.contentId, packet.jobKind, std::move(onEvent));
		const ModelFactory makeModel = factory;
		Runner()("Agent job (local)", [core, packet, makeModel](const std::atomic<bool>& cancelled)
			{
				std::unique_ptr<AgentLoopModel> model = makeModel ? makeModel() : std::make_unique<StubAgentModel>();
				if (!model || model->UsesNetwork())
				{
					core->Emit({ JobEvent::Kind::Failed, 0, "The Local slot needs an offline model", { { "reason", "network" } } });
					return;
				}
				for (const AgentPacketFinding& finding : packet.findings)
					core->Emit(FindingEvent(finding));
				AgentLoopSettings settings;
				settings.maxSteps = packet.limits.maxSteps;
				settings.maxRetries = packet.limits.maxRetries;
				settings.budget = packet.limits.tokenBudget;
				const AgentLoop loop(settings, *model);
				AgentLoopState state;
				const std::string task = packet.taskTitle + (packet.taskText.empty() ? std::string() : "\n" + packet.taskText);
				std::size_t stepsEmitted = 0;
				std::size_t journalEmitted = 0;
				const auto flush = [&]
				{
					for (; stepsEmitted < state.steps.size(); ++stepsEmitted)
						core->Emit({ JobEvent::Kind::Step, static_cast<int>(stepsEmitted) + 1, state.steps[stepsEmitted], Json::object() });
					for (; journalEmitted < state.journal.size(); ++journalEmitted)
						core->Emit(JournalEvent(state.journal[journalEmitted]));
				};
				loop.Run(state, task, packet.contextMarkdown, core->StopFlag());
				flush();
				while (state.status == AgentLoopStatus::WaitingForPerson)
				{
					if (cancelled.load())
						core->RequestStop();
					if (!core->WaitForPerson())
					{
						loop.Stop(state);
						flush();
						break;
					}
					loop.Continue(state);
					loop.Run(state, task, packet.contextMarkdown, core->StopFlag());
					flush();
				}
				if (state.status == AgentLoopStatus::Done)
					core->Emit({ JobEvent::Kind::Done, 0, "Done", Json::object() });
				else
					core->Emit({ JobEvent::Kind::Stopped, 0, "Stopped", Json::object() });
			});
		return JobHandle(core);
	}

	// ---- Stub -------------------------------------------------------------------------------------------------------------

	JobHandle StubExecutor::Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent)
	{
		const std::string problem = PacketProblem(packet);
		if (!problem.empty())
			return Refuse(packet, Name(), problem, "packet", onEvent);
		auto core = std::make_shared<JobCore>(NewJobId(packet), Name(), packet.contentId, packet.jobKind, std::move(onEvent));
		Runner()("Agent job (stub)", [core](const std::atomic<bool>&)
			{
				core->Emit({ JobEvent::Kind::Finding, 0, "Stub finding 1", { { "check", "stub" }, { "path", "src/Axis.cpp" }, { "line", 12 },
					{ "severity", "warning" }, { "text", "Stub finding 1" } } });
				core->Emit({ JobEvent::Kind::Finding, 0, "Stub finding 2", { { "check", "stub" }, { "path", "src/Axis.cpp" }, { "line", 40 },
					{ "severity", "warning" }, { "text", "Stub finding 2" } } });
				for (int step = 1; step <= 3; ++step)
				{
					core->Emit({ JobEvent::Kind::Step, step, "Stub step " + std::to_string(step), Json::object() });
					core->Emit({ JobEvent::Kind::Journal, step, "check passed", { { "attempt", 1 }, { "state", "done" }, { "tokens", 150 }, { "note", "check passed" } } });
				}
				core->Emit({ JobEvent::Kind::Done, 0, "Done", Json::object() });
			});
		return JobHandle(core);
	}

	// ---- API --------------------------------------------------------------------------------------------------------------

	ExecutorState ApiExecutor::State() const
	{
		if (!enabled)
			return { ExecutorStateKind::Off, kOffReason };
		return { ExecutorStateKind::Off, "No API provider is connected in this build" };
	}

	JobHandle ApiExecutor::Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent)
	{
		const ExecutorState state = State();
		return Refuse(packet, Name(), state.reason, enabled ? "no_provider" : "off", onEvent);
	}

	// ---- MCP over stdio -----------------------------------------------------------------------------------------------------

	bool McpStdioExecutor::IsLoopback(const std::string& address)
	{
		if (address == "localhost" || address == "::1" || address == "[::1]")
			return true;
		// 127.a.b.c with every part a number from 0 to 255
		if (address.rfind("127.", 0) != 0)
			return false;
		int parts = 0;
		std::size_t at = 0;
		while (at <= address.size())
		{
			const std::size_t dot = address.find('.', at);
			const std::string part = address.substr(at, dot == std::string::npos ? std::string::npos : dot - at);
			if (part.empty() || part.size() > 3 || !std::all_of(part.begin(), part.end(), [](char letter) { return (letter >= '0' && letter <= '9'); }))
				return false;
			if (std::stoi(part) > 255)
				return false;
			++parts;
			if (dot == std::string::npos)
				break;
			at = dot + 1;
		}
		return (parts == 4);
	}

	ExecutorState McpStdioExecutor::State() const
	{
		if (!IsLoopback(bind))
			return { ExecutorStateKind::Off, "Refused: the MCP server is stdio only and opens no port; this address is not accepted (only 127.x.x.x, ::1 or localhost)" };
		return { ExecutorStateKind::Waiting, kWaiting };
	}

	JobHandle McpStdioExecutor::Submit(const AgentPacket& packet, std::function<void(const JobEvent&)> onEvent)
	{
		const ExecutorState state = State();
		if (state.kind == ExecutorStateKind::Off)
			return Refuse(packet, Name(), state.reason, "not_accepted", onEvent);
		const std::string problem = PacketProblem(packet);
		if (!problem.empty())
			return Refuse(packet, Name(), problem, "packet", onEvent);
		held = packet;
		hasPacket = true;
		const auto core = std::make_shared<JobCore>(NewJobId(packet), Name(), packet.contentId, packet.jobKind, std::move(onEvent));
		JobCore* raw = core.get();
		core->SetStopHook([raw] { raw->Emit({ JobEvent::Kind::Stopped, 0, "Stopped", Json::object() }); });
		job = JobHandle(core);
		return job;
	}

	std::string McpStdioExecutor::PacketGet(std::string& error) const
	{
		if (!hasPacket || !job.Valid() || job.Status() != JobStatus::Running)
		{
			error = "No job is waiting for a client";
			return std::string();
		}
		return AgentPacketToJson(held).dump();
	}

	bool McpStdioExecutor::ResultSubmit(const std::string& resultJson, std::string& error)
	{
		if (!hasPacket || !job.Valid() || job.Status() != JobStatus::Running)
		{
			error = "No job is waiting for a client";
			return false;
		}
		AgentResult result;
		if (!ParseAgentResult(resultJson, held.contentId, held.jobKind, result, error))
			return false;
		EmitResult(*job.Core(), result);
		return true;
	}

	bool McpServerInThisBuild()
	{
#ifdef REDSQUIRREL_WITH_MCP_SERVER
		return true;
#else
		return false;
#endif
	}

	bool IsMcpCommand(const std::string& command)
	{
		return (command == "mcp" || command == "mcp-agent" || command == "host");
	}

	std::string McpBuildRefusal(bool mcpServerInBuild)
	{
		return (mcpServerInBuild ? std::string() : std::string(kMcpNotInBuild));
	}

	void EmitResult(JobCore& core, const AgentResult& result)
	{
		for (const AgentResultFinding& finding : result.findings)
			core.Emit({ JobEvent::Kind::Finding, 0, finding.text, { { "check", finding.check }, { "path", finding.path }, { "line", finding.line },
				{ "severity", finding.severity }, { "text", finding.text } } });
		for (const AgentResultCommit& commit : result.commits)
			core.Emit({ JobEvent::Kind::Commit, 0, commit.subject, { { "sha", commit.sha }, { "subject", commit.subject } } });
		for (const AgentResultStep& step : result.journal)
			core.Emit({ JobEvent::Kind::Journal, step.step, step.note, { { "attempt", step.attempt }, { "state", step.state }, { "tokens", step.tokens }, { "note", step.note } } });
		if (result.status == "done")
			core.Emit({ JobEvent::Kind::Done, 0, "Done", Json::object() });
		else if (result.status == "stopped")
			core.Emit({ JobEvent::Kind::Stopped, 0, "Stopped", Json::object() });
		else
			core.Emit({ JobEvent::Kind::Failed, 0, result.error.empty() ? std::string("The agent reported a failure") : result.error, Json::object() });
	}
}
