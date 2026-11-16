#pragma once

// RedSquirrel as an MCP server for the agent pipeline (Phase 3, step 6): an outside agent asks for the packet, starts a job, uses the job's
// tools by class inside the job's worktree and hands the result back, through the same packet, sandbox, journal and job files as Copy to agent and
// the local jobs. JSON-RPC 2.0 over stdio, one message per line, protocol 2025-06-18. Off by default (setting mcp_enabled): when off it answers
// initialize and refuses every tool. Nothing here pushes, writes to Azure DevOps, runs a shell or opens a socket. Plan: docs/plans/mcp.md.

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <iosfwd>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelAgentTools.h"

namespace redsquirrel
{
	constexpr const char* kAgentMcpProtocolVersion = "2025-06-18";
	constexpr const char* kAgentMcpExecutorName = "mcp";
	constexpr const char* kAgentMcpOffReason = "RedSquirrel's MCP server is off: set mcp_enabled to on in Settings > Agents";
	constexpr const char* kAgentMcpNeedsPerson = "needs the person: approve in RedSquirrel";

	struct AgentMcpConfig
	{
		bool enabled = false;                 // setting mcp_enabled
		std::filesystem::path dataFolder;     // the app's data folder: jobs/, agent/
		std::filesystem::path repoRoot;       // the person's repository (never written)
		// packet_get: the Copy to agent packet for these arguments (kind, depth, key, path, first_line, last_line, notes ...). False with the reason.
		std::function<bool(const nlohmann::json& arguments, AgentPacket& packet, std::string& error)> packetSource;
		// The bodies the host supplies for the tools (index.search, tests.run ...); empty: tools with no built-in body answer "not connected here".
		std::function<AgentToolBackend()> backendFactory;
	};

	class AgentMcpServer
	{
	public:
		explicit AgentMcpServer(AgentMcpConfig config);
		~AgentMcpServer();
		AgentMcpServer(const AgentMcpServer&) = delete;
		AgentMcpServer& operator=(const AgentMcpServer&) = delete;

		// The reply to one message; nothing for a notification. Thread safe.
		std::optional<nlohmann::json> Handle(const nlohmann::json& message);
		// Reads messages until the input ends. A tools/call runs on a worker so that a cancel can arrive meanwhile; replies are written whole,
		// one per line, nothing else goes to the output. At the end of the input the jobs this server started and that are still active are stopped.
		void Serve(std::istream& input, std::ostream& output);
		// Marks every active job of this server Stopped with this end reason.
		void StopAllJobs(const std::string& reason);

		bool Enabled() const { return config.enabled; }
		std::vector<std::string> JobIds() const;

	private:
		struct JobState;
		nlohmann::json Initialize(const nlohmann::json& params);
		nlohmann::json ToolList() const;
		nlohmann::json CallTool(const nlohmann::json& params);
		nlohmann::json ResourceList() const;
		nlohmann::json ResourceRead(const nlohmann::json& params, bool& found);
		nlohmann::json PacketGet(const nlohmann::json& arguments);
		nlohmann::json JobStart(const nlohmann::json& arguments);
		nlohmann::json JobStatusTool(const nlohmann::json& arguments);
		nlohmann::json ResultSubmit(const nlohmann::json& arguments);
		nlohmann::json JobToolCall(const AgentToolSpec& spec, const nlohmann::json& arguments);
		std::shared_ptr<JobState> FindJob(const nlohmann::json& arguments, std::string& problem) const;
		void AppendJournal(JobState& job, const AgentJobEntry& entry);
		void Finish(JobState& job, const std::string& status, const std::string& reason);
		std::string PacketText(const AgentPacket& packet) const;
		// Reads approval_answer.json (written by the app's Confirm card): a Waiting for you job with no unanswered card goes back to Running. The job's lock is held.
		void ApplyApprovalAnswers(JobState& job);
		// Commits what the job's tools wrote in the worktree (the git.commit tool and result_submit): the full sha, or why not.
		bool CommitWorktreeChange(JobState& job, const std::string& message, std::string& sha, std::string& problem);

		AgentMcpConfig config;
		mutable std::mutex lock;
		std::map<std::string, std::shared_ptr<JobState>> jobs;
		std::vector<std::string> order;
		std::optional<AgentPacket> current;
	};

	// ---- the Settings card ------------------------------------------------------------------------------------------------------

	// The `rs` program that sits next to the running program (the app and rs are built into one folder); the plain name `rs` when it cannot be told.
	std::filesystem::path AgentMcpProgramPath();
	// The exact command line for an MCP client: the program, --repo, --data and mcp-agent, each quoted when it has a space.
	std::string AgentMcpCommandLine(const std::filesystem::path& program, const std::filesystem::path& repoRoot, const std::filesystem::path& dataFolder);
	// The same as a config block (mcpServers) to paste into a client's configuration.
	std::string AgentMcpConfigBlock(const std::filesystem::path& program, const std::filesystem::path& repoRoot, const std::filesystem::path& dataFolder);
}
