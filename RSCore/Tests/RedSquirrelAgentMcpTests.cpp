#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <istream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <thread>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentMcpApproval.h"
#include "RedSquirrelAgentMcpServer.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	// A pipe between the test (the MCP client) and Serve: a line pushed is read by the server; Close is the client closing its end.
	class PipeBuffer : public std::streambuf
	{
	public:
		void Push(const std::string& line)
		{
			std::lock_guard<std::mutex> guard(lock);
			pending.push_back(line + "\n");
			changed.notify_all();
		}
		void Close()
		{
			std::lock_guard<std::mutex> guard(lock);
			closed = true;
			changed.notify_all();
		}

	protected:
		int_type underflow() override
		{
			std::unique_lock<std::mutex> guard(lock);
			changed.wait(guard, [this] { return (!pending.empty() || closed); });
			if (pending.empty())
				return traits_type::eof();
			chunk = pending.front();
			pending.pop_front();
			setg(chunk.data(), chunk.data(), chunk.data() + chunk.size());
			return traits_type::to_int_type(*gptr());
		}

	private:
		std::mutex lock;
		std::condition_variable changed;
		std::deque<std::string> pending;
		std::string chunk;
		bool closed = false;
	};

	std::vector<Json> Lines(const std::string& text)
	{
		std::vector<Json> parsed;
		std::istringstream in(text);
		for (std::string line; std::getline(in, line);)
			if (!line.empty())
				parsed.push_back(Json::parse(line));
		return parsed;
	}

	// A real temporary repository with one commit, a data folder and a server over them. The packet source answers with a fixed Review packet.
	class AgentMcpTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_agentmcp_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			repo = folder / "repo";
			data = folder / "data";
			outside = folder / "outside";
			std::filesystem::create_directories(repo / "src");
			std::filesystem::create_directories(data);
			std::filesystem::create_directories(outside);
			Git({ "init", "-q", "-b", "main" });
			Git({ "config", "user.name", "Test Person" });
			Git({ "config", "user.email", "person@example.com" });
			Git({ "config", "core.autocrlf", "false" });
			std::ofstream(repo / "README.txt", std::ios::binary) << "start\n";
			std::ofstream(repo / "src" / "Axis.cpp", std::ios::binary) << "int Home() { return 0; }\n";
			Git({ "add", "." });
			Git({ "commit", "-q", "-m", "chore: start" });
			before = AgentReadUserState(repo);
			Make(true);
		}

		void TearDown() override
		{
			server.reset();
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		void Make(bool enabled)
		{
			AgentMcpConfig config;
			config.enabled = enabled;
			config.dataFolder = data;
			config.repoRoot = repo;
			config.packetSource = [](const Json&, AgentPacket& packet, std::string&)
			{
				packet = ReviewPacket();
				return true;
			};
			config.backendFactory = [this]
			{
				AgentToolBackend backend = AgentStubToolBackend();
				backend.bodies["ado.comment"] = [this](const AgentToolCall&) -> ToolResult
				{
					++adoSent;
					return { "sent", false };
				};
				backend.bodies["symbol.callers"] = [this](const AgentToolCall&) -> ToolResult
				{
					++blockedCalls;
					std::unique_lock<std::mutex> guard(gateLock);
					gateChanged.wait_for(guard, std::chrono::seconds(10), [this] { return gateOpen; });
					return { "src/Motion.cpp:88  Motion::Start\n", false };
				};
				return backend;
			};
			server = std::make_unique<AgentMcpServer>(config);
		}

		static AgentPacket ReviewPacket()
		{
			AgentContext context;
			context.title = "Review bugfix/1174-empty";
			context.markdown = "# Pull request prompt\n\n## Answer format\n\nList the risks.\n";
			context.tokens = 120;
			context.budgetTokens = 6000;
			AgentOrigin origin;
			origin.repository = "demo";
			origin.branch = "bugfix/1174-empty";
			origin.commit = "abc1234";
			origin.base = "main";
			origin.baseSha = "def5678";
			return BuildAgentPacket(context, AgentKind::Pr, AgentDepth::Small, origin, "check the empty case");
		}

		void OpenGate()
		{
			std::lock_guard<std::mutex> guard(gateLock);
			gateOpen = true;
			gateChanged.notify_all();
		}

		std::string Git(const std::vector<std::string>& arguments)
		{
			const AgentGitRun run = AgentGit(repo, arguments);
			EXPECT_TRUE(run.ok) << run.Text();
			return run.output;
		}

		Json Rpc(const std::string& method, const Json& params = Json::object(), int id = 1)
		{
			const std::optional<Json> reply = server->Handle({ { "jsonrpc", "2.0" }, { "id", id }, { "method", method }, { "params", params } });
			return (reply ? *reply : Json());
		}

		// The result object of a tools/call.
		Json Call(const std::string& tool, const Json& arguments = Json::object())
		{
			const Json reply = Rpc("tools/call", { { "name", tool }, { "arguments", arguments } });
			EXPECT_TRUE(reply.contains("result")) << reply.dump();
			return reply.value("result", Json::object());
		}

		static std::string Text(const Json& result)
		{
			return (result.contains("content") && !result["content"].empty() ? result["content"][0].value("text", std::string()) : std::string());
		}

		std::string StartJob(const std::string& kind)
		{
			const Json packet = Call("packet_get", { { "job_kind", kind } });
			EXPECT_FALSE(packet.value("isError", true)) << Text(packet);
			const Json started = Call("job_start", { { "kind", kind }, { "title", "Mcp " + kind + " job" } });
			EXPECT_FALSE(started.value("isError", true)) << Text(started);
			return Json::parse(Text(started)).value("job", std::string());
		}

		Json JobFile(const std::string& job, const std::string& name)
		{
			std::ifstream in(AgentJobFolder(data, job) / name, std::ios::binary);
			return Json::parse(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), nullptr, false);
		}

		std::filesystem::path Worktree(const std::string& job)
		{
			return FromUtf8(Json::parse(Text(Call("job_status", { { "job", job } }))).value("worktree", std::string()));
		}

		std::filesystem::path folder, repo, data, outside;
		AgentUserState before;
		std::unique_ptr<AgentMcpServer> server;
		std::atomic<int> adoSent{ 0 };
		std::atomic<int> blockedCalls{ 0 };
		std::mutex gateLock;
		std::condition_variable gateChanged;
		bool gateOpen = false;
	};
}

TEST_F(AgentMcpTest, InitializeAnswersTheProtocolVersionAndCapabilities)
{
	const Json reply = Rpc("initialize", { { "protocolVersion", "2025-06-18" }, { "clientInfo", { { "name", "claude-code" } } } });
	EXPECT_EQ(reply["id"], 1);
	EXPECT_EQ(reply["result"]["protocolVersion"], "2025-06-18");
	EXPECT_TRUE(reply["result"]["capabilities"].contains("tools"));
	EXPECT_TRUE(reply["result"]["capabilities"].contains("resources"));
	EXPECT_EQ(reply["result"]["serverInfo"]["name"], "redsquirrel");
	EXPECT_EQ(Rpc("initialize", { { "protocolVersion", "1999-01-01" } })["result"]["protocolVersion"], kAgentMcpProtocolVersion);
	EXPECT_FALSE(server->Handle({ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } }).has_value());
}

TEST_F(AgentMcpTest, ToolsListOffersTheToolsByClassAndNoShellOrPush)
{
	const Json tools = Rpc("tools/list")["result"]["tools"];
	std::map<std::string, std::string> classes;
	for (const Json& tool : tools)
		classes[tool["name"]] = tool["description"].get<std::string>();
	for (const char* name : { "packet_get", "job_start", "job_status", "result_submit", "index_search", "file_read", "file_write", "ado_comment" })
		EXPECT_TRUE(classes.count(name)) << name;
	EXPECT_NE(classes["index_search"].find("[read]"), std::string::npos);
	EXPECT_NE(classes["file_write"].find("[change]"), std::string::npos);
	EXPECT_NE(classes["ado_comment"].find("[approve]"), std::string::npos);
	for (const Json& tool : tools)
	{
		const std::string name = tool["name"];
		EXPECT_EQ(name.find("push"), std::string::npos) << name;
		EXPECT_EQ(name.find("shell"), std::string::npos) << name;
		EXPECT_NE(name, "run");
		EXPECT_EQ(tool["inputSchema"]["type"], "object") << name;
	}
	bool searchTakesAJob = false;
	for (const Json& tool : tools)
		searchTakesAJob = (searchTakesAJob || (tool["name"] == "index_search" && tool["inputSchema"]["properties"].contains("job")));
	EXPECT_TRUE(searchTakesAJob);
}

TEST_F(AgentMcpTest, WhenDisabledInitializeWorksAndEveryToolIsRefusedWithAReason)
{
	Make(false);
	EXPECT_EQ(Rpc("initialize", { { "protocolVersion", "2025-06-18" } })["result"]["protocolVersion"], "2025-06-18");
	EXPECT_TRUE(Rpc("tools/list")["result"]["tools"].empty());
	EXPECT_TRUE(Rpc("resources/list")["result"]["resources"].empty());
	const Json refused = Call("packet_get");
	EXPECT_TRUE(refused["isError"]);
	EXPECT_NE(Text(refused).find("mcp_enabled"), std::string::npos);
	EXPECT_TRUE(Call("job_start")["isError"]);
	EXPECT_TRUE(Rpc("resources/read", { { "uri", "redsquirrel://packet/current" } }).contains("error"));
	EXPECT_TRUE(server->JobIds().empty());
	EXPECT_FALSE(std::filesystem::exists(AgentJobsFolder(data)));
}

TEST_F(AgentMcpTest, PacketGetReturnsTheVersionedPacketWithItsContentId)
{
	const Json result = Call("packet_get");
	ASSERT_FALSE(result["isError"].get<bool>()) << Text(result);
	AgentPacket parsed;
	std::string error;
	ASSERT_TRUE(AgentPacketFromJson(Text(result), parsed, error)) << error;
	EXPECT_EQ(parsed.version, kAgentPacketVersion);
	EXPECT_EQ(parsed.contentId.size(), 12u);
	EXPECT_EQ(parsed.contentId, ReviewPacket().contentId);
	const Json task = Call("packet_get", { { "job_kind", "task" } });
	EXPECT_EQ(Json::parse(Text(task))["job"]["kind"], "task");
}

TEST_F(AgentMcpTest, PacketGetWithoutARepositoryAnswersWhy)
{
	AgentMcpConfig config;
	config.enabled = true;
	config.dataFolder = data;
	config.repoRoot = repo;
	server = std::make_unique<AgentMcpServer>(config);
	const Json result = Call("packet_get");
	EXPECT_TRUE(result["isError"]);
	EXPECT_NE(Text(result).find("packet"), std::string::npos);
}

TEST_F(AgentMcpTest, JobStartForATaskMakesTheAgentBranchAndWorktreeLikeALocalJob)
{
	const std::string job = StartJob("task");
	ASSERT_FALSE(job.empty());
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["status"], "Running");
	EXPECT_EQ(status["executor"], "mcp");
	EXPECT_EQ(status["branch"].get<std::string>().rfind("agent/", 0), 0u);
	const std::filesystem::path worktree = FromUtf8(status["worktree"].get<std::string>());
	EXPECT_TRUE(std::filesystem::exists(worktree / "README.txt"));
	EXPECT_TRUE(AgentIsInside(data, worktree));
	EXPECT_FALSE(AgentIsInside(repo, worktree));
	const Json meta = JobFile(job, "job.json");
	EXPECT_EQ(meta["executor"], "mcp");
	EXPECT_EQ(meta["kind"], "task");
	EXPECT_EQ(meta["packet_id"], ReviewPacket().contentId);
	EXPECT_EQ(AgentReadUserState(repo), before);
	EXPECT_NE(Git({ "branch", "--list", status["branch"].get<std::string>() }), "");
}

TEST_F(AgentMcpTest, JobStartForAReviewHasNoWorktreeAndOnlyReadsThePersonsFolder)
{
	const std::string job = StartJob("review");
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["kind"], "review");
	EXPECT_EQ(status["worktree"], "");
	EXPECT_EQ(status["branch"], "");
	EXPECT_EQ(JobFile(job, "job.json")["executor"], "mcp");
	const Json read = Call("file_read", { { "job", job }, { "path", "src/Axis.cpp" } });
	EXPECT_FALSE(read["isError"].get<bool>()) << Text(read);
	EXPECT_NE(Text(read).find("Home"), std::string::npos);
}

TEST_F(AgentMcpTest, JobStartRefusesATamperedPacketAnAutoPacketAndASecondTaskJob)
{
	Json packet = AgentPacketToJson(ReviewPacket());
	packet["task"]["text"] = "something else than the id says";
	packet["context"]["markdown"] = "# changed\n";
	const Json tampered = Call("job_start", { { "kind", "task" }, { "packet", packet } });
	EXPECT_TRUE(tampered["isError"]);
	EXPECT_NE(Text(tampered).find("content"), std::string::npos);
	AgentPacket automatic = ReviewPacket();
	automatic.jobMode = "auto";
	FinishAgentPacket(automatic);
	const Json autoStart = Call("job_start", { { "kind", "task" }, { "packet", AgentPacketToJson(automatic) } });
	EXPECT_TRUE(autoStart["isError"]);
	EXPECT_NE(Text(autoStart).find("auto"), std::string::npos);
	EXPECT_TRUE(Call("job_start", { { "kind", "task" } })["isError"]);   // no current packet yet
	EXPECT_TRUE(server->JobIds().empty());
	ASSERT_FALSE(StartJob("task").empty());
	Call("packet_get", { { "job_kind", "task" } });
	const Json second = Call("job_start", { { "kind", "task" }, { "title", "Another" } });
	EXPECT_TRUE(second["isError"]);
	EXPECT_NE(Text(second).find("Task"), std::string::npos);
	EXPECT_FALSE(StartJob("review").empty());   // a review job is never refused
}

TEST_F(AgentMcpTest, AReadToolRunsFreely)
{
	const std::string job = StartJob("task");
	const Json found = Call("index_search", { { "job", job }, { "query", "Axis::Home" } });
	EXPECT_FALSE(found["isError"].get<bool>());
	EXPECT_NE(Text(found).find("Axis::Home"), std::string::npos);
	const Json read = Call("file_read", { { "job", job }, { "path", "README.txt" } });
	EXPECT_NE(Text(read).find("start"), std::string::npos);
}

TEST_F(AgentMcpTest, AChangeToolWritesInsideTheJobsWorktreeOnly)
{
	const std::string job = StartJob("task");
	const std::filesystem::path worktree = Worktree(job);
	const Json written = Call("file_write", { { "job", job }, { "path", "src/New.cpp" }, { "content", "int New() { return 1; }\n" } });
	EXPECT_FALSE(written["isError"].get<bool>()) << Text(written);
	EXPECT_TRUE(std::filesystem::exists(worktree / "src" / "New.cpp"));
	EXPECT_FALSE(std::filesystem::exists(repo / "src" / "New.cpp"));
	const std::vector<std::string> escapes = { ToUtf8(outside / "escape.txt"), "../../escape.txt", ToUtf8(repo / "README.txt"), "../repo/src/Axis.cpp", ".git/config" };
	for (const std::string& path : escapes)
	{
		const Json refused = Call("file_write", { { "job", job }, { "path", path }, { "content", "never\n" } });
		EXPECT_TRUE(refused["isError"]) << path;
	}
	EXPECT_FALSE(std::filesystem::exists(outside / "escape.txt"));
	EXPECT_FALSE(std::filesystem::exists(folder / "escape.txt"));
	EXPECT_EQ(AgentReadUserState(repo), before);
	std::ifstream readme(repo / "README.txt", std::ios::binary);
	std::string content((std::istreambuf_iterator<char>(readme)), std::istreambuf_iterator<char>());
	EXPECT_EQ(content, "start\n");
}

TEST_F(AgentMcpTest, AChangeToolInAReviewJobIsRefused)
{
	const std::string job = StartJob("review");
	const Json refused = Call("file_write", { { "job", job }, { "path", "src/New.cpp" }, { "content", "x\n" } });
	EXPECT_TRUE(refused["isError"]);
	EXPECT_NE(Text(refused).find("review jobs do not change files"), std::string::npos);
	EXPECT_FALSE(std::filesystem::exists(repo / "src" / "New.cpp"));
}

TEST_F(AgentMcpTest, AnApproveToolSendsNothingAndLeavesAConfirmCardInTheApp)
{
	const std::string job = StartJob("task");
	const Json result = Call("ado_comment", { { "job", job }, { "text", "Looks fine" } });
	EXPECT_TRUE(result["isError"]);
	EXPECT_NE(Text(result).find(kAgentMcpNeedsPerson), std::string::npos);
	EXPECT_EQ(adoSent.load(), 0);
	const Json cards = JobFile(job, "pending_approval.json")["cards"];
	ASSERT_EQ(cards.size(), 1u);
	const Json card = cards[0];
	EXPECT_EQ(card["tool"], "ado.comment");
	EXPECT_EQ(card["question"], "Post comment to Azure DevOps?");
	EXPECT_EQ(card["accept"], "Post comment");
	EXPECT_EQ(JobFile(job, "job.json")["status"], "Waiting for you");
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["pending_approvals"].size(), 1u);
	const Json journal = JobFile(job, "journal.json");
	bool declinedRow = false;
	for (const Json& row : journal.contains("entries") ? journal["entries"] : journal)
		declinedRow = declinedRow || (row.value("tool", "") == "ado.comment" && row.value("class", "") == "approve" && row.value("model", "") == "mcp");
	EXPECT_TRUE(declinedRow);
}

TEST_F(AgentMcpTest, ADeclinedCardTellsTheOutsideAgentAndTheJobRunsAgain)
{
	const std::string job = StartJob("task");
	const Json arguments = { { "job", job }, { "text", "Looks fine" } };
	Call("ado_comment", arguments);
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(AgentJobFolder(data, job), 1, kMcpAnswerDeclined, "t", error)) << error;
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["pending_approvals"].size(), 0u);
	ASSERT_EQ(status["approval_answers"].size(), 1u);
	EXPECT_EQ(status["approval_answers"][0]["text"], kMcpDeclinedText);
	EXPECT_EQ(status["status"], "Running");
	const Json again = Call("ado_comment", arguments);
	EXPECT_TRUE(again["isError"]);
	EXPECT_NE(Text(again).find(kMcpDeclinedText), std::string::npos);
	EXPECT_EQ(adoSent.load(), 0);
}

TEST_F(AgentMcpTest, AnApprovedCardIsRecordedAndNothingIsSent)
{
	const std::string job = StartJob("task");
	const Json arguments = { { "job", job }, { "text", "Looks fine" } };
	Call("ado_comment", arguments);
	std::string error;
	ASSERT_TRUE(AgentMcpWriteAnswer(AgentJobFolder(data, job), 1, kMcpAnswerApproved, "t", error)) << error;
	const Json again = Call("ado_comment", arguments);
	EXPECT_FALSE(again["isError"].get<bool>());
	EXPECT_NE(Text(again).find(kMcpApprovedText), std::string::npos);
	EXPECT_EQ(adoSent.load(), 0);
}

TEST_F(AgentMcpTest, ResultSubmitKeepsFindingsAndEndsTheJob)
{
	const std::string job = StartJob("review");
	const Json submitted = Call("result_submit", { { "job", job }, { "findings", Json::array({ { { "check", "naming" }, { "path", "src/Axis.cpp" }, { "line", 12 },
		{ "severity", "warning" }, { "text", "name is short; token=ghp_abcdefghijklmnopqrstuvwxyz0123456789" } } }) }, { "note", "Read the diff and the callers." } });
	ASSERT_FALSE(submitted["isError"].get<bool>()) << Text(submitted);
	const Json meta = JobFile(job, "job.json");
	EXPECT_EQ(meta["status"], "Done");
	EXPECT_FALSE(meta["ended"].get<std::string>().empty());
	const std::vector<AgentJobFinding> findings = AgentJobLoadFindings(data, job);
	ASSERT_EQ(findings.size(), 1u);
	EXPECT_EQ(findings[0].path, "src/Axis.cpp");
	EXPECT_EQ(findings[0].line, 12);
	EXPECT_EQ(findings[0].text.find("ghp_"), std::string::npos);
	const Json again = Call("result_submit", { { "job", job } });
	EXPECT_TRUE(again["isError"]);   // the job is over
}

TEST_F(AgentMcpTest, ResultSubmitCommitsTheWorktreeChangeOnTheAgentBranch)
{
	const std::string job = StartJob("task");
	Call("file_write", { { "job", job }, { "path", "src/New.cpp" }, { "content", "int New() { return 1; }\n" } });
	const Json submitted = Call("result_submit", { { "job", job }, { "commit_message", "feat(axis): add New\n\nBecause the task asked for it." }, { "final", false } });
	ASSERT_FALSE(submitted["isError"].get<bool>()) << Text(submitted);
	const std::string branch = Json::parse(Text(Call("job_status", { { "job", job } })))["branch"];
	EXPECT_EQ(Git({ "log", "-1", "--format=%s", branch }), "feat(axis): add New");
	EXPECT_EQ(Git({ "log", "--format=%s", "-1", "main" }), "chore: start");
	EXPECT_EQ(JobFile(job, "job.json")["status"], "Running");
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["commits"].size(), 1u);
	const Json nothing = Call("result_submit", { { "job", job }, { "commit_message", "feat: nothing" } });
	EXPECT_TRUE(nothing["isError"]);   // no change since the last commit
	EXPECT_EQ(AgentReadUserState(repo), before);
}

TEST_F(AgentMcpTest, ResultSubmitRefusesACommitFromAReviewJob)
{
	const std::string job = StartJob("review");
	const Json refused = Call("result_submit", { { "job", job }, { "commit_message", "feat: no" } });
	EXPECT_TRUE(refused["isError"]);
	EXPECT_EQ(JobFile(job, "job.json")["status"], "Running");
}

TEST_F(AgentMcpTest, JobStatusSaysWhereTheJobStandsAndUnknownJobsAreErrors)
{
	const std::string job = StartJob("review");
	Call("index_search", { { "job", job }, { "query", "x" } });
	const Json status = Json::parse(Text(Call("job_status", { { "job", job } })));
	EXPECT_EQ(status["job"], job);
	EXPECT_EQ(status["packet_content_id"], ReviewPacket().contentId);
	EXPECT_EQ(status["tool_calls"], 1);
	EXPECT_EQ(status["findings"], 0);
	EXPECT_TRUE(Call("job_status", { { "job", "nope-000000" } })["isError"]);
}

TEST_F(AgentMcpTest, EveryCallIsJournaledWithTheMcpExecutor)
{
	const std::string job = StartJob("task");
	Call("index_search", { { "job", job }, { "query", "x" } });
	Call("file_write", { { "job", job }, { "path", "../escape.txt" }, { "content", "x" } });
	Call("ado_comment", { { "job", job }, { "text", "x" } });
	const std::vector<AgentJobEntry> entries = AgentJobLoadJournal(data, job);
	std::set<std::string> outcomes;
	int toolRows = 0;
	for (const AgentJobEntry& entry : entries)
		if (entry.IsToolCall())
		{
			++toolRows;
			EXPECT_EQ(entry.model, "mcp");
			outcomes.insert(entry.tool + ":" + entry.outcome);
		}
	EXPECT_EQ(toolRows, 3);
	EXPECT_TRUE(outcomes.count("index.search:allowed"));
	EXPECT_TRUE(outcomes.count("file.write:refused"));
	EXPECT_TRUE(outcomes.count("ado.comment:refused") || outcomes.count("ado.comment:declined"));
}

TEST_F(AgentMcpTest, MalformedJsonRpcGetsStandardErrors)
{
	EXPECT_EQ(server->Handle(Json::array())->at("error")["code"], -32600);
	EXPECT_EQ(server->Handle({ { "jsonrpc", "2.0" }, { "id", 5 } })->at("error")["code"], -32600);
	EXPECT_EQ(server->Handle({ { "jsonrpc", "2.0" }, { "id", 5 }, { "method", 7 } })->at("error")["code"], -32600);
	EXPECT_EQ(Rpc("no/such/method")["error"]["code"], -32601);
	EXPECT_EQ(Rpc("tools/call", { { "name", 5 } })["error"]["code"], -32602);
	EXPECT_EQ(Rpc("tools/call", { { "name", "git_push" } })["error"]["code"], -32602);
	EXPECT_EQ(Rpc("resources/read", { { "uri", "redsquirrel://nothing" } })["error"]["code"], -32002);
	EXPECT_EQ(Rpc("tools/call", { { "name", "file_write" }, { "arguments", "text" } })["error"]["code"], -32602);
	const Json missing = Call("file_read", { { "path", "README.txt" } });
	EXPECT_TRUE(missing["isError"]);   // no job
	EXPECT_NE(Text(missing).find("job"), std::string::npos);
	EXPECT_EQ(Rpc("ping")["result"], Json::object());
}

TEST_F(AgentMcpTest, ServeAnswersEachLineAndWritesNothingElse)
{
	std::istringstream input("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\"}}\n"
		"{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n"
		"not json at all\n"
		"\n"
		"{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}\r\n"
		"{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"ping\"}\n");
	std::ostringstream output;
	server->Serve(input, output);
	const std::vector<Json> replies = Lines(output.str());
	ASSERT_EQ(replies.size(), 4u);   // initialize, parse error, tools/list, ping
	EXPECT_EQ(replies[0]["id"], 1);
	EXPECT_EQ(replies[1]["error"]["code"], -32700);
	EXPECT_TRUE(replies[1]["id"].is_null());
	EXPECT_EQ(replies[2]["id"], 2);
	EXPECT_FALSE(replies[2]["result"]["tools"].empty());
	EXPECT_EQ(replies[3]["id"], 3);
}

TEST_F(AgentMcpTest, PipelinedCallsRunInTheOrderTheyWereSent)
{
	std::istringstream input(Json{ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", "packet_get" }, { "arguments", { { "job_kind", "review" } } } } } }.dump() + "\n"
		+ Json{ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/call" }, { "params", { { "name", "job_start" }, { "arguments", { { "kind", "review" } } } } } }.dump() + "\n");
	std::ostringstream output;
	server->Serve(input, output);
	const std::vector<Json> replies = Lines(output.str());
	ASSERT_EQ(replies.size(), 2u);
	EXPECT_EQ(replies[0]["id"], 1);
	EXPECT_FALSE(replies[1]["result"]["isError"].get<bool>()) << replies[1].dump();
	EXPECT_EQ(JobFile(server->JobIds().front(), "job.json")["status"], "Stopped");   // the client's input ended
}

TEST_F(AgentMcpTest, ServeWorksThroughAPipeWithAClientOnAnotherThread)
{
	PipeBuffer pipe;
	std::istream input(&pipe);
	std::ostringstream output;
	std::thread serving([&] { server->Serve(input, output); });
	pipe.Push("{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
	pipe.Push("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"packet_get\",\"arguments\":{}}}");
	pipe.Close();
	serving.join();
	const std::vector<Json> replies = Lines(output.str());
	ASSERT_EQ(replies.size(), 2u);
	std::map<int, Json> byId;
	for (const Json& reply : replies)
		byId[reply["id"]] = reply;
	EXPECT_TRUE(byId.count(1));
	EXPECT_FALSE(byId[2]["result"]["isError"].get<bool>());
}

TEST_F(AgentMcpTest, ACancelledCallGetsNoReplyAndTheServerGoesOn)
{
	const std::string job = StartJob("review");
	PipeBuffer pipe;
	std::istream input(&pipe);
	std::ostringstream output;
	std::thread serving([&] { server->Serve(input, output); });
	pipe.Push(Json{ { "jsonrpc", "2.0" }, { "id", 7 }, { "method", "tools/call" }, { "params", { { "name", "symbol_callers" }, { "arguments", { { "job", job }, { "symbol", "Axis::Home" } } } } } }.dump());
	for (int waited = 0; blockedCalls.load() == 0 && waited < 500; ++waited)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	ASSERT_EQ(blockedCalls.load(), 1);
	pipe.Push(Json{ { "jsonrpc", "2.0" }, { "method", "notifications/cancelled" }, { "params", { { "requestId", 7 }, { "reason", "user" } } } }.dump());
	pipe.Push(Json{ { "jsonrpc", "2.0" }, { "id", 8 }, { "method", "ping" } }.dump());
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	OpenGate();
	pipe.Close();
	serving.join();
	const std::vector<Json> replies = Lines(output.str());
	ASSERT_EQ(replies.size(), 1u) << output.str();
	EXPECT_EQ(replies[0]["id"], 8);
	const std::vector<AgentJobEntry> entries = AgentJobLoadJournal(data, job);
	EXPECT_FALSE(entries.empty());   // the call itself still ran and was journaled
}

TEST_F(AgentMcpTest, ClosingTheInputMidCallStopsTheJobAndKeepsItsPartialResult)
{
	const std::string job = StartJob("task");
	Call("file_write", { { "job", job }, { "path", "src/New.cpp" }, { "content", "int New() { return 1; }\n" } });
	PipeBuffer pipe;
	std::istream input(&pipe);
	std::ostringstream output;
	std::thread serving([&] { server->Serve(input, output); });
	pipe.Push(Json{ { "jsonrpc", "2.0" }, { "id", 9 }, { "method", "tools/call" }, { "params", { { "name", "symbol_callers" }, { "arguments", { { "job", job }, { "symbol", "x" } } } } } }.dump());
	for (int waited = 0; blockedCalls.load() == 0 && waited < 500; ++waited)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	ASSERT_EQ(blockedCalls.load(), 1);
	pipe.Close();   // the client goes away while the call works
	std::thread release([&] { std::this_thread::sleep_for(std::chrono::milliseconds(150)); OpenGate(); });
	serving.join();
	release.join();
	const Json meta = JobFile(job, "job.json");
	EXPECT_EQ(meta["status"], "Stopped");
	EXPECT_NE(meta["end_reason"].get<std::string>().find("client closed"), std::string::npos);
	EXPECT_TRUE(std::filesystem::exists(Worktree(job)) || !meta["branch"].get<std::string>().empty());
	EXPECT_NE(Git({ "branch", "--list", meta["branch"].get<std::string>() }), "");   // the agent branch stays
}

TEST_F(AgentMcpTest, ResourcesListAndReadThePacketOfTheSessionAndOfAJob)
{
	EXPECT_TRUE(Rpc("resources/list")["result"]["resources"].empty());
	const std::string job = StartJob("review");
	const Json listed = Rpc("resources/list")["result"]["resources"];
	std::set<std::string> uris;
	for (const Json& resource : listed)
		uris.insert(resource["uri"]);
	EXPECT_TRUE(uris.count("redsquirrel://packet/current"));
	EXPECT_TRUE(uris.count("redsquirrel://job/" + job + "/packet"));
	const Json read = Rpc("resources/read", { { "uri", "redsquirrel://job/" + job + "/packet" } });
	ASSERT_TRUE(read.contains("result")) << read.dump();
	EXPECT_EQ(read["result"]["contents"][0]["mimeType"], "application/json");
	AgentPacket parsed;
	std::string error;
	EXPECT_TRUE(AgentPacketFromJson(read["result"]["contents"][0]["text"], parsed, error)) << error;
	EXPECT_EQ(parsed.contentId, ReviewPacket().contentId);
}

TEST_F(AgentMcpTest, CopyToAgentLocalAndMcpUseTheSamePacket)
{
	const AgentPacket built = ReviewPacket();
	// Copy to agent: the clipboard text carries the id the packet has.
	std::string body, clipboardId;
	ASSERT_TRUE(SplitContentIdLine(RenderAgentPacketMarkdown(built), body, clipboardId));
	EXPECT_EQ(clipboardId, built.contentId);
	// MCP: packet_get hands out the same packet, and a job started from it keeps the id.
	const std::string job = StartJob("review");
	const Json served = Json::parse(Text(Call("packet_get")));
	EXPECT_EQ(served["content_id"], built.contentId);
	EXPECT_EQ(JobFile(job, "job.json")["packet_id"], built.contentId);
	// Local: the stub executor takes the packet the MCP client got and answers with its id.
	AgentPacket received;
	std::string error;
	ASSERT_TRUE(AgentPacketFromJson(Text(Call("packet_get")), received, error)) << error;
	StubExecutor local;
	const JobHandle handle = local.Submit(received, nullptr);
	ASSERT_TRUE(handle.WaitUntilOver(5000));
	EXPECT_EQ(handle.Result().packetContentId, built.contentId);
	// The result an MCP job ends with has the same id and passes the same intake.
	Call("result_submit", { { "job", job }, { "findings", Json::array({ { { "check", "naming" }, { "path", "src/Axis.cpp" }, { "line", 12 }, { "severity", "warning" }, { "text", "short" } } }) } });
	const Json result = JobFile(job, "result.json");
	EXPECT_EQ(result.dump().find("error"), std::string::npos);
	EXPECT_EQ(AgentJobLoadFindings(data, job).size(), 1u);
}

// A request that throws something the handlers do not know (here the packet source) must be answered, not end the worker thread.
TEST_F(AgentMcpTest, AnUnexpectedThrowInARequestAnswersWithAnInternalErrorAndTheServerGoesOn)
{
	AgentMcpConfig config;
	config.enabled = true;
	config.dataFolder = data;
	config.repoRoot = repo;
	config.packetSource = [](const Json&, AgentPacket&, std::string&) -> bool
	{
		throw std::runtime_error("the index is gone");
	};
	server = std::make_unique<AgentMcpServer>(config);
	const Json reply = Rpc("tools/call", { { "name", "packet_get" }, { "arguments", Json::object() } });
	ASSERT_TRUE(reply.contains("error")) << reply.dump();
	EXPECT_EQ(reply["error"]["code"], -32603);
	EXPECT_NE(reply["error"].value("message", std::string()).find("the index is gone"), std::string::npos);
	EXPECT_EQ(reply["id"], 1);
	EXPECT_TRUE(Rpc("ping", Json::object(), 2).contains("result"));   // the next request is answered as usual
}

TEST(AgentMcpSettingsCard, TheCommandLineIsExactAndQuotedWhereNeeded)
{
	const std::string plain = AgentMcpCommandLine("/opt/rs/RedSquirrelCli", "/work/demo", "/home/me/data");
	EXPECT_EQ(plain, "/opt/rs/RedSquirrelCli --repo /work/demo --data /home/me/data mcp-agent");
	const std::string spaced = AgentMcpCommandLine("C:/Program Files/RedSquirrel/RedSquirrelCli.exe", "D:/My Repos/demo", "C:/Users/me/AppData/RedSquirrel");
	EXPECT_EQ(spaced, "\"C:/Program Files/RedSquirrel/RedSquirrelCli.exe\" --repo \"D:/My Repos/demo\" --data C:/Users/me/AppData/RedSquirrel mcp-agent");
	const Json block = Json::parse(AgentMcpConfigBlock("/opt/rs/RedSquirrelCli", "/work/demo", "/home/me/data"));
	EXPECT_EQ(block["mcpServers"]["redsquirrel-agent"]["command"], "/opt/rs/RedSquirrelCli");
	EXPECT_EQ(block["mcpServers"]["redsquirrel-agent"]["args"], Json::array({ "--repo", "/work/demo", "--data", "/home/me/data", "mcp-agent" }));
}
