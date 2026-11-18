// Each choke point writes exactly one entry (RedSquirrelActionLog.h): the process starter, the ADO reader, WriteFileAtomic, the job
// runner and the Run APACE runner. The clipboard writer's test is in the UI tests (RedSquirrelClipboardQueueTests).

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelAdoWebView2.h"
#include "RedSquirrelApaceRunner.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelTaskHub.h"
#include "RedSquirrelUserData.h"

using namespace redsquirrel;
namespace fs = std::filesystem;

namespace
{
	// Entries go to memory only (no writer): what a choke point records is read back with ActionLogRecent.
	struct ChokePointFixture : ::testing::Test
	{
		bool scriptsWereAllowed = true;

		void SetUp() override
		{
			ActionLogShutdown();
			ActionLogClearMemory();
			scriptsWereAllowed = ScriptsAllowed();
		}

		void TearDown() override
		{
			SetScriptsAllowed(scriptsWereAllowed);
			ActionLogShutdown();
			ActionLogClearMemory();
		}
	};

	fs::path FreshFolder(const std::string& name)
	{
		const fs::path folder = fs::temp_directory_path() / ("redsquirrel_chokepoint_" + name);
		fs::remove_all(folder);
		fs::create_directories(folder);
		return folder;
	}

	std::vector<ActionEntry> OfKind(ActionKind kind)
	{
		std::vector<ActionEntry> found;
		for (const ActionEntry& entry : ActionLogRecent())
			if (entry.kind == kind)
				found.push_back(entry);
		return found;
	}
}

TEST_F(ChokePointFixture, OneProcessIsOneEntryWithProgramArgumentsResultAndDuration)
{
	const ProcessResult result = RunProcess("git", { "--version" }, fs::temp_directory_path());
	ASSERT_TRUE(result.Succeeded());
	const std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].kind, ActionKind::Git);
	EXPECT_EQ(entries[0].target, "git --version");
	EXPECT_EQ(entries[0].result, "exit 0");
	EXPECT_GE(entries[0].durationMillis, 0);
	EXPECT_NE(entries[0].utcMillis, 0);
}

TEST_F(ChokePointFixture, AProgramThatIsNotGitIsAProcessEntryAndAnArgumentSecretIsHidden)
{
	SetScriptsAllowed(true);
	RunProcess("definitely-not-a-program-redsquirrel", { "--header", "Authorization: Bearer abcdef0123456789" }, fs::temp_directory_path());
	const std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].kind, ActionKind::Process);
	EXPECT_EQ(entries[0].target.find("abcdef0123456789"), std::string::npos);
	EXPECT_NE(entries[0].result, "exit 0");   // "not started: ..." on Windows, a shell-less exec failure elsewhere
}

TEST_F(ChokePointFixture, AScriptRefusedWhileScriptsAreOffIsOneRefusedEntry)
{
	SetScriptsAllowed(false);
	const ProcessResult result = RunProcess("powershell", { "-Command", "exit 0" }, fs::temp_directory_path());
	EXPECT_FALSE(result.Succeeded());
	const std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].result.rfind("refused: Scripts are off", 0), 0u);
}

TEST_F(ChokePointFixture, GitFetchIsAGitEntryAndAnOutboundEntryWithTheRemotesHostWithoutCredentials)
{
	const fs::path repository = FreshFolder("fetch");
	ASSERT_TRUE(RunProcess("git", { "init", "-q" }, repository).Succeeded());
	{
		std::ofstream config(repository / ".git" / "config", std::ios::app);
		config << "[remote \"origin\"]\n\turl = https://someone:s3cret-token@redsquirrel-test.invalid/org/project/_git/repo\n";
		config << "[remote \"local\"]\n\turl = ../elsewhere\n";
	}
	ActionLogClearMemory();
	RunProcess("git", { "fetch", "origin" }, repository, {}, std::chrono::seconds(20), { { "GIT_TERMINAL_PROMPT", "0" } });
	const std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 2u);
	ASSERT_EQ(OfKind(ActionKind::Git).size(), 1u);
	const std::vector<ActionEntry> outbound = OfKind(ActionKind::Outbound);
	ASSERT_EQ(outbound.size(), 1u);
	EXPECT_EQ(outbound[0].target, "redsquirrel-test.invalid/org/project/_git/repo");
	EXPECT_EQ(outbound[0].note, "git fetch origin");
	for (const ActionEntry& entry : entries)
	{
		EXPECT_EQ(entry.target.find("s3cret"), std::string::npos);
		EXPECT_EQ(entry.result.find("s3cret"), std::string::npos);
	}

	// A fetch of a local path, and every other git command, is not a network entry.
	ActionLogClearMemory();
	RunProcess("git", { "-C", repository.string(), "fetch", "local" }, repository, {}, std::chrono::seconds(20));
	RunProcess("git", { "status", "--short" }, repository);
	EXPECT_TRUE(OfKind(ActionKind::Outbound).empty());
	EXPECT_EQ(OfKind(ActionKind::Git).size(), 2u);
	fs::remove_all(repository);
}

TEST_F(ChokePointFixture, AWorktreesFetchFindsTheRemoteInTheCommonConfig)
{
	const fs::path main = FreshFolder("worktree_main");
	ASSERT_TRUE(RunProcess("git", { "init", "-q" }, main).Succeeded());
	{
		std::ofstream config(main / ".git" / "config", std::ios::app);
		config << "[remote \"origin\"]\n\turl = git@redsquirrel-test.invalid:org/repo.git\n";
	}
	ASSERT_TRUE(RunProcess("git", { "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "x" }, main).Succeeded());
	const fs::path worktree = main.parent_path() / "redsquirrel_chokepoint_worktree_linked";
	fs::remove_all(worktree);
	ASSERT_TRUE(RunProcess("git", { "worktree", "add", "-q", "--detach", worktree.string() }, main).Succeeded());
	ActionLogClearMemory();
	RunProcess("git", { "fetch" }, worktree, {}, std::chrono::seconds(20), { { "GIT_TERMINAL_PROMPT", "0" } });
	const std::vector<ActionEntry> outbound = OfKind(ActionKind::Outbound);
	ASSERT_EQ(outbound.size(), 1u);
	EXPECT_EQ(outbound[0].target, "redsquirrel-test.invalid/org/repo.git");
	fs::remove_all(worktree);
	fs::remove_all(main);
}

TEST_F(ChokePointFixture, AnAdoReadIsOneEntryWithoutTheQueryAndANavigationIsOneOutboundEntry)
{
	ado::FetchReply reply;
	reply.status = 200;
	ado::RecordFetchAction("https://dev.azure.com/org/project/_apis/git/pullrequests?api-version=7.1&token=abc", reply, ActionClock());
	ado::FetchReply signedOut;
	signedOut.status = 302;
	signedOut.error = ado::ReasonForStatus(302);
	ado::RecordFetchAction("https://dev.azure.com/org/_apis/x", signedOut, ActionClock());
	const std::vector<ActionEntry> reads = OfKind(ActionKind::Ado);
	ASSERT_EQ(reads.size(), 2u);
	EXPECT_EQ(reads[0].target, "dev.azure.com/org/project/_apis/git/pullrequests");
	EXPECT_EQ(reads[0].result, "HTTP 200");
	EXPECT_EQ(reads[1].result.rfind("HTTP 302: signed out", 0), 0u);

	ado::RecordNavigationAction("https://login.microsoftonline.com/common/oauth2?client=1", ado::AllowedNavigation("https://login.microsoftonline.com/common/oauth2?client=1"));
	ado::RecordNavigationAction("https://evil.example/x", ado::AllowedNavigation("https://evil.example/x"));
	const std::vector<ActionEntry> navigations = OfKind(ActionKind::Outbound);
	ASSERT_EQ(navigations.size(), 2u);
	EXPECT_EQ(navigations[0].result, "allowed");
	EXPECT_EQ(navigations[0].target, "login.microsoftonline.com/common/oauth2");
	EXPECT_EQ(navigations[1].result, "refused");
}

TEST_F(ChokePointFixture, OneFileWriteIsOneEntryAndAHousekeepingWriteIsDetail)
{
	const fs::path folder = FreshFolder("files");
	std::string error;
	ASSERT_TRUE(WriteFileAtomic(folder / "report.md", "hello", error, false));
	std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].kind, ActionKind::File);
	EXPECT_EQ(entries[0].target, ToUtf8(folder / "report.md"));
	EXPECT_EQ(entries[0].result, "ok");
	EXPECT_EQ(entries[0].note, "5 bytes");
	EXPECT_EQ(entries[0].level, ActionLevel::Normal);

	ActionLogClearMemory();
	{
		ActionQuietScope housekeeping;
		ASSERT_TRUE(WriteFileAtomic(folder / "cache.json", "{}", error, false));
	}
	entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].level, ActionLevel::Detail);

	// A write that cannot happen is an entry too, with the reason.
	ActionLogClearMemory();
	std::ofstream(folder / "occupied") << "a file where a folder is needed";
	EXPECT_FALSE(WriteFileAtomic(folder / "occupied" / "x.txt", "no", error, false));
	entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].result.rfind("failed:", 0), 0u);
	fs::remove_all(folder);
}

TEST_F(ChokePointFixture, TheLogsOwnFolderIsNotLogged)
{
	const fs::path folder = FreshFolder("ownfolder");
	ActionLogSettings settings;
	settings.folder = folder / "actions";
	ActionLogConfigure(settings);
	ActionLogClearMemory();
	std::string error;
	ASSERT_TRUE(WriteFileAtomic(folder / "actions" / "myruns.json", "{}", error, false));
	ASSERT_TRUE(WriteFileAtomic(folder / "other.txt", "x", error, false));
	const std::vector<ActionEntry> entries = ActionLogRecent();
	ASSERT_EQ(entries.size(), 1u);
	EXPECT_EQ(entries[0].target, ToUtf8(folder / "other.txt"));
	ActionLogShutdown();
	fs::remove_all(folder);
}

TEST_F(ChokePointFixture, OnlyAJobMarkedForTheLogGetsAnEntryAndWhatItStartsCarriesItsSource)
{
	TaskHub hub(TaskHubSettings{});
	std::atomic<int> sourceInsideJob{ -1 };
	hub.Submit("housekeeping", TaskKind::Index, [](TaskContext&) {});
	SubmitOptions options;
	options.logAction = true;
	options.actionSource = ActionSource::Chain;
	hub.Submit("Chain nightly", TaskKind::Flow, [&sourceInsideJob](TaskContext&) { sourceInsideJob = static_cast<int>(CurrentActionSource()); }, options);
	SubmitOptions failing;
	failing.logAction = true;
	hub.Submit("Bench: build and test", TaskKind::Checks, [](TaskContext&) { throw std::runtime_error("boom"); }, failing);
	ASSERT_TRUE(hub.WaitForIdle(10.0));
	const std::vector<ActionEntry> jobs = OfKind(ActionKind::Job);
	ASSERT_EQ(jobs.size(), 2u);   // the housekeeping job left nothing
	EXPECT_EQ(sourceInsideJob.load(), static_cast<int>(ActionSource::Chain));
	for (const ActionEntry& job : jobs)
	{
		if (job.target == "Chain nightly")
		{
			EXPECT_EQ(job.result, "done");
			EXPECT_EQ(job.source, ActionSource::Chain);
			EXPECT_EQ(job.note, "flow");
		}
		else
		{
			EXPECT_EQ(job.target, "Bench: build and test");
			EXPECT_EQ(job.result, "failed: boom");
			EXPECT_EQ(job.source, ActionSource::Person);
		}
	}
}

TEST_F(ChokePointFixture, ARegisteredTaskMarkedForTheLogEndsWithOneEntry)
{
	TaskHub hub(TaskHubSettings{});
	const TaskId plain = hub.Register("Indexing", TaskKind::Index);
	const TaskId chain = hub.Register("Chain review", TaskKind::Flow);
	hub.LogAction(chain, ActionSource::Chain);
	hub.Finish(plain, TaskState::Done, "");
	EXPECT_TRUE(OfKind(ActionKind::Job).empty());
	hub.Finish(chain, TaskState::Cancelled, "");
	const std::vector<ActionEntry> jobs = OfKind(ActionKind::Job);
	ASSERT_EQ(jobs.size(), 1u);
	EXPECT_EQ(jobs[0].target, "Chain review");
	EXPECT_EQ(jobs[0].result, "cancelled");
}

#ifdef REDSQUIRREL_FAKE_APACE
TEST_F(ChokePointFixture, RunApaceLogsTheStartTheStopAndTheExitCode)
{
	const fs::path folder = FreshFolder("apace");
	const fs::path program = folder / "standin.exe";
	fs::copy_file(REDSQUIRREL_FAKE_APACE, program);
#ifdef _WIN32
	_putenv_s("FAKE_APACE_EXIT", "3");
#else
	setenv("FAKE_APACE_EXIT", "3", 1);
#endif
	ApaceRunner runner;
	std::string error;
	ASSERT_TRUE(runner.Run(ToUtf8(program), error)) << error;
	ASSERT_TRUE(runner.WaitUntilDone(std::chrono::seconds(15)));
#ifdef _WIN32
	_putenv_s("FAKE_APACE_EXIT", "");
#else
	unsetenv("FAKE_APACE_EXIT");
#endif
	const std::vector<ActionEntry> apace = OfKind(ActionKind::Apace);
	ASSERT_EQ(apace.size(), 2u);   // start, then how it ended
	EXPECT_EQ(apace[0].result, "start");
	EXPECT_EQ(apace[1].result, "exit 3");
	EXPECT_EQ(apace[1].source, ActionSource::Person);
	EXPECT_EQ(OfKind(ActionKind::Process).size(), 1u);   // the process starter's own entry for the same start
	fs::remove_all(folder);
}

TEST_F(ChokePointFixture, RunApaceRefusalAndStopAreEntriesToo)
{
	const fs::path folder = FreshFolder("apace_stop");
	const fs::path program = folder / "standin.exe";
	fs::copy_file(REDSQUIRREL_FAKE_APACE, program);
	ApaceRunner runner;
	std::string error;
	EXPECT_FALSE(runner.Run(ToUtf8(folder / "notes.txt"), error));
	ASSERT_EQ(OfKind(ActionKind::Apace).size(), 1u);
	EXPECT_EQ(OfKind(ActionKind::Apace)[0].result.rfind("refused:", 0), 0u);
	ActionLogClearMemory();
	ASSERT_TRUE(runner.Run(ToUtf8(program), error)) << error;
	runner.Stop();
	ASSERT_TRUE(runner.WaitUntilDone(std::chrono::seconds(15)));
	const std::vector<ActionEntry> apace = OfKind(ActionKind::Apace);
	ASSERT_EQ(apace.size(), 3u);
	EXPECT_EQ(apace[0].result, "start");
	EXPECT_EQ(apace[1].result, "stop requested");
	EXPECT_EQ(apace[2].result, "stopped");
	fs::remove_all(folder);
}
#endif
