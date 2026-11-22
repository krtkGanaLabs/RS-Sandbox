#include "RedSquirrelAgentMcpServer.h"

#include "RedSquirrelAgentMcpApproval.h"

#include <algorithm>
#include <array>
#include <deque>
#include <fstream>
#include <istream>
#include <ostream>

#include "RedSquirrelCommand.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelPaths.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;

		constexpr std::array<const char*, 3> kProtocolVersions = { "2025-06-18", "2025-03-26", "2024-11-05" };
		constexpr std::size_t kMessageBytes = 1 << 20;

		// A JSON-RPC error that the dispatcher turns into an error reply.
		struct RpcError
		{
			int code = -32603;
			std::string message;
		};

		Json Reply(const Json& id, Json result)
		{
			return { { "jsonrpc", "2.0" }, { "id", id }, { "result", std::move(result) } };
		}

		Json Error(const Json& id, int code, const std::string& message)
		{
			return { { "jsonrpc", "2.0" }, { "id", id }, { "error", { { "code", code }, { "message", message } } } };
		}

		Json TextResult(const std::string& text, bool isError)
		{
			return { { "content", Json::array({ { { "type", "text" }, { "text", text } } }) }, { "isError", isError } };
		}

		std::string Str(const Json& object, const char* key)
		{
			return ((object.is_object() && object.contains(key) && object[key].is_string()) ? object[key].get<std::string>() : std::string());
		}

		std::string Slash(const std::filesystem::path& path)
		{
			std::string text = ToUtf8(path);
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		std::string Quoted(const std::string& text)
		{
			return (text.find(' ') == std::string::npos ? text : "\"" + text + "\"");
		}

		Json ToolProperty(const char* description)
		{
			return { { "type", "string" }, { "description", description } };
		}

		Json OwnTool(const std::string& name, const char* cls, const std::string& summary, const Json& properties, const Json& required)
		{
			const bool readOnly = (std::string(cls) == "read");
			return { { "name", name }, { "description", summary + " [" + cls + "]" },
				{ "inputSchema", { { "type", "object" }, { "properties", properties }, { "required", required } } },
				{ "annotations", { { "title", name }, { "readOnlyHint", readOnly }, { "destructiveHint", false }, { "idempotentHint", readOnly }, { "openWorldHint", false } } } };
		}

		std::string FirstLine(const std::string& text)
		{
			const std::size_t end = text.find('\n');
			std::string line = (end == std::string::npos ? text : text.substr(0, end));
			while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
				line.pop_back();
			return line;
		}
	}

	struct AgentMcpServer::JobState
	{
		std::mutex lock;
		AgentJobMeta meta;
		AgentJobRecord record;
		bool task = false;
		AgentPacket packet;
		std::shared_ptr<JobCore> core;
		std::shared_ptr<AgentToolSession> session;
		std::vector<AgentJobEntry> journal;
		std::vector<AgentJobFinding> findings;
		Json cards = Json::array();   // pending_approval.json
		int toolCalls = 0;
		std::string note;
		std::filesystem::path root;
		std::filesystem::path dataFolder;

		bool Save(std::string& error)
		{
			return AgentJobSaveMeta(dataFolder, meta, error);
		}
	};

	AgentMcpServer::AgentMcpServer(AgentMcpConfig configuration) : config(std::move(configuration)) {}

	AgentMcpServer::~AgentMcpServer() = default;

	std::vector<std::string> AgentMcpServer::JobIds() const
	{
		std::lock_guard<std::mutex> guard(lock);
		return order;
	}

	std::string AgentMcpServer::PacketText(const AgentPacket& packet) const
	{
		return AgentPacketToJson(packet).dump();
	}

	// ---- protocol ------------------------------------------------------------------------------------------------------------

	Json AgentMcpServer::Initialize(const Json& params)
	{
		const std::string asked = Str(params, "protocolVersion");
		const bool known = (std::find(kProtocolVersions.begin(), kProtocolVersions.end(), asked) != kProtocolVersions.end());
		const std::string how = "Call packet_get for the packet of the branch, job_start to begin a review or task job from it, then the job's tools "
			"(read tools freely; change tools only inside the job's worktree; approve tools only ask the person in RedSquirrel). Finish with result_submit. "
			"There is no push, no shell and no file access outside the job's worktree.";
		return { { "protocolVersion", known ? asked : std::string(kAgentMcpProtocolVersion) },
			{ "capabilities", { { "tools", { { "listChanged", false } } }, { "resources", { { "listChanged", false }, { "subscribe", false } } } } },
			{ "serverInfo", { { "name", "redsquirrel" }, { "version", "0.1" } } },
			{ "instructions", config.enabled ? how : std::string(kAgentMcpOffReason) } };
	}

	Json AgentMcpServer::ToolList() const
	{
		Json tools = Json::array();
		if (!config.enabled)
			return { { "tools", tools } };
		tools.push_back(OwnTool("packet_get", "read", "Get the Copy to agent packet (versioned, with its content id) for a branch or selection. Same arguments as the agent_context command.",
			{ { "job_kind", ToolProperty("review or task (default review)") }, { "kind", ToolProperty("symbol, selection, finding, tests_report, conflict or pr") },
				{ "depth", ToolProperty("small or large") }, { "key", ToolProperty("symbol:Name, file:path or the branch") }, { "path", ToolProperty("a file of the repository") },
				{ "notes", ToolProperty("the person's own notes") } }, Json::array()));
		tools.push_back(OwnTool("job_start", "change", "Start a review or task job from a packet. A task job gets its own agent branch and worktree; the job appears in RedSquirrel's Jobs place.",
			{ { "kind", ToolProperty("review or task (default: the packet's)") }, { "title", ToolProperty("a short name for the job") },
				{ "packet", { { "type", "object" }, { "description", "a packet from packet_get; default: the last one you got" } } } }, Json::array()));
		tools.push_back(OwnTool("job_status", "read", "Status of a job: state, branch, worktree, findings, commits, tool calls and cards waiting for the person.",
			{ { "job", ToolProperty("the job id") } }, Json::array()));
		tools.push_back(OwnTool("result_submit", "change", "Hand in the result: findings, a commit message for what the job's tools wrote in the worktree, a journal note, and end the job.",
			{ { "job", ToolProperty("the job id") }, { "findings", { { "type", "array" }, { "description", "objects with check, path, line, severity, text" } } },
				{ "commit_message", ToolProperty("subject line, then the why (task jobs)") }, { "note", ToolProperty("a journal note") },
				{ "final", { { "type", "boolean" }, { "description", "false keeps the job open (default true)" } } },
				{ "status", ToolProperty("done, failed or stopped (default done)") }, { "error", ToolProperty("why it failed") } }, Json::array()));
		for (Json& tool : AgentToolsMcpList(true))
		{
			Json& properties = tool["inputSchema"]["properties"];
			if (!properties.is_object())
				properties = Json::object();
			properties["job"] = ToolProperty("the job id (optional while exactly one job is active)");
			tools.push_back(std::move(tool));
		}
		return { { "tools", tools } };
	}

	Json AgentMcpServer::ResourceList() const
	{
		Json resources = Json::array();
		if (!config.enabled)
			return { { "resources", resources } };
		std::lock_guard<std::mutex> guard(lock);
		if (current)
			resources.push_back({ { "uri", "redsquirrel://packet/current" }, { "name", "Current packet" }, { "description", "The last packet packet_get gave" }, { "mimeType", "application/json" } });
		for (const std::string& id : order)
			resources.push_back({ { "uri", "redsquirrel://job/" + id + "/packet" }, { "name", "Packet of " + id }, { "description", "The packet the job was started from" },
				{ "mimeType", "application/json" } });
		return { { "resources", resources } };
	}

	Json AgentMcpServer::ResourceRead(const Json& params, bool& found)
	{
		found = false;
		const std::string uri = Str(params, "uri");
		std::string text;
		{
			std::lock_guard<std::mutex> guard(lock);
			if (uri == "redsquirrel://packet/current" && current)
				text = PacketText(*current);
			const std::string prefix = "redsquirrel://job/";
			const std::string suffix = "/packet";
			if (uri.rfind(prefix, 0) == 0 && uri.size() > prefix.size() + suffix.size() && uri.compare(uri.size() - suffix.size(), suffix.size(), suffix) == 0)
			{
				const std::string id = uri.substr(prefix.size(), uri.size() - prefix.size() - suffix.size());
				const auto job = jobs.find(id);
				if (job != jobs.end())
					text = PacketText(job->second->packet);
			}
		}
		if (text.empty())
			return Json::object();
		found = true;
		return { { "contents", Json::array({ { { "uri", uri }, { "mimeType", "application/json" }, { "text", text } } }) } };
	}

	std::optional<Json> AgentMcpServer::Handle(const Json& message)
	{
		if (!message.is_object() || !message.contains("method") || !message["method"].is_string())
			return Error(message.is_object() ? message.value("id", Json()) : Json(), -32600, "Not a JSON-RPC request");
		const std::string method = message["method"].get<std::string>();
		if (!message.contains("id"))
			return std::nullopt;   // a notification (notifications/initialized, notifications/cancelled)
		const Json& id = message["id"];
		const Json params = message.value("params", Json::object());
		try
		{
			if (method == "initialize")
				return Reply(id, Initialize(params));
			if (method == "ping")
				return Reply(id, Json::object());
			if (method == "tools/list")
				return Reply(id, ToolList());
			if (method == "tools/call")
				return Reply(id, CallTool(params));
			if (method == "resources/list")
				return Reply(id, ResourceList());
			if (method == "resources/read")
			{
				if (!config.enabled)
					return Error(id, -32001, kAgentMcpOffReason);
				bool found = false;
				Json read = ResourceRead(params, found);
				if (!found)
					return Error(id, -32002, "Resource not found: " + Str(params, "uri"));
				return Reply(id, std::move(read));
			}
		}
		catch (const RpcError& problem)
		{
			return Error(id, problem.code, problem.message);
		}
		catch (const Json::exception& problem)
		{
			return Error(id, -32602, std::string("Invalid parameters: ") + problem.what());
		}
		catch (const std::exception& problem)
		{
			return Error(id, -32603, std::string("Internal error: ") + problem.what());   // on the worker thread an escape would end the process
		}
		return Error(id, -32601, "Unknown method " + method);
	}

	void AgentMcpServer::Serve(std::istream& input, std::ostream& output)
	{
		std::mutex outputLock;
		std::mutex cancelLock;
		std::set<std::string> inFlight;   // ids of the tools/call requests queued or running
		std::set<std::string> cancelled;
		struct Queued
		{
			Json message;
			std::string key;
		};
		std::mutex queueLock;
		std::condition_variable queueChanged;
		std::deque<Queued> queue;
		bool inputEnded = false;
		const auto write = [&](const Json& reply)
		{
			std::lock_guard<std::mutex> guard(outputLock);
			output << reply.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n' << std::flush;
		};
		// The tools/call requests run one after the other, in the order they came (a client may send job_start right behind packet_get), on a
		// worker; the reader meanwhile stays free to see a cancel.
		std::thread worker([&]
			{
				for (;;)
				{
					Queued item;
					{
						std::unique_lock<std::mutex> guard(queueLock);
						queueChanged.wait(guard, [&] { return (!queue.empty() || inputEnded); });
						if (queue.empty())
							return;
						item = std::move(queue.front());
						queue.pop_front();
					}
					bool dropped = false;
					{
						std::lock_guard<std::mutex> guard(cancelLock);
						dropped = (cancelled.count(item.key) > 0);
					}
					std::optional<Json> reply;
					if (!dropped)
						reply = Handle(item.message);
					{
						std::lock_guard<std::mutex> guard(cancelLock);
						dropped = (cancelled.erase(item.key) > 0);
						inFlight.erase(item.key);
					}
					if (reply && !dropped)
						write(*reply);   // a cancelled request gets no reply (MCP spec)
				}
			});
		for (std::string line; std::getline(input, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (line.empty())
				continue;
			if (line.size() > kMessageBytes)
			{
				write(Error(Json(), -32600, "Message too large"));
				continue;
			}
			const Json message = Json::parse(line, nullptr, false);
			if (message.is_discarded())
			{
				write(Error(Json(), -32700, "Not valid JSON"));
				continue;
			}
			const std::string method = ((message.is_object() && message.contains("method") && message["method"].is_string()) ? message["method"].get<std::string>() : std::string());
			if (method == "notifications/cancelled")
			{
				const Json params = message.value("params", Json::object());
				if (params.contains("requestId"))
				{
					std::lock_guard<std::mutex> guard(cancelLock);
					const std::string key = params["requestId"].dump();
					if (inFlight.count(key))
						cancelled.insert(key);
				}
				continue;
			}
			if (method == "tools/call" && message.contains("id"))
			{
				const std::string key = message["id"].dump();
				{
					std::lock_guard<std::mutex> guard(cancelLock);
					inFlight.insert(key);
				}
				std::lock_guard<std::mutex> guard(queueLock);
				queue.push_back({ message, key });
				queueChanged.notify_all();
				continue;
			}
			const std::optional<Json> reply = Handle(message);
			if (reply)
				write(*reply);
		}
		// The client closed its end: the calls it already sent finish (each tool has a time limit), then what it started stops.
		{
			std::lock_guard<std::mutex> guard(queueLock);
			inputEnded = true;
			queueChanged.notify_all();
		}
		worker.join();
		StopAllJobs("Stopped (MCP client closed)");
	}

	// ---- jobs ----------------------------------------------------------------------------------------------------------------

	std::shared_ptr<AgentMcpServer::JobState> AgentMcpServer::FindJob(const Json& arguments, std::string& problem) const
	{
		const std::string wanted = Str(arguments, "job");
		std::lock_guard<std::mutex> guard(lock);
		if (!wanted.empty())
		{
			const auto found = jobs.find(wanted);
			if (found == jobs.end())
			{
				problem = "No job " + wanted + " in this session. Start one with job_start.";
				return nullptr;
			}
			return found->second;
		}
		std::shared_ptr<JobState> only;
		int active = 0;
		for (const std::string& id : order)
		{
			const std::shared_ptr<JobState>& job = jobs.at(id);
			std::lock_guard<std::mutex> inner(job->lock);
			if (job->meta.Active())
			{
				only = job;
				++active;
			}
		}
		if (active == 1)
			return only;
		problem = (active == 0 ? std::string("No job is active: start one with job_start, or name the job in job.") : std::string("Name the job in job: more than one is active."));
		return nullptr;
	}

	void AgentMcpServer::AppendJournal(JobState& job, const AgentJobEntry& entry)
	{
		std::lock_guard<std::mutex> guard(job.lock);
		AgentJobEntry row = entry;
		row.n = static_cast<int>(job.journal.size()) + 1;
		row.time = NowUtc();
		row.model = kAgentMcpExecutorName;
		row.inputs = AgentJobClip(row.inputs);
		row.result = AgentJobClip(row.result);
		job.journal.push_back(row);
		std::string error;
		AgentJobSaveJournal(job.dataFolder, job.meta.id, job.journal, error);
	}

	void AgentMcpServer::Finish(JobState& job, const std::string& status, const std::string& reason)
	{
		std::lock_guard<std::mutex> guard(job.lock);
		if (job.meta.Over())
			return;
		job.meta.status = status;
		job.meta.endReason = reason;
		job.meta.ended = NowUtc();
		if (job.task)
		{
			AgentFinishJob(job.record, *job.core, status, reason);
			std::string error;
			AgentSaveRecord(job.dataFolder, job.record, error);
		}
		else if (status == "Done")
			job.core->Emit({ JobEvent::Kind::Done, 0, "Done", Json::object() });
		else if (status == "Failed")
			job.core->Emit({ JobEvent::Kind::Failed, 0, reason, Json::object() });
		else
			job.core->Emit({ JobEvent::Kind::Stopped, 0, "Stopped", Json::object() });
		std::string error;
		job.Save(error);
	}

	void AgentMcpServer::StopAllJobs(const std::string& reason)
	{
		std::vector<std::shared_ptr<JobState>> all;
		{
			std::lock_guard<std::mutex> guard(lock);
			for (const std::string& id : order)
				all.push_back(jobs.at(id));
		}
		for (const std::shared_ptr<JobState>& job : all)
			Finish(*job, "Stopped", reason);
	}

	Json AgentMcpServer::PacketGet(const Json& arguments)
	{
		if (!config.packetSource)
			return TextResult("No packet source: open a repository in RedSquirrel (the packet is built from its index).", true);
		AgentPacket packet;
		std::string error;
		if (!config.packetSource(arguments, packet, error))
			return TextResult(error.empty() ? std::string("The packet could not be built") : error, true);
		packet.jobKind = (Str(arguments, "job_kind") == "task" ? AgentJobKind::Task : AgentJobKind::Review);
		FinishAgentPacket(packet);
		{
			std::lock_guard<std::mutex> guard(lock);
			current = packet;
		}
		return TextResult(PacketText(packet), false);
	}

	Json AgentMcpServer::JobStart(const Json& arguments)
	{
		AgentPacket packet;
		if (arguments.contains("packet") && !arguments["packet"].is_null())
		{
			std::string error;
			const std::string text = (arguments["packet"].is_string() ? arguments["packet"].get<std::string>() : arguments["packet"].dump());
			if (!AgentPacketFromJson(text, packet, error))
				return TextResult("The packet is refused: " + error, true);
		}
		else
		{
			std::lock_guard<std::mutex> guard(lock);
			if (!current)
				return TextResult("No packet yet: call packet_get first, or pass the packet.", true);
			packet = *current;
		}
		const std::string kindName = Str(arguments, "kind");
		if (!kindName.empty() && kindName != "review" && kindName != "task")
			return TextResult("kind must be review or task", true);
		if (!kindName.empty())
			packet.jobKind = (kindName == "task" ? AgentJobKind::Task : AgentJobKind::Review);
		if (packet.jobMode == "auto")
			return TextResult("Auto mode is not offered over MCP: the person starts an auto job in RedSquirrel. Use a packet with job mode step.", true);
		if (packet.version > kAgentPacketVersion)
			return TextResult("This packet is version " + std::to_string(packet.version) + "; this RedSquirrel reads up to version " + std::to_string(kAgentPacketVersion), true);
		std::string title = Str(arguments, "title");
		if (title.empty())
			title = (packet.taskTitle.empty() ? std::string("MCP job") : packet.taskTitle);
		const bool task = (packet.jobKind == AgentJobKind::Task);
		const std::string repoKey = AgentRepoKey(config.repoRoot);
		const std::string refusal = AgentJobRefusal(AgentJobLoadAll(config.dataFolder), task ? "task" : "review", repoKey);
		if (!refusal.empty())
			return TextResult(refusal, true);

		const auto state = std::make_shared<JobState>();
		state->task = task;
		state->dataFolder = config.dataFolder;
		state->packet = packet;
		AgentSandbox box;
		box.personRepo = config.repoRoot;
		box.task = task;
		std::string jobId;
		if (task)
		{
			AgentJobRecord& record = state->record;
			record.slug = AgentSlug(title);
			record.id = AgentNewId(packet.contentId + title);
			record.packetContentId = packet.contentId;
			record.title = title;
			record.repoRoot = ToUtf8(config.repoRoot);
			record.totalSteps = packet.limits.maxSteps;
			record.branch = "agent/" + record.Name();
			const AgentOutcome made = AgentCreateWorktree(config.dataFolder, record);
			if (!made.ok)
				return TextResult("The job was not started: " + made.problem, true);
			std::string error;
			AgentSaveRecord(config.dataFolder, record, error);
			jobId = record.Name();
			box.root = FromUtf8(record.worktree);
			box.baseRev = record.baseCommit;
			box.agentBranch = record.branch;
			state->packet.worktreePath = record.worktree;
			state->packet.worktreeBranch = record.branch;
		}
		else
		{
			jobId = AgentSlug(title) + "-" + AgentNewId(packet.contentId + title);
			box.root = config.repoRoot;
		}
		state->root = box.root;
		AgentJobMeta& meta = state->meta;
		meta.id = jobId;
		meta.title = title;
		meta.kind = (task ? "task" : "review");
		meta.preset = "agent-mcp";
		meta.packetId = packet.contentId;
		meta.executor = kAgentMcpExecutorName;
		meta.status = "Running";
		meta.budget = AgentJobBudget::ForKind(meta.kind);
		meta.started = NowUtc();
		meta.repo = repoKey;
		meta.branch = (task ? state->record.branch : std::string());
		meta.mode = "step";
		state->core = std::make_shared<JobCore>(jobId, kAgentMcpExecutorName, packet.contentId, packet.jobKind, nullptr);

		AgentToolBackend backend = (config.backendFactory ? config.backendFactory() : AgentToolBackend());
		JobState* raw = state.get();
		backend.bodies["git.commit"] = [this, raw](const AgentToolCall& call) -> ToolResult
		{
			const std::string message = Str(call.arguments, "message");
			if (message.empty())
				return { "git.commit needs a message", true };
			std::string sha, problem;
			if (!CommitWorktreeChange(*raw, message, sha, problem))
				return { problem, true };
			return { "commit " + sha.substr(0, 10) + " on the agent branch", false };
		};
		state->session = std::make_shared<AgentToolSession>(box, std::move(backend));
		state->session->SetJournal([this, raw](const AgentToolRecord& record)
			{
				AgentJobEntry entry;
				entry.step = "MCP call";
				entry.tool = record.tool;
				entry.inputs = record.inputs;
				entry.result = record.result;
				entry.durationMs = record.durationMs;
				entry.cls = record.cls;
				entry.outcome = record.outcome;
				entry.reason = record.reason;
				{
					std::lock_guard<std::mutex> guard(raw->lock);
					++raw->toolCalls;
				}
				AppendJournal(*raw, entry);
			});
		std::string error;
		if (!state->Save(error))
			return TextResult("The job was not started: " + error, true);
		{
			std::lock_guard<std::mutex> guard(lock);
			jobs[jobId] = state;
			order.push_back(jobId);
		}
		return TextResult(Json{ { "job", jobId }, { "kind", meta.kind }, { "executor", kAgentMcpExecutorName }, { "packet_content_id", packet.contentId },
			{ "branch", meta.branch }, { "worktree", task ? state->record.worktree : std::string() },
			{ "tools", "read tools freely; change tools only inside the worktree; approve tools ask the person in RedSquirrel" } }.dump(), false);
	}

	Json AgentMcpServer::JobStatusTool(const Json& arguments)
	{
		std::string problem;
		const std::shared_ptr<JobState> job = FindJob(arguments, problem);
		if (!job)
			return TextResult(problem, true);
		std::lock_guard<std::mutex> guard(job->lock);
		ApplyApprovalAnswers(*job);
		const std::filesystem::path folder = AgentJobFolder(job->dataFolder, job->meta.id);
		Json unanswered = Json::array();
		for (const Json& card : job->cards)
			if (AgentMcpAnswerFor(folder, card.value("id", 0)).empty())
				unanswered.push_back(card);
		Json answers = Json::array();
		for (const AgentMcpApprovalAnswer& answer : AgentMcpReadAnswers(folder))
			answers.push_back({ { "id", answer.id }, { "tool", answer.tool }, { "answer", answer.answer },
				{ "text", answer.answer == kMcpAnswerDeclined ? kMcpDeclinedText : kMcpApprovedText }, { "time", answer.time } });
		Json commits = Json::array();
		for (const AgentCommitRecord& commit : job->record.commits)
			commits.push_back({ { "sha", commit.sha }, { "subject", commit.subject } });
		return TextResult(Json{ { "job", job->meta.id }, { "kind", job->meta.kind }, { "title", job->meta.title }, { "status", job->meta.status },
			{ "end_reason", job->meta.endReason }, { "executor", job->meta.executor }, { "packet_content_id", job->meta.packetId }, { "branch", job->meta.branch },
			{ "worktree", job->task ? job->record.worktree : std::string() }, { "findings", job->findings.size() }, { "commits", commits },
			{ "tool_calls", job->toolCalls }, { "pending_approvals", unanswered }, { "approval_answers", answers } }.dump(), false);
	}

	void AgentMcpServer::ApplyApprovalAnswers(JobState& job)
	{
		if (job.meta.status != "Waiting for you")
			return;
		const std::filesystem::path folder = AgentJobFolder(job.dataFolder, job.meta.id);
		for (const Json& card : job.cards)
			if (AgentMcpAnswerFor(folder, card.value("id", 0)).empty())
				return;   // a card still waits
		job.meta.status = "Running";
		std::string error;
		job.Save(error);
	}

	bool AgentMcpServer::CommitWorktreeChange(JobState& job, const std::string& message, std::string& sha, std::string& problem)
	{
		if (!job.task)
		{
			problem = "review jobs do not change files";
			return false;
		}
		const std::vector<std::string> paths = job.session->ChangedPaths();
		if (paths.empty())
		{
			problem = "Nothing was written in the worktree since the last commit: write the change with file_write or file_patch first.";
			return false;
		}
		AgentCommitSpec spec;
		spec.subject = FirstLine(message);
		const std::size_t end = message.find('\n');
		if (end != std::string::npos)
			spec.body = message.substr(end + 1);
		spec.why = "Committed for an MCP agent";
		if (spec.subject.empty())
		{
			problem = "The commit message needs a subject line.";
			return false;
		}
		std::lock_guard<std::mutex> guard(job.lock);
		const AgentOutcome made = AgentCommitWritten(job.record, spec, paths);
		if (!made.ok)
		{
			problem = made.problem;
			return false;
		}
		job.session->ClearChanged();
		std::string error;
		AgentSaveRecord(job.dataFolder, job.record, error);
		sha = job.record.commits.back().sha;
		return true;
	}

	Json AgentMcpServer::ResultSubmit(const Json& arguments)
	{
		std::string problem;
		const std::shared_ptr<JobState> job = FindJob(arguments, problem);
		if (!job)
			return TextResult(problem, true);
		{
			std::lock_guard<std::mutex> guard(job->lock);
			if (job->meta.Over())
				return TextResult("The job is over (" + job->meta.status + "); start another with job_start.", true);
		}
		const std::string message = Str(arguments, "commit_message");
		if (!message.empty() && !job->task)
			return TextResult("review jobs do not change files: a review result has findings and a note, no commit", true);
		const bool final = (!arguments.contains("final") || !arguments["final"].is_boolean() || arguments["final"].get<bool>());
		const std::string statusWord = (Str(arguments, "status").empty() ? std::string("done") : Str(arguments, "status"));
		if (statusWord != "done" && statusWord != "failed" && statusWord != "stopped")
			return TextResult("status must be done, failed or stopped", true);

		std::string sha;
		if (!message.empty() && !CommitWorktreeChange(*job, message, sha, problem))
			return TextResult(problem, true);

		// Through the one intake every executor uses: version, content id, secrets cut again.
		Json intake = { { "version", kAgentPacketVersion }, { "job", job->meta.id }, { "packet_content_id", job->meta.packetId }, { "status", "done" },
			{ "findings", arguments.contains("findings") ? arguments["findings"] : Json::array() }, { "commits", Json::array() }, { "journal", Json::array() },
			{ "error", Str(arguments, "error") } };
		if (!sha.empty())
			intake["commits"].push_back({ { "sha", sha }, { "subject", FirstLine(message) } });
		if (!Str(arguments, "note").empty())
			intake["journal"].push_back({ { "step", 0 }, { "attempt", 1 }, { "state", "done" }, { "tokens", 0 }, { "note", Str(arguments, "note") } });
		AgentResult parsed;
		std::string error;
		if (!ParseAgentResult(intake.dump(), job->meta.packetId, job->task ? AgentJobKind::Task : AgentJobKind::Review, parsed, error))
			return TextResult("The result is refused: " + error, true);

		for (const AgentResultFinding& finding : parsed.findings)
		{
			job->core->Emit({ JobEvent::Kind::Finding, 0, finding.text, { { "check", finding.check }, { "path", finding.path }, { "line", finding.line },
				{ "severity", finding.severity }, { "text", finding.text } } });
			AgentJobFinding saved(finding.check, finding.path, finding.line, finding.severity, finding.text);
			saved.id = finding.check + "@" + finding.path + ":" + std::to_string(finding.line);
			saved.source = kAgentMcpExecutorName;
			std::lock_guard<std::mutex> guard(job->lock);
			job->findings.push_back(saved);
		}
		for (const AgentResultCommit& commit : parsed.commits)
			job->core->Emit({ JobEvent::Kind::Commit, 0, commit.subject, { { "sha", commit.sha }, { "subject", commit.subject } } });
		for (const AgentResultStep& step : parsed.journal)
			job->core->Emit({ JobEvent::Kind::Journal, step.step, step.note, { { "attempt", step.attempt }, { "state", step.state }, { "tokens", step.tokens }, { "note", step.note } } });
		{
			std::lock_guard<std::mutex> guard(job->lock);
			if (!parsed.journal.empty())
				job->note = parsed.journal.back().note;
			std::string saveError;
			AgentJobSaveFindings(job->dataFolder, job->meta.id, job->findings, saveError, job->note);
		}
		AgentJobEntry entry;
		entry.step = "Result";
		entry.tool = "result.submit";
		entry.inputs = std::to_string(parsed.findings.size()) + " findings" + (sha.empty() ? std::string() : ", 1 commit");
		entry.result = (parsed.journal.empty() ? std::string("result kept") : parsed.journal.back().note);
		AppendJournal(*job, entry);
		if (final)
		{
			if (statusWord == "done")
				Finish(*job, "Done", std::string());
			else if (statusWord == "failed")
				Finish(*job, "Failed", parsed.error.empty() ? std::string("The agent reported a failure") : parsed.error);
			else
				Finish(*job, "Stopped", "Stopped by the agent");
		}
		return TextResult(Json{ { "job", job->meta.id }, { "findings", parsed.findings.size() }, { "commit", sha }, { "status", final ? statusWord : std::string("running") } }.dump(), false);
	}

	Json AgentMcpServer::JobToolCall(const AgentToolSpec& spec, const Json& arguments)
	{
		std::string problem;
		const std::shared_ptr<JobState> job = FindJob(arguments, problem);
		if (!job)
			return TextResult(problem, true);
		{
			std::lock_guard<std::mutex> guard(job->lock);
			if (job->meta.Over())
				return TextResult("The job is over (" + job->meta.status + "); start another with job_start.", true);
		}
		Json forSession = arguments;
		forSession.erase("job");
		if (spec.cls == AgentToolClass::Approve)
		{
			// Never acts: a Confirm card for the person in the app, and the client is told so. A call the person answered already (the same tool
			// and arguments) gets the answer: declined tells the outside agent so, approved is recorded and nothing is sent (ADO writes come later).
			{
				std::lock_guard<std::mutex> guard(job->lock);
				const std::filesystem::path folder = AgentJobFolder(job->dataFolder, job->meta.id);
				for (const Json& earlier : job->cards)
				{
					const std::string answered = AgentMcpAnswerFor(folder, earlier.value("id", 0));
					if (answered.empty() || earlier.value("tool", std::string()) != spec.name || earlier.value("arguments", Json::object()) != forSession)
						continue;
					ApplyApprovalAnswers(*job);
					if (answered == kMcpAnswerDeclined)
						return TextResult(std::string(spec.name) + ": " + kMcpDeclinedText + ". Nothing was sent.", true);
					return TextResult(std::string(kMcpApprovedText) + ". Nothing was sent.", false);
				}
			}
			Json card = { { "tool", spec.name }, { "question", spec.approveQuestion }, { "accept", spec.approveButton }, { "arguments", forSession }, { "time", NowUtc() },
				{ "executor", kAgentMcpExecutorName } };
			{
				std::lock_guard<std::mutex> guard(job->lock);
				card["id"] = static_cast<int>(job->cards.size()) + 1;
				job->cards.push_back(card);
				job->meta.status = "Waiting for you";
				++job->toolCalls;
				std::string error;
				job->Save(error);
				std::ofstream file(AgentJobFolder(job->dataFolder, job->meta.id) / "pending_approval.json", std::ios::binary | std::ios::trunc);
				file << Json{ { "version", 1 }, { "job", job->meta.id }, { "cards", job->cards } }.dump(2);
			}
			AgentJobEntry entry;
			entry.step = "MCP call";
			entry.tool = spec.name;
			entry.cls = AgentToolClassName(spec.cls);
			entry.outcome = "refused";
			entry.reason = kAgentMcpNeedsPerson;
			entry.inputs = AgentJobClip(forSession.dump());
			entry.result = spec.approveQuestion;
			AppendJournal(*job, entry);
			return TextResult(std::string(kAgentMcpNeedsPerson) + " (" + spec.approveQuestion + "). Nothing was sent.", true);
		}
		return AgentToolsMcpCall(*job->session, spec, forSession);
	}

	Json AgentMcpServer::CallTool(const Json& params)
	{
		if (!config.enabled)
			return TextResult(kAgentMcpOffReason, true);
		if (!params.contains("name") || !params["name"].is_string())
			throw RpcError{ -32602, "tools/call needs a tool name" };
		const std::string name = params["name"].get<std::string>();
		Json arguments = Json::object();
		if (params.contains("arguments") && !params["arguments"].is_null())
		{
			if (!params["arguments"].is_object())
				throw RpcError{ -32602, "arguments must be an object" };
			arguments = params["arguments"];
		}
		if (name == "packet_get")
			return PacketGet(arguments);
		if (name == "job_start")
			return JobStart(arguments);
		if (name == "job_status")
			return JobStatusTool(arguments);
		if (name == "result_submit")
			return ResultSubmit(arguments);
		const AgentToolSpec* spec = AgentToolFromMcpName(name);
		if (spec == nullptr)
			throw RpcError{ -32602, "Unknown tool " + name };
		return JobToolCall(*spec, arguments);
	}

	// ---- the Settings card -----------------------------------------------------------------------------------------------------

	std::filesystem::path AgentMcpProgramPath()
	{
#ifdef _WIN32
		std::vector<wchar_t> path(32768, L'\0');
		const unsigned long length = GetModuleFileNameW(nullptr, path.data(), static_cast<unsigned long>(path.size()));
		return (length > 0 ? std::filesystem::path(path.data()).parent_path() / "rs.exe" : std::filesystem::path("rs.exe"));
#else
		std::error_code error;
		const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
		return (error ? std::filesystem::path("rs") : self.parent_path() / "rs");
#endif
	}

	std::string AgentMcpCommandLine(const std::filesystem::path& program, const std::filesystem::path& repoRoot, const std::filesystem::path& dataFolder)
	{
		return (Quoted(Slash(program)) + " --repo " + Quoted(Slash(repoRoot)) + " --data " + Quoted(Slash(dataFolder)) + " mcp-agent");
	}

	std::string AgentMcpConfigBlock(const std::filesystem::path& program, const std::filesystem::path& repoRoot, const std::filesystem::path& dataFolder)
	{
		const Json block = { { "mcpServers", { { "redsquirrel-agent", { { "command", Slash(program) },
			{ "args", Json::array({ "--repo", Slash(repoRoot), "--data", Slash(dataFolder), "mcp-agent" }) } } } } } };
		return block.dump(2);
	}
}
