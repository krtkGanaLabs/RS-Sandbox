#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelAgentMcpServer.h"
#include "RedSquirrelAgentPacket.h"

using namespace redsquirrel;

namespace
{
	using Json = nlohmann::json;

	AgentPacket Fixture(const std::string& markdown = "# Pull request prompt\n\n## Answer format\n\nList the risks.\n")
	{
		AgentContext context;
		context.title = "Review bugfix/1174-empty";
		context.markdown = markdown;
		context.tokens = 120;
		context.budgetTokens = 6000;
		context.notIncluded = { "callers of Axis::Home (budget)" };
		AgentOrigin origin;
		origin.repository = "demo";
		origin.branch = "bugfix/1174-empty";
		origin.commit = "abc1234";
		origin.base = "main";
		origin.baseSha = "def5678";
		AgentPacket packet = BuildAgentPacket(context, AgentKind::Pr, AgentDepth::Small, origin, "check the empty case");
		packet.findings.push_back({ "f1", "naming", "src/Axis.cpp", 12, "warning", "name is short", "check" });
		FinishAgentPacket(packet);
		return packet;
	}

	// The top-level keys of a JSON object written in the opposite order.
	std::string Reversed(const Json& object)
	{
		std::vector<std::string> pairs;
		for (const auto& [key, value] : object.items())
			pairs.push_back(Json(key).dump() + ":" + value.dump());
		std::reverse(pairs.begin(), pairs.end());
		std::string text = "{";
		for (std::size_t at = 0; at < pairs.size(); ++at)
			text += (at == 0 ? "" : ",") + pairs[at];
		return (text + "}");
	}

	// What matters about a result's shape: counts, status and the job's packet id.
	struct Shape
	{
		std::string status;
		std::string packetId;
		std::size_t findings = 0;
		std::size_t commits = 0;
		std::size_t journal = 0;
		int version = 0;
		bool operator==(const Shape& other) const
		{
			return (status == other.status && packetId == other.packetId && findings == other.findings && commits == other.commits
				&& journal == other.journal && version == other.version);
		}
	};

	Shape ShapeOf(const AgentResult& result)
	{
		return { result.status, result.packetContentId, result.findings.size(), result.commits.size(), result.journal.size(), result.version };
	}

	int Terminals(const std::vector<JobEvent>& events)
	{
		return static_cast<int>(std::count_if(events.begin(), events.end(), [](const JobEvent& event) { return IsTerminal(event.kind); }));
	}
}

TEST(AgentPacket, JsonRoundTripKeepsEveryFieldAndTheVersion)
{
	AgentPacket packet = Fixture();
	packet.story = { 1174, "Empty list", "Active", "text", "accept" };
	packet.files.push_back({ "src/Axis.cpp", "M", 3, 1, { "Axis::Home" }, "@@ -1 +1 @@" });
	packet.commits = { "abc1234 fix(axis): handle empty" };
	packet.rules = "Use descriptive names.";
	FinishAgentPacket(packet);

	AgentPacket read;
	std::string error;
	ASSERT_TRUE(AgentPacketFromJson(AgentPacketToJson(packet).dump(), read, error)) << error;
	EXPECT_EQ(read.version, 1);
	EXPECT_EQ(read.contentId, packet.contentId);
	EXPECT_EQ(read.contentId.size(), 12u);
	EXPECT_EQ(std::string(AgentJobKindName(read.jobKind)), "review");
	EXPECT_EQ(read.story.id, 1174);
	EXPECT_EQ(read.origin.baseCommit, "def5678");
	ASSERT_EQ(read.files.size(), 1u);
	EXPECT_EQ(read.files[0].functions, std::vector<std::string>{ "Axis::Home" });
	EXPECT_EQ(read.findings.size(), 1u);
	EXPECT_EQ(read.notIncluded, packet.notIncluded);
	EXPECT_EQ(read.contextMarkdown, packet.contextMarkdown);
	EXPECT_EQ(AgentPacketToJson(read).dump(), AgentPacketToJson(packet).dump());
}

TEST(AgentPacket, ReaderRefusesAHigherVersionAndIgnoresUnknownFields)
{
	Json json = AgentPacketToJson(Fixture());
	AgentPacket read;
	std::string error;
	json["extra"] = "ignored";
	EXPECT_TRUE(AgentPacketFromJson(json.dump(), read, error)) << error;
	json["version"] = 2;
	EXPECT_FALSE(AgentPacketFromJson(json.dump(), read, error));
	EXPECT_NE(error.find("version 2"), std::string::npos);
	EXPECT_FALSE(AgentPacketFromJson("not json", read, error));
	json = AgentPacketToJson(Fixture());
	json.erase("version");
	EXPECT_FALSE(AgentPacketFromJson(json.dump(), read, error));
}

TEST(AgentPacket, ContentIdIsStableAcrossFieldOrderAndChangesWithContent)
{
	const AgentPacket packet = Fixture();
	const Json json = AgentPacketToJson(packet);
	AgentPacket reordered;
	std::string error;
	ASSERT_TRUE(AgentPacketFromJson(Reversed(json), reordered, error)) << error;
	EXPECT_EQ(reordered.contentId, packet.contentId);

	AgentPacket changedContext = Fixture("# Pull request prompt\n\nsomething else\n");
	EXPECT_NE(changedContext.contentId, packet.contentId);
	AgentPacket changedFinding = packet;
	changedFinding.findings[0].line = 13;
	FinishAgentPacket(changedFinding);
	EXPECT_NE(changedFinding.contentId, packet.contentId);
	AgentPacket changedRules = packet;
	changedRules.rules = "new rule";
	FinishAgentPacket(changedRules);
	EXPECT_NE(changedRules.contentId, packet.contentId);
	EXPECT_EQ(Fixture().contentId, packet.contentId);   // the same inputs, the same id

	Json tampered = json;
	tampered["context"]["markdown"] = "changed after the id was made";
	EXPECT_FALSE(AgentPacketFromJson(tampered.dump(), reordered, error));
	EXPECT_NE(error.find("does not match"), std::string::npos);
}

TEST(AgentPacket, ClipboardTextAndPacketShareTheContentId)
{
	const AgentPacket packet = Fixture();
	const std::string text = RenderAgentPacketMarkdown(packet);
	EXPECT_NE(text.find("Content id: " + packet.contentId), std::string::npos);
	std::string body;
	std::string id;
	ASSERT_TRUE(SplitContentIdLine(text, body, id));
	EXPECT_EQ(id, packet.contentId);
	EXPECT_EQ(body, packet.contextMarkdown);   // the context is unchanged; only the id line is added
	EXPECT_FALSE(SplitContentIdLine("no id here", body, id));

	// The UI rebuilds the packet from the clipboard text's parts; it must get the same id.
	AgentContext context;
	context.title = "Review bugfix/1174-empty";
	context.markdown = body;
	context.tokens = 120;
	context.notIncluded = packet.notIncluded;
	AgentOrigin origin;
	origin.repository = "demo";
	origin.branch = "bugfix/1174-empty";
	origin.commit = "abc1234";
	origin.base = "main";
	origin.baseSha = "def5678";
	AgentPacket rebuilt = BuildAgentPacket(context, AgentKind::Pr, AgentDepth::Small, origin, "check the empty case");
	rebuilt.findings = packet.findings;
	FinishAgentPacket(rebuilt);
	EXPECT_EQ(rebuilt.contentId, id);
}

TEST(AgentPacket, RebuildFromTheCopyKeepsTheClipboardId)
{
	const AgentPacket packet = Fixture();
	const std::string text = RenderAgentPacketMarkdown(packet);
	AgentPacket rebuilt;
	std::string id;
	ASSERT_TRUE(RebuildAgentPacketFromCopy(text, "Review bugfix/1174-empty", "pr", "small", 120, packet.notIncluded, AgentOrigin(), std::string(), rebuilt, id));
	EXPECT_EQ(id, packet.contentId);
	EXPECT_EQ(rebuilt.contextMarkdown, packet.contextMarkdown);
	EXPECT_FALSE(RebuildAgentPacketFromCopy("no id here", "t", "pr", "small", 1, {}, AgentOrigin(), std::string(), rebuilt, id));
}

TEST(AgentPacket, SecretsAreCutBeforeThePacketExists)
{
	AgentPacket packet = Fixture("password = hunter2hunter2\nkey line\n");
	packet.findings[0].text = "token = abcdef1234567890abcdef";
	packet.taskText = "api_key = sk-abcdefghijklmnopqrstuvwxyz012345";
	FinishAgentPacket(packet);
	const std::string json = AgentPacketToJson(packet).dump();
	EXPECT_EQ(json.find("hunter2hunter2"), std::string::npos);
	EXPECT_EQ(json.find("abcdef1234567890abcdef"), std::string::npos);
	EXPECT_EQ(json.find("sk-abcdefghijklmnopqrstuvwxyz012345"), std::string::npos);
}

TEST(AgentExecutor, StubJobGivesTwoFindingsThreeStepsAndOneTerminalEvent)
{
	const AgentPacket packet = Fixture();
	StubExecutor stub;
	std::vector<JobEvent> events;
	const JobHandle job = stub.Submit(packet, [&events](const JobEvent& event) { events.push_back(event); });
	ASSERT_TRUE(job.WaitUntilOver(2000));
	EXPECT_EQ(job.Status(), JobStatus::Done);
	EXPECT_EQ(job.Findings().size(), 2u);
	EXPECT_EQ(job.Findings()[0].text, "Stub finding 1");
	EXPECT_EQ(job.Findings()[1].line, 40);
	EXPECT_EQ(job.Journal().size(), 3u);
	EXPECT_EQ(job.Journal()[0].note, "check passed");
	EXPECT_TRUE(job.Commits().empty());
	EXPECT_EQ(job.PacketContentId(), packet.contentId);
	EXPECT_EQ(Terminals(events), 1);
	EXPECT_EQ(events.back().kind, JobEvent::Kind::Done);
	job.Core()->Emit({ JobEvent::Kind::Failed, 0, "late", Json::object() });   // after the end: dropped
	EXPECT_EQ(Terminals(events), 1);
	EXPECT_EQ(job.Status(), JobStatus::Done);
}

TEST(AgentExecutor, SamePacketThroughStubLocalAndIntakeGivesTheSameResultShape)
{
	const AgentPacket packet = Fixture();

	StubExecutor stub;
	const JobHandle stubJob = stub.Submit(packet, nullptr);
	ASSERT_TRUE(stubJob.WaitUntilOver(2000));
	AgentResult fromStub;
	std::string error;
	ASSERT_TRUE(ParseAgentResult(AgentResultToJson(stubJob.Result()).dump(), packet.contentId, AgentJobKind::Review, fromStub, error)) << error;

	LocalExecutor local;
	const JobHandle localJob = local.Submit(packet, nullptr);
	ASSERT_TRUE(localJob.WaitUntilOver(2000));
	EXPECT_EQ(localJob.Status(), JobStatus::Done);
	AgentResult fromLocal;
	ASSERT_TRUE(ParseAgentResult(AgentResultToJson(localJob.Result()).dump(), packet.contentId, AgentJobKind::Review, fromLocal, error)) << error;
	EXPECT_EQ(fromLocal.packetContentId, fromStub.packetContentId);
	EXPECT_EQ(fromLocal.status, fromStub.status);
	EXPECT_EQ(fromLocal.commits.size(), 0u);
	EXPECT_EQ(fromLocal.findings.size(), packet.findings.size());   // the packet's own findings, then the loop's journal
	EXPECT_EQ(fromLocal.journal.size(), 3u);

	// MCP door: a client reads the packet, answers with the stub's result, the job ends with the same shape.
	McpLoopbackExecutor mcp;
	EXPECT_EQ(mcp.State().kind, ExecutorStateKind::Waiting);
	EXPECT_EQ(mcp.State().reason, "Waiting for a client");
	EXPECT_EQ(mcp.BindLabel(), "127.0.0.1 (loopback)");
	const JobHandle mcpJob = mcp.Submit(packet, nullptr);
	std::string packetText = mcp.PacketGet(error);
	ASSERT_FALSE(packetText.empty()) << error;
	AgentPacket served;
	ASSERT_TRUE(AgentPacketFromJson(packetText, served, error)) << error;
	EXPECT_EQ(served.contentId, packet.contentId);
	ASSERT_TRUE(mcp.ResultSubmit(AgentResultToJson(stubJob.Result()).dump(), error)) << error;
	EXPECT_EQ(mcpJob.Status(), JobStatus::Done);
	EXPECT_EQ(ShapeOf(mcpJob.Result()), ShapeOf(fromStub));
	EXPECT_EQ(mcpJob.Findings().size(), 2u);

	// The rendered text names the same packet each time.
	EXPECT_NE(RenderAgentPacketMarkdown(packet).find(mcpJob.PacketContentId()), std::string::npos);
}

TEST(AgentExecutor, IntakeRefusesAWrongPacketIdCommitsOfAReviewAndBadStatus)
{
	const AgentPacket packet = Fixture();
	AgentResult result;
	result.job = "job-1";
	result.packetContentId = packet.contentId;
	result.status = "done";
	AgentResult read;
	std::string error;
	EXPECT_TRUE(ParseAgentResult(AgentResultToJson(result).dump(), packet.contentId, AgentJobKind::Review, read, error)) << error;

	EXPECT_FALSE(ParseAgentResult(AgentResultToJson(result).dump(), "000000000000", AgentJobKind::Review, read, error));
	result.commits.push_back({ "abc1234", "feat(axis): x" });
	EXPECT_FALSE(ParseAgentResult(AgentResultToJson(result).dump(), packet.contentId, AgentJobKind::Review, read, error));
	EXPECT_NE(error.find("review"), std::string::npos);
	EXPECT_TRUE(ParseAgentResult(AgentResultToJson(result).dump(), packet.contentId, AgentJobKind::Task, read, error)) << error;
	result.commits.clear();
	result.status = "maybe";
	EXPECT_FALSE(ParseAgentResult(AgentResultToJson(result).dump(), packet.contentId, AgentJobKind::Review, read, error));

	result.status = "done";
	result.findings.push_back({ "x", "a.cpp", 1, "warning", "password = hunter2hunter2" });
	ASSERT_TRUE(ParseAgentResult(AgentResultToJson(result).dump(), packet.contentId, AgentJobKind::Review, read, error)) << error;
	EXPECT_EQ(read.findings[0].text.find("hunter2hunter2"), std::string::npos);   // redacted again on intake
}

TEST(AgentExecutor, ApiRefusesWhileOffAndNeverOpensAnything)
{
	const AgentPacket packet = Fixture();
	ApiExecutor api;
	EXPECT_EQ(api.State().kind, ExecutorStateKind::Off);
	EXPECT_EQ(api.State().reason, "API models are off in Settings");
	std::vector<JobEvent> events;
	const JobHandle job = api.Submit(packet, [&events](const JobEvent& event) { events.push_back(event); });
	EXPECT_EQ(job.Status(), JobStatus::Failed);
	EXPECT_EQ(job.Error(), "API models are off in Settings");
	ASSERT_EQ(events.size(), 1u);
	EXPECT_EQ(events[0].kind, JobEvent::Kind::Failed);
	EXPECT_EQ(events[0].data.value("reason", std::string()), "off");
	EXPECT_FALSE(api.UsesNetwork());

	api.SetEnabled(true);   // on: this build still has no provider, and says so
	const JobHandle onJob = api.Submit(packet, nullptr);
	EXPECT_EQ(onJob.Status(), JobStatus::Failed);
	EXPECT_NE(onJob.Error().find("provider"), std::string::npos);
}

TEST(AgentExecutor, McpLoopbackRefusesANonLoopbackBind)
{
	EXPECT_TRUE(McpLoopbackExecutor::IsLoopback("127.0.0.1"));
	EXPECT_TRUE(McpLoopbackExecutor::IsLoopback("127.1.2.3"));
	EXPECT_TRUE(McpLoopbackExecutor::IsLoopback("localhost"));
	EXPECT_TRUE(McpLoopbackExecutor::IsLoopback("::1"));
	for (const char* address : { "0.0.0.0", "192.168.1.5", "10.0.0.1", "", "::", "127.0.0.256", "127.0.0", "127.0.0.1.5", "example.com", "127.0.0.x" })
		EXPECT_FALSE(McpLoopbackExecutor::IsLoopback(address)) << address;

	McpLoopbackExecutor open("0.0.0.0");
	EXPECT_EQ(open.State().kind, ExecutorStateKind::Off);
	const JobHandle job = open.Submit(Fixture(), nullptr);
	EXPECT_EQ(job.Status(), JobStatus::Failed);
	EXPECT_NE(job.Error().find("loopback"), std::string::npos);
	std::string error;
	EXPECT_TRUE(open.PacketGet(error).empty());
}

TEST(AgentExecutor, McpJobRefusesAWrongResultAndCanBeStopped)
{
	const AgentPacket packet = Fixture();
	McpLoopbackExecutor mcp;
	const JobHandle job = mcp.Submit(packet, nullptr);
	std::string error;
	AgentResult wrong;
	wrong.job = job.Id();
	wrong.packetContentId = "ffffffffffff";
	wrong.status = "done";
	EXPECT_FALSE(mcp.ResultSubmit(AgentResultToJson(wrong).dump(), error));
	EXPECT_EQ(job.Status(), JobStatus::Running);   // a refused result leaves the job waiting
	job.Stop();
	EXPECT_EQ(job.Status(), JobStatus::Stopped);
}

TEST(AgentExecutor, AutoModeAndTaskJobsAreRefusedForNow)
{
	AgentPacket packet = Fixture();
	packet.jobMode = "auto";
	StubExecutor stub;
	EXPECT_EQ(stub.Submit(packet, nullptr).Status(), JobStatus::Failed);
	packet = Fixture();
	packet.jobKind = AgentJobKind::Task;
	LocalExecutor local;
	const JobHandle task = local.Submit(packet, nullptr);
	EXPECT_EQ(task.Status(), JobStatus::Failed);
	EXPECT_NE(task.Error().find("worktree"), std::string::npos);
	AgentPacket forged = Fixture();
	forged.taskText = "changed without a new id";
	EXPECT_EQ(stub.Submit(forged, nullptr).Status(), JobStatus::Failed);
}

TEST(AgentExecutor, LocalJobWaitsForAPersonAndStopEndsItOnce)
{
	AgentPacket packet = Fixture();
	packet.taskText = "stub:fail-step-1";
	FinishAgentPacket(packet);
	std::vector<std::thread> threads;
	LocalExecutor local;
	local.SetRunner([&threads](const std::string&, std::function<void(const std::atomic<bool>&)> work)
		{
			threads.emplace_back([work] { const std::atomic<bool> never(false); work(never); });
		});
	std::vector<JobEvent> events;
	std::mutex eventLock;
	const JobHandle job = local.Submit(packet, [&](const JobEvent& event) { std::lock_guard<std::mutex> guard(eventLock); events.push_back(event); });
	for (int wait = 0; wait < 200 && job.Journal().size() < 3; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_EQ(job.Status(), JobStatus::Running);   // the loop asked a person; it waits
	job.Stop();
	EXPECT_TRUE(job.WaitUntilOver(2000));
	for (std::thread& thread : threads)
		thread.join();
	EXPECT_EQ(job.Status(), JobStatus::Stopped);
	std::lock_guard<std::mutex> guard(eventLock);
	EXPECT_EQ(Terminals(events), 1);
}

TEST(AgentPacket, ClipboardTextKeepsTheWholeBodyAndTheIdLineLast)
{
	// A Large copy: a long body with the code section, wrapped by a header and a footer, the page request before the id line.
	std::string body = "# Context for log_softmax\n\n## Contents\n\n- Code (src/ops.cpp:10)\n\n";
	for (int line = 0; line < 5000; ++line)
		body += "code line " + std::to_string(line) + " \xE2\x89\x88 \n";
	const AgentPacket packet = Fixture(body);
	const std::string markdown = RenderAgentPacketMarkdown(packet);
	const auto wrap = [](const std::string& text) { return "HEADER\n\n" + text + "\n\nFOOTER"; };
	const std::string text = AgentClipboardText(markdown, "## What to send back\n\nA page.", wrap);
	EXPECT_NE(text.find("Code (src/ops.cpp:10)"), std::string::npos);
	EXPECT_NE(text.find("code line 4999"), std::string::npos);
	EXPECT_EQ(text.rfind("HEADER", 0), 0u);
	std::string split;
	std::string id;
	ASSERT_TRUE(SplitContentIdLine(text, split, id));
	EXPECT_EQ(id, packet.contentId);   // the id line is still last and still the packet's
	EXPECT_NE(split.find("FOOTER"), std::string::npos);
	EXPECT_EQ(AgentClipboardText(markdown, "", nullptr), markdown);   // no wrapper, no request: the text as it is
}

TEST(AgentPacket, ClipboardTextIsValidUtf8SoItReadsBackEqual)
{
	// A cut inside a character and a Latin-1 byte (both seen in code sections) must not stay in the text.
	const std::string broken = std::string("ok \xE2\x89\x88 ") + "\xE2\x89" + " cut, latin \xB5 end";
	const std::string clean = ToValidUtf8(broken);
	EXPECT_EQ(clean, std::string("ok \xE2\x89\x88 ") + "\xEF\xBF\xBD\xEF\xBF\xBD" + " cut, latin \xEF\xBF\xBD end");
	EXPECT_EQ(ToValidUtf8(clean), clean);   // valid text is left alone
	EXPECT_EQ(ToValidUtf8("plain \xF0\x9F\x99\x82"), "plain \xF0\x9F\x99\x82");
}

// Copy to agent, the local executor and the MCP server: one packet. The MCP door hands out exactly the JSON the packet has, and what comes back from
// it is read by the same reader the other doors use.
TEST(AgentPacket, TheMcpDoorHandsOutTheSamePacketAsCopyToAgentAndLocal)
{
	const AgentPacket built = Fixture();
	AgentMcpConfig config;
	config.enabled = true;
	config.dataFolder = std::filesystem::temp_directory_path() / "redsquirrel_packet_mcp_door";
	config.repoRoot = config.dataFolder / "repo";
	config.packetSource = [&built](const Json&, AgentPacket& packet, std::string&) { packet = built; return true; };
	AgentMcpServer server(config);
	const auto reply = server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "tools/call" }, { "params", { { "name", "packet_get" }, { "arguments", Json::object() } } } });
	ASSERT_TRUE(reply.has_value());
	const std::string text = (*reply)["result"]["content"][0]["text"];
	EXPECT_EQ(Json::parse(text), AgentPacketToJson(built));
	AgentPacket viaMcp;
	std::string error;
	ASSERT_TRUE(AgentPacketFromJson(text, viaMcp, error)) << error;
	std::string body, clipboardId;
	ASSERT_TRUE(SplitContentIdLine(RenderAgentPacketMarkdown(built), body, clipboardId));
	EXPECT_EQ(viaMcp.contentId, clipboardId);
	StubExecutor local;
	const JobHandle handle = local.Submit(viaMcp, nullptr);
	ASSERT_TRUE(handle.WaitUntilOver(5000));
	EXPECT_EQ(handle.Result().packetContentId, clipboardId);
	EXPECT_EQ(AgentPacketToJson(viaMcp), AgentPacketToJson(built));
	std::error_code ignored;
	std::filesystem::remove_all(config.dataFolder, ignored);
}
