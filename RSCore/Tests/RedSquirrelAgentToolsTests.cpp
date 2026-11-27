#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>

#include "RedSquirrelAgentBranch.h"
#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelMcpServer.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;

namespace
{
	// A real temporary repository with one commit and an agent worktree made the way a Task job makes it, and an "outside" folder next to both.
	class AgentToolsTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / ("redsquirrel_agenttools_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
			std::filesystem::remove_all(folder);
			repo = folder / "repo";
			data = folder / "data";
			outside = folder / "outside";
			std::filesystem::create_directories(repo);
			std::filesystem::create_directories(data);
			std::filesystem::create_directories(outside);
			Git({ "init", "-q", "-b", "main" });
			Git({ "config", "user.name", "Test Person" });
			Git({ "config", "user.email", "person@example.com" });
			Git({ "config", "core.autocrlf", "false" });
			std::filesystem::create_directories(repo / "src");
			std::ofstream(repo / "README.txt", std::ios::binary) << "start\n";
			std::ofstream(repo / "src" / "Axis.cpp", std::ios::binary) << "int Home() { return 0; }\n";
			Git({ "add", "." });
			Git({ "commit", "-q", "-m", "chore: start" });
			record.slug = AgentSlug("Tools job");
			record.id = AgentNewId("tools");
			record.repoRoot = ToUtf8(repo);
			record.totalSteps = 1;
			const AgentOutcome made = AgentCreateWorktree(data, record);
			ASSERT_TRUE(made.ok) << made.problem;
			worktree = FromUtf8(record.worktree);
			before = AgentReadUserState(repo);
			std::ofstream(outside / "secret.txt", std::ios::binary) << "secret\n";
		}

		void TearDown() override
		{
			std::error_code error;
			std::filesystem::remove_all(folder, error);
		}

		std::string Git(const std::vector<std::string>& arguments)
		{
			const AgentGitRun run = AgentGit(repo, arguments);
			EXPECT_TRUE(run.ok) << run.Text();
			return run.output;
		}

		AgentSandbox Box(bool task = true) const
		{
			AgentSandbox box;
			box.root = task ? worktree : repo;
			box.personRepo = repo;
			box.task = task;
			box.baseRev = record.baseCommit;
			return box;
		}

		// The stub backend with a counter on the Azure DevOps comment, so "nothing was sent" can be checked.
		std::unique_ptr<AgentToolSession> Session(bool task = true)
		{
			AgentToolBackend backend = AgentStubToolBackend();
			backend.bodies["ado.comment"] = [this](const AgentToolCall&) -> ToolResult
			{
				++adoSent;
				return { "sent", false };
			};
			auto session = std::make_unique<AgentToolSession>(Box(task), std::move(backend));
			session->SetJournal([this](const AgentToolRecord& entry) { journal.push_back(entry); });
			return session;
		}

		std::string Read(const std::filesystem::path& path)
		{
			std::ifstream in(path, std::ios::binary);
			return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		}

		std::filesystem::path folder, repo, data, outside, worktree;
		AgentJobRecord record;
		AgentUserState before;
		std::vector<AgentToolRecord> journal;
		int adoSent = 0;
	};
}

TEST_F(AgentToolsTest, TheRegistryHasThreeClassesAndNoPushTool)
{
	const AgentToolSpec* search = AgentToolFind("index.search");
	const AgentToolSpec* write = AgentToolFind("file.write");
	const AgentToolSpec* comment = AgentToolFind("ado.comment");
	const AgentToolSpec* targeted = AgentToolFind("tests.targeted");
	ASSERT_TRUE(search && write && comment && targeted);
	EXPECT_EQ(search->cls, AgentToolClass::Read);
	EXPECT_EQ(write->cls, AgentToolClass::Change);
	EXPECT_EQ(comment->cls, AgentToolClass::Approve);
	EXPECT_EQ(targeted->cls, AgentToolClass::Run);
	EXPECT_EQ(AgentToolTier(AgentToolClass::Read), CommandTier::Navigate);
	EXPECT_EQ(AgentToolTier(AgentToolClass::Run), CommandTier::Change);
	EXPECT_EQ(std::string(AgentToolClassName(AgentToolClass::Run)), "run");
	EXPECT_EQ(AgentToolTier(AgentToolClass::Change), CommandTier::Change);
	EXPECT_EQ(AgentToolTier(AgentToolClass::Approve), CommandTier::Approve);
	EXPECT_EQ(std::string(AgentToolClassName(AgentToolClass::Approve)), "approve");
	for (const AgentToolSpec& spec : AgentToolSpecs())
	{
		EXPECT_EQ(spec.name.find("push"), std::string::npos) << spec.name;
		EXPECT_GT(spec.timeLimitMs, 0) << spec.name;
		EXPECT_FALSE(spec.summary.empty()) << spec.name;
	}
	EXPECT_EQ(AgentToolFind("git.push"), nullptr);
	EXPECT_EQ(AgentToolFind("bash"), nullptr);
}

TEST_F(AgentToolsTest, APathInsideTheWorktreeIsAllowedAndWritten)
{
	const auto session = Session();
	const AgentToolResult done = session->Call("file.write", { { "path", "src/ToolsNote.cpp" }, { "content", "int Note() { return 1; }\n" } });
	EXPECT_EQ(done.outcome, AgentToolOutcome::Allowed) << done.reason;
	EXPECT_EQ(Read(worktree / "src" / "ToolsNote.cpp"), "int Note() { return 1; }\n");
	EXPECT_EQ(session->ChangedPaths(), std::vector<std::string>{ "src/ToolsNote.cpp" });
	const AgentToolResult read = session->Call("file.read", { { "path", "src/ToolsNote.cpp" } });
	EXPECT_EQ(read.outcome, AgentToolOutcome::Allowed);
	EXPECT_NE(read.result.content.find("1: int Note()"), std::string::npos);
	const AgentToolResult patched = session->Call("file.patch", { { "path", "src/ToolsNote.cpp" }, { "old", "return 1" }, { "new", "return 2" } });
	EXPECT_EQ(patched.outcome, AgentToolOutcome::Allowed);
	EXPECT_NE(Read(worktree / "src" / "ToolsNote.cpp").find("return 2"), std::string::npos);
	EXPECT_EQ(before, AgentReadUserState(repo));
}

TEST_F(AgentToolsTest, ADotDotEscapeIsRefusedAndNothingIsWritten)
{
	const auto session = Session();
	for (const char* path : { "../escape.txt", "src/../../escape.txt", "src/../../../outside/escape.txt" })
	{
		const AgentToolResult done = session->Call("file.write", { { "path", path }, { "content", "x" } });
		EXPECT_EQ(done.outcome, AgentToolOutcome::Refused) << path;
		EXPECT_EQ(done.reason, "outside the job's worktree") << path;
		EXPECT_TRUE(done.result.isError);
	}
	EXPECT_FALSE(std::filesystem::exists(worktree.parent_path() / "escape.txt"));
	EXPECT_FALSE(std::filesystem::exists(outside / "escape.txt"));
	EXPECT_TRUE(session->ChangedPaths().empty());
	// A ".." that stays inside is fine.
	EXPECT_EQ(session->Call("file.write", { { "path", "src/../docs/a.txt" }, { "content", "x" } }).outcome, AgentToolOutcome::Allowed);
}

TEST_F(AgentToolsTest, ASymlinkPointingOutsideIsRefused)
{
	std::error_code error;
	std::filesystem::create_directory_symlink(outside, worktree / "link", error);
	if (error)
		GTEST_SKIP() << "symlinks are not available here: " << error.message();
	std::filesystem::create_symlink(outside / "secret.txt", worktree / "secret-link.txt", error);
	std::filesystem::create_symlink(outside / "missing.txt", worktree / "dangling.txt", error);
	const auto session = Session();
	EXPECT_EQ(session->Call("file.write", { { "path", "link/new.txt" }, { "content", "x" } }).reason, "outside the job's worktree");
	EXPECT_EQ(session->Call("file.write", { { "path", "dangling.txt" }, { "content", "x" } }).reason, "outside the job's worktree");
	EXPECT_EQ(session->Call("file.read", { { "path", "secret-link.txt" } }).reason, "outside the job's worktree");
	EXPECT_EQ(session->Call("file.read", { { "path", "link/secret.txt" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_FALSE(std::filesystem::exists(outside / "new.txt"));
	EXPECT_FALSE(std::filesystem::exists(outside / "missing.txt"));
	EXPECT_EQ(Read(outside / "secret.txt"), "secret\n");
}

TEST_F(AgentToolsTest, ThePersonsRepoAndAbsolutePathsOutsideAreRefused)
{
	const auto session = Session();
	const std::string inRepo = ToUtf8(repo / "src" / "Axis.cpp");
	const AgentToolResult person = session->Call("file.write", { { "path", inRepo }, { "content", "// changed\n" } });
	EXPECT_EQ(person.outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(person.reason, "outside the job's worktree");
	EXPECT_EQ(Read(repo / "src" / "Axis.cpp"), "int Home() { return 0; }\n");
	EXPECT_EQ(session->Call("file.write", { { "path", ToUtf8(outside / "abs.txt") }, { "content", "x" } }).reason, "outside the job's worktree");
	EXPECT_EQ(session->Call("file.read", { { "path", ToUtf8(outside / "secret.txt") } }).reason, "outside the job's worktree");
	EXPECT_EQ(session->Call("file.write", { { "path", ".git/config" }, { "content", "x" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(before, AgentReadUserState(repo));

	// Even a worktree put inside the person's folder cannot be written: change tools refuse the person's repo as a whole.
	AgentSandbox nested;
	nested.root = repo / "nested";
	nested.personRepo = repo;
	std::filesystem::create_directories(nested.root);
	EXPECT_FALSE(AgentCheckPath(nested, "a.txt", true).ok);
	EXPECT_TRUE(AgentCheckPath(nested, "a.txt", false).ok);
}

TEST_F(AgentToolsTest, GitPushAndRemoteChangesAreRefusedOutright)
{
	const auto session = Session();
	EXPECT_EQ(session->Call("git.push", { { "args", Json::array({ "origin", "HEAD" }) } }).reason, "push is never allowed");
	EXPECT_EQ(session->Call("git.remote", { { "args", Json::array({ "add", "x", "https://example.com/r.git" }) } }).reason, "remote is never allowed");
	EXPECT_EQ(session->Call("git.fetch", Json::object()).reason, "fetch is never allowed");
	EXPECT_EQ(session->Call("git.pull", Json::object()).reason, "pull is never allowed");
	EXPECT_EQ(AgentCheckGit({ "push", "origin" }), "push is never allowed");
	EXPECT_EQ(AgentCheckGit({ "remote", "set-url", "origin", "x" }), "remote is never allowed");
	EXPECT_EQ(AgentCheckGit({ "-C", "..", "log" }), "-C is never allowed");
	EXPECT_EQ(AgentCheckGit({ "--git-dir=../.git", "log" }), "--git-dir is never allowed");
	EXPECT_EQ(AgentCheckGit({ "-c", "remote.origin.url=x", "log" }), "-c is never allowed");
	EXPECT_EQ(AgentCheckGit({ "log", "--output=../x" }), "--output is never allowed");
	EXPECT_EQ(AgentCheckGit({ "merge", "main" }), "merge is never allowed");
	EXPECT_EQ(AgentCheckGit({ "log", "--oneline", "-n", "3" }), "");
	EXPECT_EQ(AgentCheckGit({ "--no-pager", "diff", "HEAD" }), "");
	EXPECT_EQ(AgentCheckGit({ "gc" }), "gc is not allowed in a job");
	for (const AgentToolRecord& entry : journal)
		EXPECT_EQ(entry.outcome, "refused");
	EXPECT_EQ(Git({ "remote" }), "");
	// An unknown tool that is not a git command is only unknown.
	EXPECT_EQ(session->Call("shell", { { "command", "ls" } }).reason, "there is no tool called shell");
}

TEST_F(AgentToolsTest, AReviewJobMayOnlyUseReadTools)
{
	const auto session = Session(false);
	const AgentToolResult write = session->Call("file.write", { { "path", "src/Axis.cpp" }, { "content", "// no\n" } });
	EXPECT_EQ(write.outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(write.reason, "review jobs do not change files");
	EXPECT_EQ(session->Call("git.commit", { { "message", "x" } }).reason, "review jobs do not change files");
	EXPECT_EQ(session->Call("file.patch", { { "path", "src/Axis.cpp" }, { "old", "0" }, { "new", "1" } }).reason, "review jobs do not change files");
	EXPECT_EQ(Read(repo / "src" / "Axis.cpp"), "int Home() { return 0; }\n");
	EXPECT_EQ(session->Call("index.search", { { "query", "Axis" } }).outcome, AgentToolOutcome::Allowed);
	EXPECT_EQ(session->Call("file.read", { { "path", "src/Axis.cpp" } }).outcome, AgentToolOutcome::Allowed);
	EXPECT_EQ(session->Call("tests.run", { { "filter", "x" } }).outcome, AgentToolOutcome::Refused);
	ASSERT_EQ(journal.size(), 6u);
	EXPECT_EQ(journal[0].cls, "change");
	EXPECT_EQ(journal[3].cls, "read");
	EXPECT_EQ(before, AgentReadUserState(repo));
}

TEST_F(AgentToolsTest, AnApproveToolNeedsAConfirmAndDeclineSendsNothing)
{
	const auto session = Session();
	// No Confirm card at all (an MCP host without the app): never approved.
	AgentToolResult waiting = session->Call("ado.comment", { { "text", "hello" } });
	EXPECT_EQ(waiting.outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(waiting.reason, "needs your OK: Post comment to Azure DevOps?");
	EXPECT_EQ(adoSent, 0);

	std::string askedTool, askedQuestion, askedButton;
	bool answer = false;
	session->SetApproval([&](const std::string& tool, const std::string& question, const std::string& accept)
		{
			askedTool = tool;
			askedQuestion = question;
			askedButton = accept;
			return answer;
		});
	const AgentToolResult declined = session->Call("ado.comment", { { "text", "hello" } });
	EXPECT_EQ(declined.outcome, AgentToolOutcome::Declined);
	EXPECT_EQ(declined.reason, "declined by you");
	EXPECT_EQ(adoSent, 0);   // nothing was called
	EXPECT_EQ(askedTool, "ado.comment");
	EXPECT_EQ(askedQuestion, "Post comment to Azure DevOps?");
	EXPECT_EQ(askedButton, "Post comment");

	answer = true;
	const AgentToolResult sent = session->Call("ado.comment", { { "text", "hello" } });
	EXPECT_EQ(sent.outcome, AgentToolOutcome::Allowed);
	EXPECT_EQ(adoSent, 1);
	ASSERT_EQ(journal.size(), 3u);
	EXPECT_EQ(journal[1].outcome, "declined");
	EXPECT_EQ(journal[1].cls, "approve");
}

TEST_F(AgentToolsTest, TargetedTestsAreChosenFromChangedCodeAndItsCallersWithReasons)
{
	TestImpactIndex index;
	index.functionsIn = [](const std::string& file) -> std::vector<std::string>
	{
		if (file == "src/Axis.cpp")
			return { "motion::Axis::Home", "motion::Axis::Move" };
		return {};
	};
	index.callersOf = [](const std::string& function) -> std::vector<TestCaller>
	{
		if (function == "motion::Axis::Home")
			return { { "AxisTest.Home", "tests/AxisTests.cpp" }, { "motion::Cell::Start", "src/Cell.cpp" }, { "motion::Log", "src/Log.cpp" } };
		if (function == "motion::Cell::Start")
			return { { "CellTest.Start", "tests/CellTests.cpp" } };
		return {};
	};
	index.includedBy = [](const std::string& file) -> std::vector<std::string>
	{
		if (file == "src/Axis.h")
			return { "tests/AxisIncludeTests.cpp", "src/Cell.cpp" };
		return {};
	};
	const std::vector<PickedTest> picked = AgentSelectTests({ "src/Axis.cpp", "docs/readme.md", "tests/NewTests.cpp", "src/Axis.cpp" }, index);
	ASSERT_EQ(picked.size(), 4u);
	EXPECT_EQ(picked[0].test, "tests/NewTests.cpp");
	EXPECT_EQ(picked[0].reason, "is part of the change");
	EXPECT_EQ(picked[1].test, "AxisTest.Home");
	EXPECT_EQ(picked[1].reason, "calls changed Home()");
	EXPECT_EQ(picked[2].test, "CellTest.Start");
	EXPECT_EQ(picked[2].reason, "calls Start() which calls changed Home()");
	EXPECT_EQ(picked[3].test, "tests/AxisIncludeTests.cpp");
	EXPECT_EQ(picked[3].reason, "covers Axis.cpp");
	for (const PickedTest& pick : picked)
		EXPECT_FALSE(pick.reason.empty());
	const std::string text = AgentRenderPicked(picked);
	EXPECT_NE(text.find("AxisTest.Home - calls changed Home()\n"), std::string::npos);
	EXPECT_TRUE(AgentLooksLikeTestFile("RSCore/Tests/RedSquirrelAgentTests.cpp"));
	EXPECT_TRUE(AgentLooksLikeTestFile("src/AxisTest.cpp"));
	EXPECT_FALSE(AgentLooksLikeTestFile("src/Contest.cpp"));
	EXPECT_FALSE(AgentLooksLikeTestFile("src/Axis.cpp"));
	EXPECT_TRUE(AgentSelectTests({ "src/Unrelated.cpp" }, index).empty());
}

TEST_F(AgentToolsTest, TheTargetedTestsToolUsesTheChangeOfTheWorktree)
{
	const auto session = Session();
	EXPECT_NE(session->Call("tests.targeted", Json::object()).result.content.find("No changed files"), std::string::npos);
	ASSERT_EQ(session->Call("file.write", { { "path", "src/ToolsNote.cpp" }, { "content", "int Note() { return 1; }\n" } }).outcome, AgentToolOutcome::Allowed);
	const AgentToolResult done = session->Call("tests.targeted", Json::object());
	EXPECT_EQ(done.outcome, AgentToolOutcome::Allowed);
	EXPECT_EQ(done.cls, AgentToolClass::Run);
	const std::vector<PickedTest> picked = session->LastPicked();
	ASSERT_EQ(picked.size(), 3u);
	for (const PickedTest& pick : picked)
		EXPECT_FALSE(pick.reason.empty()) << pick.test;
	EXPECT_EQ(picked[0].test, "ToolsNoteTest.Note");
	EXPECT_EQ(picked[0].reason, "calls changed Note()");
	EXPECT_NE(done.result.content.find("ToolsSummaryTest.Summary - calls Summary() which calls changed Note()"), std::string::npos);
	EXPECT_NE(done.result.content.find("tests/ToolsNoteIncludeTests.cpp - covers ToolsNote.cpp"), std::string::npos);
}

TEST_F(AgentToolsTest, EveryCallIsJournaledWithClassOutcomeAndReason)
{
	const auto session = Session();
	session->Call("index.search", { { "query", "Axis::Home" } });
	session->Call("file.write", { { "path", "src/a.cpp" }, { "content", std::string(500, 'x') } });
	session->Call("file.write", { { "path", "../escape.txt" }, { "content", "x" } });
	session->Call("git.push", Json::object());
	ASSERT_EQ(journal.size(), 4u);
	EXPECT_EQ(journal[0].tool, "index.search");
	EXPECT_EQ(journal[0].cls, "read");
	EXPECT_EQ(journal[0].outcome, "allowed");
	EXPECT_EQ(journal[0].reason, "");
	EXPECT_EQ(journal[1].cls, "change");
	EXPECT_LT(journal[1].inputs.size(), 200u);   // the file's content is cut in the inputs
	EXPECT_EQ(journal[2].outcome, "refused");
	EXPECT_EQ(journal[2].reason, "outside the job's worktree");
	EXPECT_EQ(journal[3].reason, "push is never allowed");
	EXPECT_EQ(session->Calls(), 4);

	// The journal file keeps the three fields and an old row without them still reads.
	AgentJobEntry entry;
	entry.n = 1;
	entry.tool = "file.write";
	entry.cls = "change";
	entry.outcome = "refused";
	entry.reason = "outside the job's worktree";
	const AgentJobEntry back = AgentJobEntryFromJson(AgentJobEntryToJson(entry));
	EXPECT_EQ(back.cls, "change");
	EXPECT_EQ(back.outcome, "refused");
	EXPECT_EQ(back.reason, "outside the job's worktree");
	EXPECT_TRUE(back.IsToolCall());
	AgentJobEntry plain;
	plain.tool = "commit";
	EXPECT_FALSE(AgentJobEntryFromJson(AgentJobEntryToJson(plain)).IsToolCall());
	EXPECT_FALSE(AgentJobEntryToJson(plain).contains("class"));
}

TEST_F(AgentToolsTest, ToolTimeCountsTowardTheJobsMinutesButAConfirmCardDoesNot)
{
	std::atomic<double> seconds{ 1000.0 };
	AgentToolBackend backend = AgentStubToolBackend();
	backend.bodies["index.search"] = [&seconds](const AgentToolCall&) -> ToolResult
	{
		seconds = seconds.load() + 120.0;   // the tool "takes" two minutes
		return { "slow hit", false };
	};
	auto session = std::make_shared<AgentToolSession>(Box(), std::move(backend));

	AgentJobRunSetup setup;
	setup.meta.id = "tools-job-1";
	setup.meta.title = "tools job";
	setup.meta.kind = "task";
	setup.meta.preset = "agent-task-step";
	setup.meta.packetId = "0123456789ab";
	setup.meta.repo = "repo-aabbccdd";
	setup.meta.budget = AgentJobBudget::ForKind("task");
	setup.dataFolder = data;
	setup.script.kind = "task";
	setup.script.toolsJob = true;
	setup.script.stepMillis = 0;
	setup.script.steps = { { "Look", "", "" }, { "Ask", "", "" } };
	setup.clock = [&seconds] { return seconds.load(); };
	auto holder = std::make_shared<std::weak_ptr<AgentJobRun>>();
	setup.doStep = [&, holder](int index, std::string& summary) -> std::string
	{
		const std::shared_ptr<AgentJobRun> run = holder->lock();
		if (!run)
			return "no run";
		session->SetJournal([run, index](const AgentToolRecord& entry)
			{
				run->AddToolEntry(index == 0 ? "Look" : "Ask", entry.tool, entry.cls, entry.outcome, entry.reason, entry.inputs, entry.result, entry.durationMs);
			});
		session->SetApproval([run](const std::string& tool, const std::string& question, const std::string& accept) { return run->AwaitApproval(tool, question, accept); });
		if (index == 0)
		{
			session->Call("index.search", { { "query", "x" } });
			session->Call("file.write", { { "path", "../escape.txt" }, { "content", "x" } });
		}
		else
			session->Call("ado.comment", { { "text", "hi" } });
		summary = "calls made";
		return std::string();
	};
	auto run = std::make_shared<AgentJobRun>(std::move(setup));
	*holder = run;
	std::thread worker([run] { run->Advance(); });

	for (int wait = 0; wait < 400 && !run->Approving().active; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	ASSERT_TRUE(run->Approving().active);
	EXPECT_EQ(run->Approving().question, "Post comment to Azure DevOps?");
	EXPECT_EQ(run->Approving().accept, "Post comment");
	EXPECT_EQ(run->Meta().status, "Waiting for you");
	const double beforeWaiting = run->Meta().budget.minutesUsed;
	EXPECT_GE(beforeWaiting, 2.0);   // the two minutes of the tool call are in
	seconds = seconds.load() + 600.0;   // ten minutes pass on the Confirm card
	EXPECT_DOUBLE_EQ(run->Meta().budget.minutesUsed, beforeWaiting);
	run->AnswerApproval(false);
	worker.join();

	const AgentJobMeta meta = run->Meta();
	EXPECT_EQ(meta.status, "Done");
	EXPECT_LT(meta.budget.minutesUsed, 4.0);
	std::vector<AgentJobEntry> calls;
	for (const AgentJobEntry& entry : run->Journal())
		if (entry.IsToolCall())
			calls.push_back(entry);
	ASSERT_EQ(calls.size(), 3u);
	EXPECT_EQ(calls[0].outcome, "allowed");
	EXPECT_EQ(calls[1].outcome, "refused");
	EXPECT_EQ(calls[2].outcome, "declined");
	EXPECT_EQ(calls[2].reason, "declined by you");
	// Saved: the journal file holds the rows with their fields.
	int saved = 0;
	for (const AgentJobEntry& entry : AgentJobLoadJournal(data, "tools-job-1"))
		saved += entry.IsToolCall() ? 1 : 0;
	EXPECT_EQ(saved, 3);
	EXPECT_EQ(before, AgentReadUserState(repo));
}

TEST_F(AgentToolsTest, TheMcpDoorOffersTheSameToolsByClassAndRunsThemThroughTheSession)
{
	const Json forReview = AgentToolsMcpList(false);
	const Json forTask = AgentToolsMcpList(true);
	const auto has = [](const Json& list, const std::string& name)
	{
		for (const Json& tool : list)
			if (tool["name"] == name)
				return true;
		return false;
	};
	EXPECT_TRUE(has(forReview, "index_search"));
	EXPECT_FALSE(has(forReview, "file_write"));
	EXPECT_FALSE(has(forReview, "git_commit"));
	EXPECT_TRUE(has(forTask, "file_write"));
	EXPECT_TRUE(has(forTask, "ado_comment"));
	EXPECT_FALSE(has(forTask, "git_push"));
	for (const Json& tool : forTask)
		EXPECT_EQ(tool["name"].get<std::string>().find('.'), std::string::npos);

	CommandRegistry commands({ "repo", {} }, nullptr);
	McpServer server(commands);
	std::shared_ptr<AgentToolSession> session = Session();
	server.SetAgentTools(session, true);
	server.Handle({ { "jsonrpc", "2.0" }, { "id", 1 }, { "method", "initialize" }, { "params", { { "clientInfo", { { "name", "claude-code" } } } } } });
	const Json escape = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 2 }, { "method", "tools/call" },
		{ "params", { { "name", "file_write" }, { "arguments", { { "path", "../escape.txt" }, { "content", "x" } } } } } });
	EXPECT_EQ(escape["result"]["isError"], true);
	EXPECT_EQ(escape["result"]["content"][0]["text"], "outside the job's worktree");
	const Json comment = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 3 }, { "method", "tools/call" },
		{ "params", { { "name", "ado_comment" }, { "arguments", { { "text", "hi" } } } } } });
	EXPECT_EQ(comment["result"]["isError"], true);   // no Confirm card behind this door: never approved
	EXPECT_EQ(adoSent, 0);
	const Json written = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 4 }, { "method", "tools/call" },
		{ "params", { { "name", "file_write" }, { "arguments", { { "path", "src/FromMcp.cpp" }, { "content", "int M();\n" } } } } } });
	EXPECT_EQ(written["result"]["isError"], false);
	EXPECT_TRUE(std::filesystem::exists(worktree / "src" / "FromMcp.cpp"));
	EXPECT_EQ(journal.size(), 3u);   // the same journal
	const Json listed = *server.Handle({ { "jsonrpc", "2.0" }, { "id", 5 }, { "method", "tools/list" } });
	EXPECT_TRUE(has(listed["result"]["tools"], "tests_targeted"));
}

TEST_F(AgentToolsTest, ACommitCardComesFromWhatTheToolsWrote)
{
	const auto session = Session();
	session->Call("file.write", { { "path", "src/ToolsNote.cpp" }, { "content", "int Note() { return 1; }\n" } });
	AgentCommitSpec spec;
	spec.subject = "feat(stub): add a tools note";
	spec.why = "scripted";
	const AgentOutcome none = AgentCommitWritten(record, spec, {});
	EXPECT_FALSE(none.ok);
	const AgentOutcome escape = AgentCommitWritten(record, spec, { "../escape.txt" });
	EXPECT_FALSE(escape.ok);
	const AgentOutcome made = AgentCommitWritten(record, spec, session->ChangedPaths());
	ASSERT_TRUE(made.ok) << made.problem;
	ASSERT_EQ(record.commits.size(), 1u);
	EXPECT_EQ(record.commits[0].files, std::vector<std::string>{ "src/ToolsNote.cpp" });
	EXPECT_EQ(AgentReadFacts(record).commitsBeyondBase, 1);
	EXPECT_EQ(before, AgentReadUserState(repo));
}

TEST_F(AgentToolsTest, ToolsThatStartProgramsAreNotClassRead)
{
	for (const char* name : { "build", "tests.run", "tests.targeted", "static.run", "pr.checks" })
	{
		const AgentToolSpec* spec = AgentToolFind(name);
		ASSERT_TRUE(spec) << name;
		EXPECT_EQ(spec->cls, AgentToolClass::Run) << name;
		EXPECT_NE(AgentToolTier(spec->cls), CommandTier::Navigate) << name;
	}
	const Json listed = AgentToolsMcpList(true);
	for (const Json& tool : listed)
	{
		const std::string name = tool.value("name", std::string());
		const AgentToolSpec* spec = AgentToolFromMcpName(name);
		ASSERT_TRUE(spec) << name;
		EXPECT_EQ(tool["annotations"].value("readOnlyHint", false), spec->cls == AgentToolClass::Read) << name;
	}
}

TEST_F(AgentToolsTest, ReadsRefuseGitsOwnFolderAndSecretNamedFiles)
{
	std::filesystem::create_directories(worktree / "src");
	std::ofstream(worktree / ".env", std::ios::binary) << "TOKEN=abc\n";
	std::ofstream(worktree / "src" / "server.pem", std::ios::binary) << "-----BEGIN-----\n";
	const auto session = Session();
	EXPECT_EQ(session->Call("file.read", { { "path", ".git/config" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(session->Call("file.read", { { "path", ".git/config" } }).reason, "git's own folder is not read");
	EXPECT_EQ(session->Call("file.read", { { "path", ".env" } }).reason, "a file that looks like a secret is not read");
	EXPECT_EQ(session->Call("file.read", { { "path", "src/server.pem" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(session->Call("git.show", { { "rev", "HEAD" }, { "path", ".env" } }).outcome, AgentToolOutcome::Refused);
	EXPECT_EQ(session->Call("file.read", { { "path", "src/Axis.cpp" } }).outcome, AgentToolOutcome::Allowed);
}
