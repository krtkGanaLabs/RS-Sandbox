// Failure paths: what the person sees when git, Azure DevOps, the disk or the database misbehave, when a run is cancelled
// half-way, and when a file is huge or binary. Each test asserts the user-facing result (a readable error, no crash, no
// hang) and that the state left behind is still consistent. Runs on Windows and POSIX. Only the tests that put a fake
// "git" script on the PATH, or use RLIMIT_FSIZE as a full disk (which also works as root), are POSIX only.
#include <gtest/gtest.h>

#ifndef _WIN32
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelActivityLog.h"
#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoRecorded.h"
#ifdef REDSQUIRREL_DEMO_DATA
#include "RedSquirrelAdoDemo.h"
#endif
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelAdoSync.h"
#include "RedSquirrelAnalysisRunner.h"
#include "RedSquirrelAppConfigStore.h"
#include "RedSquirrelChangeSet.h"
#include "RedSquirrelFlowGraph.h"
#include "RedSquirrelFlowXml.h"
#include "RedSquirrelGearWalk.h"
#include "RedSquirrelGitCommands.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelGitWorkspace.h"
#include "RedSquirrelIds.h"
#include "RedSquirrelIndexPipeline.h"
#include "RedSquirrelNotes.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelUtf8.h"
#ifdef REDSQUIRREL_FAILURE_DIFF_MODEL
#include "RedSquirrelDiffModel.h"
#endif

using namespace redsquirrel;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace
{
	// Removes a folder, retrying briefly: on Windows a handle that is closing a moment late blocks the delete.
	bool RemoveFolder(const fs::path& folder)
	{
		for (int attempt = 0; attempt < 20; ++attempt)
		{
			std::error_code error;
			fs::remove_all(folder, error);
			if (!error && !fs::exists(folder))
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		return false;
	}

	fs::path FreshFolder(const std::string& name)
	{
		const fs::path base = fs::temp_directory_path() / ("rs_failure_" + name);
		fs::path folder = base;
		// A folder still held by something (an earlier crashed run) is not worth failing for: use a unique sibling.
		for (int attempt = 0; attempt < 100 && !RemoveFolder(folder); ++attempt)
			folder = fs::path(base.string() + "_" + std::to_string(attempt));
		std::error_code error;
		fs::create_directories(folder, error);
		return folder;
	}

	std::string ReadAll(const fs::path& file)
	{
		std::ifstream stream(file, std::ios::binary);
		std::ostringstream text;
		text << stream.rdbuf();
		return text.str();
	}

	void WriteAll(const fs::path& file, const std::string& text)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	double SecondsSince(Clock::time_point start)
	{
		return std::chrono::duration<double>(Clock::now() - start).count();
	}

	// A folder that cannot be written, also for root: its parent is a plain file, so nothing can be created below it.
	fs::path UnwritableFolder(const fs::path& base)
	{
		WriteAll(base / "blocker", "this is a file, not a folder");
		return (base / "blocker" / "below");
	}

#ifndef _WIN32
	// The disk is full: every file may grow to this size and no further (EFBIG, which a program sees like ENOSPC).
	class FullDisk
	{
	public:
		explicit FullDisk(rlim_t bytes)
		{
			std::signal(SIGXFSZ, SIG_IGN);
			getrlimit(RLIMIT_FSIZE, &saved);
			rlimit limit = saved;
			limit.rlim_cur = bytes;
			setrlimit(RLIMIT_FSIZE, &limit);
			active = true;
		}
		void Free()
		{
			if (active)
				setrlimit(RLIMIT_FSIZE, &saved);
			active = false;
		}
		~FullDisk() { Free(); }

	private:
		rlimit saved{};
		bool active = false;
	};

#endif

	// The PATH holds only this folder while it lives.
	class ScopedPath
	{
	public:
		explicit ScopedPath(const fs::path& folder)
		{
			if (const char* old = std::getenv("PATH"))
				previous = old;
			Set(folder.string());
		}
		~ScopedPath() { Set(previous); }

	private:
		static void Set(const std::string& value)
		{
#ifdef _WIN32
			_putenv_s("PATH", value.c_str());
#else
			setenv("PATH", value.c_str(), 1);
#endif
		}
		std::string previous;
	};

#ifndef _WIN32
	void WriteGitScript(const fs::path& folder, const std::string& body)
	{
		fs::create_directories(folder);
		const fs::path script = folder / "git";
		std::ofstream(script, std::ios::binary) << "#!/bin/sh\n" << body << "\n";
		chmod(script.c_str(), 0755);
	}

	const char* const kGitFails = "echo 'fatal: simulated git failure' >&2\nexit 128";
	const char* const kGitGarbage = "printf '\\377\\376garbage\\n\\t\\t\\n   \\n\\000\\001 M\\n'\nexit 0";
#endif

	CommandResult RunGitCommand(const fs::path& root, const std::string& name, const Json& arguments)
	{
		CommandRegistry commands(CommandScope{ "repo", root }, std::make_shared<ActivityLog>(root / "activity"));
		AddGitCommands(commands, root);
		return commands.Run(name, arguments, { "mcp:claude", CommandTier::Navigate, {}, {} });
	}

	bool ReadableError(const std::string& text)
	{
		if (text.empty())
			return false;
		for (const unsigned char character : text)
			if (character < 0x20 && character != '\n' && character != '\t')
				return false;
		return true;
	}

	// ---- git ---------------------------------------------------------------------------------------------------

	class GitFailureTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = FreshFolder(std::string("git_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
			fs::create_directories(folder / "repo");
			tools = folder / "tools";
		}
		void TearDown() override { RemoveFolder(folder); }

		fs::path folder;
		fs::path tools;
	};
}

TEST_F(GitFailureTest, MissingGitIsSaidInTheStatusBranchesAndDiffAndNothingCrashes)
{
	fs::create_directories(tools);   // an empty PATH: no git anywhere
	const ScopedPath path(tools);
	const auto started = Clock::now();

	const GitSnapshot snapshot = GitStatus(folder / "repo").Read();
	EXPECT_FALSE(snapshot.repository);
	EXPECT_NE(snapshot.error.find("git"), std::string::npos) << snapshot.error;
	EXPECT_TRUE(snapshot.error.find("PATH") != std::string::npos || snapshot.error.find("not found") != std::string::npos ||
		snapshot.error.find("could not") != std::string::npos || snapshot.error.find("Could not") != std::string::npos) << snapshot.error;
	EXPECT_TRUE(snapshot.local.empty());
	EXPECT_TRUE(snapshot.remote.empty());

	std::string fetchError;
	EXPECT_FALSE(GitStatus(folder / "repo").Fetch(fetchError));
	EXPECT_TRUE(ReadableError(fetchError));

	const CommandResult status = RunGitCommand(folder / "repo", "git_status", Json::object());
	EXPECT_TRUE(ReadableError(status.error));
	EXPECT_EQ(status.error.find("not a git working tree"), std::string::npos) << "git being absent must not read as 'not a repository': " << status.error;
	EXPECT_NE(status.error.find("git"), std::string::npos) << status.error;
	const CommandResult branches = RunGitCommand(folder / "repo", "list_branches", Json::object());
	EXPECT_TRUE(ReadableError(branches.error));
	EXPECT_NE(branches.error.find("git"), std::string::npos) << branches.error;
	const CommandResult diff = RunGitCommand(folder / "repo", "branch_diff", { { "base", "main" }, { "head", "feature" } });
	EXPECT_TRUE(ReadableError(diff.error));
	const CommandResult file = RunGitCommand(folder / "repo", "branch_file", { { "path", "a.cpp" }, { "ref", "main" } });
	EXPECT_TRUE(ReadableError(file.error));

	const GitWorkspace workspace(folder / "repo");
	EXPECT_FALSE(workspace.IsRepository());
	EXPECT_EQ(workspace.CurrentBranch(), "");
	EXPECT_TRUE(workspace.Uncommitted().empty());
	const AppliedChange applied = GitWorkspace(folder / "repo").Apply("--- a/a.cpp\n+++ b/a.cpp\n@@ -1 +1 @@\n-a\n+b\n");
	EXPECT_TRUE(ReadableError(applied.error));
	EXPECT_EQ(PreferRemoteBranch(folder / "repo", "feature"), "feature");   // falls back to the name itself

	Database database(folder / "change.db");
	const ChangeSet changes = BuildChangeSet(database, "repo-id", folder / "repo", "main", "HEAD");
	EXPECT_TRUE(ReadableError(changes.error)) << "a change set without git says why";
	EXPECT_TRUE(changes.symbols.empty());
	EXPECT_LT(SecondsSince(started), 10.0);
}

TEST_F(GitFailureTest, AGitPointingNowhereIsTheSameAsMissing)
{
	const ScopedPath path(folder / "no-such-folder");   // PATH names a folder that does not exist
	const GitSnapshot snapshot = GitStatus(folder / "repo").Read();
	EXPECT_FALSE(snapshot.repository);
	EXPECT_TRUE(ReadableError(snapshot.error));
	const CommandResult branches = RunGitCommand(folder / "repo", "list_branches", Json::object());
	EXPECT_TRUE(ReadableError(branches.error));
}

#ifndef _WIN32
TEST_F(GitFailureTest, GitExitingWithAnErrorGivesItsMessageToStatusBranchesLogAndDiff)
{
	WriteGitScript(tools, kGitFails);
	const ScopedPath path(tools);
	const auto started = Clock::now();

	const GitSnapshot snapshot = GitStatus(folder / "repo").Read();
	EXPECT_FALSE(snapshot.repository);
	EXPECT_TRUE(ReadableError(snapshot.error));
	EXPECT_EQ(snapshot.uncommitted, 0);
	EXPECT_TRUE(snapshot.local.empty());

	std::string fetchError;
	EXPECT_FALSE(GitStatus(folder / "repo").Fetch(fetchError));
	EXPECT_NE(fetchError.find("simulated git failure"), std::string::npos) << fetchError;

	const CommandResult status = RunGitCommand(folder / "repo", "git_status", Json::object());
	EXPECT_TRUE(ReadableError(status.error));
	const CommandResult branches = RunGitCommand(folder / "repo", "list_branches", Json::object());
	EXPECT_NE(branches.error.find("simulated git failure"), std::string::npos) << branches.error;
	const CommandResult diff = RunGitCommand(folder / "repo", "branch_diff", { { "base", "main" }, { "head", "feature" } });
	EXPECT_NE(diff.error.find("simulated git failure"), std::string::npos) << diff.error;
	const CommandResult grep = RunGitCommand(folder / "repo", "branch_grep", { { "pattern", "x" }, { "ref", "main" } });
	EXPECT_NE(grep.error.find("simulated git failure"), std::string::npos) << grep.error;

	GitWorkspace workspace(folder / "repo");
	EXPECT_EQ(workspace.CurrentBranch(), "");
	EXPECT_TRUE(workspace.Uncommitted().empty());
	EXPECT_FALSE(workspace.Undo().error.empty());

	Database database(folder / "change.db");
	const ChangeSet changes = BuildChangeSet(database, "repo-id", folder / "repo", "main", "HEAD");
	EXPECT_TRUE(ReadableError(changes.error));
	EXPECT_LT(SecondsSince(started), 10.0);
}

TEST_F(GitFailureTest, GarbageFromGitIsReadAsFarAsItMakesSenseAndNeverCrashes)
{
	WriteGitScript(tools, kGitGarbage);
	const ScopedPath path(tools);
	const auto started = Clock::now();

	const GitSnapshot snapshot = GitStatus(folder / "repo").Read();
	for (const GitBranch& branch : snapshot.local)
		EXPECT_FALSE(branch.name.empty());
	for (const GitBranch& branch : snapshot.remote)
		EXPECT_FALSE(branch.name.empty());
	EXPECT_GE(snapshot.uncommitted, 0);
	EXPECT_GE(snapshot.aheadOfBase, 0);
	EXPECT_GE(snapshot.behindBase, 0);

	const GitWorkspace workspace(folder / "repo");
	EXPECT_FALSE(workspace.IsRepository());   // the answer is not "true"
	for (const std::string& file : workspace.Uncommitted())
		EXPECT_FALSE(file.empty());

	// Whatever the commands return must still be something the app can write out as JSON (the MCP reply, the activity log).
	for (const std::string& name : { "git_status", "list_branches" })
	{
		const CommandResult result = RunGitCommand(folder / "repo", name, Json::object());
		EXPECT_NO_THROW({ (void)result.data.dump(); }) << name;
		EXPECT_NO_THROW({ (void)Json(result.text).dump(); }) << name;
		EXPECT_NO_THROW({ (void)Json(result.error).dump(); }) << name;
	}
	const CommandResult diff = RunGitCommand(folder / "repo", "branch_diff", { { "base", "main" }, { "head", "feature" } });
	EXPECT_NO_THROW({ (void)Json(diff.text).dump(); });

	Database database(folder / "change.db");
	EXPECT_NO_THROW(BuildChangeSet(database, "repo-id", folder / "repo", "main", "HEAD"));
	EXPECT_LT(SecondsSince(started), 10.0);
}

#endif   // not _WIN32: the fake-git tests

TEST(FailureGit, OutputThatIsNotUtf8IsCleanedBeforeItIsPutInAReply)
{
	const std::string raw = std::string("\xff\xfe""garbage \xc3\x28 ok \xe2\x82\xac\n") + std::string("\0x", 2);
	EXPECT_THROW((void)Json(raw).dump(), std::exception);   // what the replies would hit without the cleaning
	const std::string clean = ValidUtf8(raw);
	EXPECT_NO_THROW((void)Json(clean).dump());
	EXPECT_NE(clean.find("ok"), std::string::npos);
	EXPECT_NE(clean.find("\xe2\x82\xac"), std::string::npos);   // valid text is kept
}

#ifdef REDSQUIRREL_DEMO_DATA   // the recorded replies of the demo world
// ---- Azure DevOps ----------------------------------------------------------------------------------------------

namespace
{
	using namespace redsquirrel::ado;

	const fs::path kWorldFolder = REDSQUIRREL_WORLD_ADO;

	AdoFetch Replying(int status, std::string body, std::string error = {})
	{
		return [=](const std::string&) { return FetchReply{ status, body, error }; };
	}

	// Calls the reader, tallying how many came; after `limit` of them the answer is `then`.
	AdoFetch SlowOrCutOff(std::atomic<int>& calls, int limit, std::chrono::milliseconds delay, const AdoFetch& real, const FetchReply& then)
	{
		return [&calls, limit, delay, real, then](const std::string& url)
		{
			std::this_thread::sleep_for(delay);
			return (calls++ < limit ? real(url) : then);
		};
	}

	const std::vector<std::string> kBadBodies = {
		"", "not json at all", "{", "[", "[1,2,3]", "null", "\"text\"", "{\"value\":\"x\"}", "{\"value\":[1,\"a\",null]}",
		"{\"value\":[{\"id\":\"seven\",\"title\":5,\"reviewers\":\"none\"}]}", "<html><body>502 Bad Gateway</body></html>",
		std::string("\xff\xfe\x00\x01{", 5), std::string(1 << 18, '['), "{\"value\":[" + std::string(1000, '{') };
}

TEST(FailureAdo, OfflineAndTimedOutReadsKeepTheLastCopyAndSayWhy)
{
	const AdoTarget target = DemoTarget();
	const AdoSnapshot good = SyncOnce(target, {}, RecordedFetch(kWorldFolder), {});
	ASSERT_TRUE(good.error.empty()) << good.error;
	ASSERT_FALSE(good.pullRequests.empty());

	const std::vector<std::pair<std::string, FetchReply>> failures = {
		{ "offline", { 0, "", "could not reach dev.azure.com (offline)" } },
		{ "timed out", { 0, "", "request timed out after 30 s" } },
		{ "sign-in lost", { 401, "<html>Sign in</html>", "" } },
		{ "forbidden", { 403, "{\"message\":\"no access\"}", "" } },
		{ "throttled", { 429, "", "" } },
		{ "server error", { 503, "<html>Service Unavailable</html>", "" } },
	};
	for (const auto& [name, reply] : failures)
	{
		const auto started = Clock::now();
		const AdoSnapshot kept = SyncOnce(target, {}, Replying(reply.status, reply.body, reply.error), good);
		EXPECT_TRUE(ReadableError(kept.error)) << name;
		EXPECT_EQ(kept.fetchedAt, good.fetchedAt) << name << ": the copy must stay the last complete one";
		EXPECT_EQ(kept.pullRequests.size(), good.pullRequests.size()) << name;
		EXPECT_EQ(kept.workItems.size(), good.workItems.size()) << name;
		EXPECT_EQ(kept.signedInAs, good.signedInAs) << name;
		EXPECT_LT(SecondsSince(started), 2.0) << name;

		const AdoSnapshot fresh = SyncOnce(target, {}, Replying(reply.status, reply.body, reply.error), {});   // never synced: nothing, plainly
		EXPECT_TRUE(ReadableError(fresh.error)) << name;
		EXPECT_TRUE(fresh.pullRequests.empty()) << name;
		EXPECT_EQ(fresh.fetchedAt, 0) << name;

		const MergeView view = LoadMergeView(target, "story/2104-shortest-path", 0, Replying(reply.status, reply.body, reply.error));
		EXPECT_TRUE(ReadableError(view.error)) << name << ": the PR panel says why it has no pull request";
	}
	EXPECT_TRUE(ReadableError(SyncOnce({}, {}, Replying(200, "{}"), good).error));   // no ADO target at all
	EXPECT_TRUE(ReadableError(SyncOnce(target, {}, nullptr, good).error));            // no reader built in
}

TEST(FailureAdo, BadJsonIsAnErrorForEveryParserAndForTheSyncNeverACrash)
{
	const AdoTarget target = DemoTarget();
	const AdoSnapshot good = SyncOnce(target, {}, RecordedFetch(kWorldFolder), {});
	ASSERT_TRUE(good.error.empty()) << good.error;
	for (const std::string& body : kBadBodies)
	{
		const std::string label = body.substr(0, 20);
		std::string error;
		EXPECT_NO_THROW({
			(void)ParsePullRequests(body, error);
			(void)ParseThreads(body, error);
			(void)ParsePolicies(body, error);
			(void)ParseWorkItemIds(body, error);
			(void)ParseWorkItems(body, error);
			(void)ParseWorkItemComments(body, error);
			(void)ParseSignedInName(body, error);
			(void)ParseBoardColumns(body, error);
			(void)ParseBacklogIds(body, error);
		}) << label;
		AdoSnapshot ignored;
		EXPECT_NO_THROW({ (void)SnapshotFromJson(body, ignored); }) << label;

		const auto started = Clock::now();
		AdoSnapshot kept;
		EXPECT_NO_THROW({ kept = SyncOnce(target, {}, Replying(200, body), good); }) << label;
		EXPECT_EQ(kept.pullRequests.size(), good.pullRequests.size()) << label << ": a bad reply must not wipe the copy";
		EXPECT_EQ(kept.fetchedAt, good.fetchedAt) << label;
		EXPECT_LT(SecondsSince(started), 5.0) << label;
	}
	for (const std::string& body : { std::string(""), std::string("not json at all"), std::string("{"), std::string("<html>502</html>") })
	{
		std::string error;
		(void)ParsePullRequests(body, error);
		EXPECT_TRUE(ReadableError(error)) << "pull request list: " << body;
		error.clear();
		(void)ParseWorkItems(body, error);
		EXPECT_TRUE(ReadableError(error)) << "work items: " << body;
		const AdoSnapshot kept = SyncOnce(target, {}, Replying(200, body), good);
		EXPECT_TRUE(ReadableError(kept.error)) << "sync: " << body;
	}
}

TEST(FailureAdo, AWorkItemReplyThatIsCutOffHalfWayKeepsThePullRequestsOfTheLastCopy)
{
	const AdoTarget target = DemoTarget();
	const AdoSnapshot good = SyncOnce(target, {}, RecordedFetch(kWorldFolder), {});
	ASSERT_TRUE(good.error.empty());
	// The reader works for the first calls, then the network drops: the copy is not half new, half old.
	for (const int limit : { 1, 2, 5, 12, 20 })
	{
		std::atomic<int> calls{ 0 };
		const AdoSnapshot kept = SyncOnce(target, {}, SlowOrCutOff(calls, limit, std::chrono::milliseconds(0), RecordedFetch(kWorldFolder),
			{ 0, "", "connection reset" }), good);
		EXPECT_TRUE(ReadableError(kept.error)) << limit;
		EXPECT_EQ(kept.fetchedAt, good.fetchedAt) << limit;
		EXPECT_EQ(kept.pullRequests.size(), good.pullRequests.size()) << limit;
		EXPECT_EQ(kept.workItems.size(), good.workItems.size()) << limit;
	}
}

#endif

namespace
{
	class FailureCoreTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = FreshFolder(std::string("core_") + ::testing::UnitTest::GetInstance()->current_test_info()->name());
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			settings.index.parseThreads = 2;
			RSCore::Instance().Start(settings);
		}
		void TearDown() override
		{
			if (RSCore::Instance().IsRunning())
				RSCore::Instance().Stop();
			RemoveFolder(folder);
		}

		fs::path folder;
	};
}

#ifdef REDSQUIRREL_DEMO_DATA
TEST_F(FailureCoreTest, TheSyncThreadSurvivesOfflineAndBadRepliesAndShowsTheReason)
{
	Database& database = RSCore::Instance().GetDatabase();
	ado::AdoStore store(database);
	const std::string repoId = RSCore::Instance().Repositories().Upsert("ado-demo", "/tmp/ado-demo").id;   // the copy belongs to a repository
	const AdoSnapshot good = SyncOnce(DemoTarget(), {}, RecordedFetch(kWorldFolder), {});
	store.Save(repoId, good);

	struct Case { const char* name; AdoFetch fetch; };
	const Case cases[] = {
		{ "offline", Replying(0, "", "could not reach dev.azure.com (offline)") },
		{ "bad json", Replying(200, "{ this is not json") },
		{ "timeout", Replying(0, "", "request timed out") },
	};
	for (const Case& item : cases)
	{
		AdoSyncSetup setup;
		setup.repositoryId = repoId;
		setup.target = DemoTarget();
		setup.fetch = item.fetch;
		AdoSync sync(store, setup, AdoSyncMode::Manual);
		sync.RefreshOnce();
		const auto started = Clock::now();
		while (SecondsSince(started) < 5.0 && (sync.Status().triedAt == good.triedAt || sync.Status().syncing))
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		const AdoSyncStatus status = sync.Status();
		EXPECT_TRUE(ReadableError(status.error)) << item.name;
		EXPECT_EQ(status.fetchedAt, good.fetchedAt) << item.name;
		EXPECT_EQ(sync.Snapshot()->pullRequests.size(), good.pullRequests.size()) << item.name;
		const auto stored = store.Load(repoId);   // what a restart would show offline
		ASSERT_TRUE(stored.has_value()) << item.name;
		EXPECT_EQ(stored->pullRequests.size(), good.pullRequests.size()) << item.name;
		EXPECT_EQ(stored->fetchedAt, good.fetchedAt) << item.name;
	}
}

#endif

// ---- damaged and read-only databases ---------------------------------------------------------------------------

namespace
{
	void ExpectCoreStartsOrSaysWhy(const fs::path& databaseFile, const std::string& label)
	{
		CoreSettings settings;
		settings.storage.databaseFile = databaseFile;
		RSCore& core = RSCore::Instance();
		bool started = false;
		std::string message;
		try
		{
			core.Start(settings);
			started = true;
		}
		catch (const std::exception& problem)
		{
			message = problem.what();
		}
		if (started)
		{
			// A fresh database in place of the damaged one: usable.
			EXPECT_NO_THROW({ (void)core.Repositories().List(); }) << label;
			EXPECT_NO_THROW({ (void)core.Repositories().Upsert("x", "/tmp/x"); }) << label;
			core.Stop();
		}
		else
		{
			EXPECT_TRUE(ReadableError(message)) << label;
			EXPECT_NE(message.find(databaseFile.filename().string()), std::string::npos) << label << ": the message names the file: " << message;
			EXPECT_FALSE(core.IsRunning()) << label << ": a failed start leaves the core stopped";
		}
	}
}

TEST(FailureDatabase, ADamagedFileOpensFreshOrSaysClearlyAndNeverLeavesTheCoreHalfStarted)
{
	const fs::path folder = FreshFolder("damaged_db");
	const fs::path good = folder / "good.db";
	{
		CoreSettings settings;
		settings.storage.databaseFile = good;
		RSCore::Instance().Start(settings);
		RSCore::Instance().Repositories().Upsert("kept", "/tmp/kept");
		RSCore::Instance().Stop();
	}
	const std::string bytes = ReadAll(good);
	ASSERT_GT(bytes.size(), 8192u);

	std::mt19937 random(42);
	std::string noise(20000, '\0');
	for (char& character : noise)
		character = static_cast<char>(random() & 0xff);
	std::string cutHeader = bytes.substr(0, 100);
	std::string cutHalf = bytes.substr(0, bytes.size() / 2);
	std::string cutPage = bytes.substr(0, 4096 + 7);
	std::string zeroed = bytes;
	std::fill(zeroed.begin() + 4096, zeroed.end(), '\0');
	std::string textFile = "This was a notes file, not a database.\n";

	int index = 0;
	for (const std::string* content : { &noise, &cutHeader, &cutHalf, &cutPage, &zeroed, &textFile })
	{
		const fs::path damaged = folder / ("damaged" + std::to_string(++index) + ".db");
		WriteAll(damaged, *content);
		ExpectCoreStartsOrSaysWhy(damaged, "case " + std::to_string(index));
	}
	// After all that the core still starts on a good file.
	ExpectCoreStartsOrSaysWhy(good, "good");
	RemoveFolder(folder);
}

TEST(FailureDatabase, ADatabaseThatCannotBeWrittenRefusesWritesClearlyAndStillReads)
{
	const fs::path folder = FreshFolder("readonly_db");
	const fs::path file = folder / "ro.db";
	{
		Connection writable(file);
		writable.Execute("CREATE TABLE t(a TEXT); INSERT INTO t VALUES ('one');");
	}
	{
	Connection readOnly(file, true);
	Statement select = readOnly.Prepare("SELECT a FROM t");
	ASSERT_TRUE(select.Step());
	EXPECT_EQ(select.Text(0), "one");
	std::string message;
	try
	{
		readOnly.Execute("INSERT INTO t VALUES ('two')");
	}
	catch (const DatabaseError& problem)
	{
		message = problem.what();
	}
	EXPECT_TRUE(ReadableError(message));
	EXPECT_NE(message.find("readonly"), std::string::npos) << message;
	EXPECT_THROW(Connection(folder / "missing.db", true), DatabaseError);
	EXPECT_FALSE(fs::exists(folder / "missing.db"));   // read-only never creates
	EXPECT_THROW(Transaction transaction(readOnly), DatabaseError);   // a write transaction is refused at its start
	EXPECT_THROW(readOnly.Execute("DELETE FROM t"), DatabaseError);
	Statement again = readOnly.Prepare("SELECT COUNT(*) FROM t");
	ASSERT_TRUE(again.Step());
	EXPECT_EQ(again.Int(0), 1);
	}   // statements and connection close before the folder goes (an open file cannot be deleted on Windows)
	RemoveFolder(folder);
}

#ifndef _WIN32
TEST(FailureDatabase, AFileTheProcessMayOnlyReadStartsOrSaysSo)
{
	if (geteuid() == 0)
		GTEST_SKIP() << "file permissions do not bind root; the read-only connection test above covers this";
	const fs::path folder = FreshFolder("chmod_db");
	const fs::path file = folder / "locked.db";
	{
		CoreSettings settings;
		settings.storage.databaseFile = file;
		RSCore::Instance().Start(settings);
		RSCore::Instance().Stop();
	}
	chmod(file.c_str(), 0444);
	chmod(folder.c_str(), 0555);
	ExpectCoreStartsOrSaysWhy(file, "read-only file");
	chmod(folder.c_str(), 0755);
	RemoveFolder(folder);
}

#endif

#ifndef _WIN32
TEST_F(FailureCoreTest, SettingsOnAFullDiskStayInMemoryTheFailureIsReportedAndTheNextSaveWorks)
{
	AppConfigStore config(RSCore::Instance().GetDatabase());
	config.Set("before", "kept");
	ASSERT_TRUE(config.Flush());
	const auto size = fs::file_size(folder / "app.db");   // the settings are in the app file
	FullDisk disk(static_cast<rlim_t>(size));   // the database cannot grow, and nor can its log
	for (int index = 0; index < 200; ++index)
		config.Set("key" + std::to_string(index), std::string(500, 'x'));
	const auto started = Clock::now();
	const bool flushed = config.Flush();
	EXPECT_LT(SecondsSince(started), 15.0);
	EXPECT_FALSE(flushed) << "a setting that could not be written is not reported as saved";
	ASSERT_TRUE(config.Get("key7").has_value());   // the app keeps working with what it has
	EXPECT_EQ(*config.Get("key7"), std::string(500, 'x'));
	EXPECT_EQ(config.Get("before").value_or(""), "kept");
	disk.Free();
	config.Set("after", "again");
	EXPECT_TRUE(config.Flush());
	EXPECT_EQ(config.Get("after").value_or(""), "again");
	EXPECT_EQ(config.Get("before").value_or(""), "kept");
}

// ---- unwritable folders and full disks for files ---------------------------------------------------------------

TEST(FailureFiles, SettingsFilesInAnUnwritableFolderReportFailureAndKeepWhatTheyHave)
{
	const fs::path base = FreshFolder("settings_files");
	UserDataStore store;
	store.Open(UnwritableFolder(base));
	store.SetValue("settings", "settings", Json{ { "theme", "dark" } });
	EXPECT_TRUE(store.Dirty());
	EXPECT_FALSE(store.SaveAll());
	EXPECT_TRUE(store.Dirty()) << "an unsaved change stays marked for the next try";
	EXPECT_EQ(store.Value("settings", "settings")["theme"], "dark");
	std::string error;
	EXPECT_FALSE(WriteFileAtomic(base / "blocker" / "x.json", "{}", error));
	EXPECT_TRUE(ReadableError(error));
	EXPECT_NE(error.find("x.json"), std::string::npos) << error;

	// The same folder, made writable again, saves what was kept.
	fs::remove(base / "blocker");
	EXPECT_TRUE(store.SaveAll());
	EXPECT_FALSE(store.Dirty());
	RemoveFolder(base);
}

#endif

#ifndef _WIN32
TEST(FailureFiles, AFullDiskNeverReplacesAGoodFileWithAHalfFile)
{
	const fs::path folder = FreshFolder("full_disk_files");
	const std::string original = "{\"settings\":{\"theme\":\"light\"}}";
	WriteAll(folder / "settings.json", original);
	{
		FullDisk disk(100);
		std::string error;
		const bool written = WriteFileAtomic(folder / "settings.json", "{\"settings\":{\"pad\":\"" + std::string(4000, 'x') + "\"}}", error);
		EXPECT_FALSE(written);
		EXPECT_TRUE(ReadableError(error));
	}
	EXPECT_EQ(ReadAll(folder / "settings.json"), original);
	for (const auto& entry : fs::directory_iterator(folder))
		EXPECT_NE(entry.path().extension(), ".tmp") << "a failed write leaves no temporary file: " << entry.path();
	RemoveFolder(folder);
}

#endif

// A file rewritten after every step (an agent job's journal) is written without the flush; the swap stays whole.
TEST(FailureFiles, WriteWithoutFlushStillReplacesTheFileWhole)
{
	const fs::path folder = FreshFolder("write_no_flush");
	WriteAll(folder / "journal.json", "{\"entries\":[]}");
	std::string error;
	EXPECT_TRUE(WriteFileAtomic(folder / "journal.json", "{\"entries\":[1]}", error, false, false)) << error;
	EXPECT_EQ(ReadAll(folder / "journal.json"), "{\"entries\":[1]}");
	for (const auto& entry : fs::directory_iterator(folder))
		EXPECT_NE(entry.path().extension(), ".tmp") << entry.path();
	RemoveFolder(folder);
}

TEST(FailureFiles, NotesInAnUnwritableFolderFailPlainlyAndAFullDiskKeepsTheOldNote)
{
	const fs::path base = FreshFolder("notes");
	NoteStore blocked(UnwritableFolder(base));
	EXPECT_EQ(blocked.Save("saved", "# Title\nbody\n"), "");
	EXPECT_TRUE(blocked.List().empty());
	EXPECT_FALSE(blocked.Update("no-such", "# New\n"));

	NoteStore notes(base / "notes");
	const std::string id = notes.Save("saved", "# Axis notes\nThe axis homes first.\n");
	ASSERT_FALSE(id.empty());
	const std::string before = notes.Read(id);
	ASSERT_NE(before.find("homes first"), std::string::npos);
#ifndef _WIN32
	{
		FullDisk disk(120);
		EXPECT_FALSE(notes.Update(id, "# Axis notes\n" + std::string(20000, 'y')));   // reported, not "ok"
		EXPECT_EQ(notes.Save("saved", "# Second\n" + std::string(20000, 'z')), "");
	}
#endif
	EXPECT_EQ(notes.Read(id), before) << "the failed update must not damage the note";
	ASSERT_EQ(notes.List().size(), 1u) << "the failed save left no half note";
	EXPECT_EQ(notes.List().front().id, id);
	RemoveFolder(base);
}

TEST(FailureFiles, FlowFilesInAnUnwritableFolderFailAndAFullDiskKeepsTheOldFlow)
{
	const fs::path base = FreshFolder("flows");
	FlowRegistry registry;
	FlowGraph flow(registry);
	flow.name = "Keep me";
	EXPECT_FALSE(SaveFlow(flow, UnwritableFolder(base) / "keep.rsflow.xml"));

	const fs::path file = base / "flows" / "keep.rsflow.xml";
	ASSERT_TRUE(SaveFlow(flow, file));
	const std::string before = ReadAll(file);
	ASSERT_FALSE(before.empty());
	FlowGraph bigger(registry);
	bigger.name = "Replace me";
	bigger.description = std::string(30000, 'd');
#ifndef _WIN32
	{
		FullDisk disk(before.size() / 2);
		EXPECT_FALSE(SaveFlow(bigger, file)) << "a save that did not reach the disk says so";
	}
	EXPECT_EQ(ReadAll(file), before) << "the old flow is still whole";
#endif
	EXPECT_EQ(LoadFlow(registry, file).flow != nullptr, true);
	RemoveFolder(base);
}

TEST(FailureFiles, GearWalkFilesInAnUnwritableFolderAreRefusedAndAFullDiskCutsTheWalkCleanly)
{
	const fs::path base = FreshFolder("walks");
	{
		WalkWriter blocked(UnwritableFolder(base), "walk1", Json::object());
		EXPECT_FALSE(blocked.Ok());
		EXPECT_TRUE(ReadableError(blocked.Problem()));
		EXPECT_FALSE(blocked.Write(WalkEvent{}));
	}

	fs::path walkFolder;
	{
	WalkWriter writer(base / "walks", "walk2", { { "version", "t" } });
	ASSERT_TRUE(writer.Ok()) << writer.Problem();
	WalkEvent event;
	event.kind = "click";
	event.place = "Ask";
	EXPECT_TRUE(writer.Write(event));
#ifndef _WIN32
	{
		FullDisk disk(fs::file_size(writer.Folder() / "walk.jsonl") + 10);
		WalkEvent big = event;
		big.text = std::string(4000, 't');
		EXPECT_FALSE(writer.Write(big));
	}
	EXPECT_FALSE(writer.Ok());
	EXPECT_TRUE(ReadableError(writer.Problem()));
	EXPECT_FALSE(writer.Write(event)) << "a cut walk takes no more lines, so it is plainly cut off";
#endif
	walkFolder = writer.Folder();
	}   // the writer closes its file before the walk is read back and the folder removed
	const std::vector<WalkEvent> kept = ReadWalk(walkFolder);
	ASSERT_EQ(kept.size(), 1u) << "the line before the cut is whole, the cut line is not read as an event";
	EXPECT_EQ(kept.front().place, "Ask");
	RemoveFolder(base);
}

// ---- cancelling half-way ---------------------------------------------------------------------------------------

namespace
{
	class FailureIndexTest : public FailureCoreTest
	{
	protected:
		void SetUp() override
		{
			FailureCoreTest::SetUp();
			fs::create_directories(folder / "repo" / "src");
			repository = RSCore::Instance().Repositories().Upsert("demo", ToUtf8(folder / "repo"));
		}

		IndexRun Run(const IndexProgressCallback& progress = nullptr, const std::atomic<bool>* cancel = nullptr)
		{
			RSCore& core = RSCore::Instance();
			IndexPipeline pipeline(core.IndexingStores(), core.Settings().index);
			return pipeline.Run(repository, { true, 0 }, progress, cancel);
		}

		std::int64_t Count(const std::string& sql)
		{
			Statement statement = RSCore::Instance().GetDatabase().ForThisThread().Prepare(sql);
			return (statement.Step() ? statement.Int(0) : -1);
		}

		RepositoryRecord repository;
	};
}

TEST_F(FailureIndexTest, CancellingAnIndexRunReturnsPromptlyAndLeavesNoHalfWrittenRows)
{
	const int fileCount = 300;
	for (int number = 0; number < fileCount; ++number)
		WriteAll(folder / "repo" / "src" / ("f" + std::to_string(number) + ".cpp"),
			"namespace m { int Value" + std::to_string(number) + "(int x) { return x + " + std::to_string(number) + "; } }\n");

	std::atomic<bool> cancel{ false };
	std::atomic<long long> cancelledAt{ 0 };
	const IndexRun run = Run([&](const IndexProgress& progress)
	{
		if (progress.stage == "parsing" && progress.done >= 10 && !cancel.exchange(true))
			cancelledAt = Clock::now().time_since_epoch().count();
	}, &cancel);
	const double afterCancel = std::chrono::duration<double>(Clock::now().time_since_epoch() - Clock::duration(cancelledAt.load())).count();
	if (cancelledAt.load() != 0)
		EXPECT_LT(afterCancel, 2.0) << "cancel must be honoured within 2 s";
	EXPECT_EQ(run.status, IndexStatus::Cancelled);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE file_id NOT IN (SELECT id FROM files)"), 0) << "no symbol without its file";
	EXPECT_EQ(Count("SELECT COUNT(*) FROM graph_edges WHERE src_id NOT IN (SELECT id FROM symbols) AND type = 'CALLS'"), 0) << "no link from a missing symbol";
	const std::optional<IndexRun> recorded = RSCore::Instance().IndexRuns().Latest(repository.id);
	ASSERT_TRUE(recorded.has_value());
	EXPECT_EQ(recorded->status, IndexStatus::Cancelled);
	EXPECT_FALSE(recorded->finishedAt.empty());

	const IndexRun again = Run();   // the next run completes and arrives at the same state as an undisturbed one
	EXPECT_EQ(again.status, IndexStatus::Completed);
	EXPECT_EQ(again.filesTotal, fileCount);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE qualified_name LIKE 'm::Value%'"), fileCount);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE file_id NOT IN (SELECT id FROM files)"), 0);
}

TEST_F(FailureIndexTest, ACancelAskedBeforeTheRunStartsDoesNothingAtAll)
{
	WriteAll(folder / "repo" / "src" / "a.cpp", "int A() { return 1; }\n");
	const std::atomic<bool> cancel{ true };
	const auto started = Clock::now();
	const IndexRun run = Run(nullptr, &cancel);
	EXPECT_EQ(run.status, IndexStatus::Cancelled);
	EXPECT_LT(SecondsSince(started), 2.0);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols"), 0);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM files WHERE parse_status = 'parsed'"), 0);
}

TEST_F(FailureIndexTest, TheIndexServiceStopsARunningIndexPromptly)
{
	for (int number = 0; number < 400; ++number)
		WriteAll(folder / "repo" / "src" / ("g" + std::to_string(number) + ".cpp"), "int G" + std::to_string(number) + "() { return 0; }\n");
	IndexService& service = RSCore::Instance().Indexing();
	ASSERT_TRUE(service.Start(repository.id, true));
	std::this_thread::sleep_for(std::chrono::milliseconds(30));
	const auto started = Clock::now();
	service.Cancel(repository.id);
	while (SecondsSince(started) < 5.0 && service.Snapshot(repository.id).running)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	EXPECT_LT(SecondsSince(started), 2.0);
	EXPECT_FALSE(service.Snapshot(repository.id).running);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE file_id NOT IN (SELECT id FROM files)"), 0);
	EXPECT_EQ(Run().status, IndexStatus::Completed);
}

namespace
{
	class SlowProvider : public AnalysisProvider
	{
	public:
		std::string Id() const override { return "slow"; }
		std::string Name() const override { return "Slow Analyser"; }
		const ToolInfo& Tool() const override { return tool; }
		std::string CacheKey(AnalysisLevel level) const override { return "slow-1-" + AnalysisLevelName(level); }
		std::optional<AnalysisJob> BuildJob(const FileCommand& command, AnalysisLevel, const std::string&, std::string&) const override
		{
			AnalysisJob job;
			job.program = "slow";
			job.arguments = { command.file };
			return job;
		}
		std::vector<SarifFinding> ReadOutput(const std::string& stdoutText, const std::string&, const std::string&) const override
		{
			std::vector<SarifFinding> findings;
			SarifFinding finding;
			finding.tool = "slow";
			finding.path = stdoutText;
			finding.line = 1;
			finding.ruleId = "S1";
			finding.level = "warning";
			finding.message = "slow finding";
			findings.push_back(finding);
			return findings;
		}
		ToolInfo tool;
	};
}

TEST(FailureCancel, ACancelledStaticAnalysisReturnsPromptlyAndCachesOnlyWholeFiles)
{
	const fs::path root = FreshFolder("analysis_cancel");
	CompileDb db;
	AnalysisRequest request;
	const int fileCount = 24;
	for (int number = 0; number < fileCount; ++number)
	{
		const std::string name = "src/f" + std::to_string(number) + ".cpp";
		WriteAll(root / name, "int f" + std::to_string(number) + ";\n");
		FileCommand command;
		command.file = (root / name).generic_string();
		command.arguments = { "c++", command.file };
		db.commands.push_back(command);
		request.files.push_back(name);
	}
	request.root = root.generic_string();
	request.db = &db;
	request.jobs = 2;
	SlowProvider provider;
	const std::vector<const AnalysisProvider*> providers = { &provider };

	std::atomic<int> started{ 0 };
	const JobRunner slowRunner = [&](const AnalysisJob& job, std::chrono::seconds)
	{
		++started;
		std::this_thread::sleep_for(std::chrono::milliseconds(150));
		ProcessResult result;
		result.exitCode = 1;
		result.output = job.arguments.at(0).substr(request.root.size() + 1);
		return result;
	};
	const auto cache = AnalysisCache::InMemory();
	std::atomic<bool> cancelFlag{ false };
	request.cancelled = [&] { return (started.load() >= 4 || cancelFlag.load()); };
	const auto begin = Clock::now();
	const AnalysisOutcome cut = RunAnalysis(request, providers, cache.get(), slowRunner);
	EXPECT_LT(SecondsSince(begin), 2.0) << "24 files at 150 ms would take 1.8 s on two threads without a cancel; the cancel must save most of it";
	EXPECT_TRUE(cut.cancelled);
	EXPECT_LT(cut.findings.size(), static_cast<std::size_t>(fileCount));
	for (const StaticFinding& finding : cut.findings)
		EXPECT_FALSE(finding.path.empty()) << "no half-filled finding";

	// What the cancelled run cached is whole: the next run gets the same findings as a run that was never cancelled.
	request.cancelled = nullptr;
	started = 0;
	const AnalysisOutcome full = RunAnalysis(request, providers, cache.get(), slowRunner);
	EXPECT_FALSE(full.cancelled);
	EXPECT_EQ(full.findings.size(), static_cast<std::size_t>(fileCount));
	EXPECT_LT(started.load(), fileCount) << "files finished before the cancel are taken from the cache";
	const AnalysisOutcome reference = RunAnalysis(request, providers, nullptr, slowRunner);
	ASSERT_EQ(reference.findings.size(), full.findings.size());
	for (std::size_t index = 0; index < full.findings.size(); ++index)
		EXPECT_EQ(full.findings[index].path, reference.findings[index].path);
	RemoveFolder(root);
}

#ifdef REDSQUIRREL_DEMO_DATA
TEST_F(FailureCoreTest, ACancelledAdoSyncStopsBetweenCallsAndKeepsTheLastCopy)
{
	ado::AdoStore store(RSCore::Instance().GetDatabase());
	const std::string repoId = RSCore::Instance().Repositories().Upsert("ado-demo", "/tmp/ado-demo").id;
	const AdoSnapshot good = SyncOnce(DemoTarget(), {}, RecordedFetch(kWorldFolder), {});
	store.Save(repoId, good);

	// The pass itself, stopped after a few calls.
	std::atomic<int> calls{ 0 };
	const AdoFetch counting = [&calls](const std::string& url) { ++calls; return RecordedFetch(kWorldFolder)(url); };
	const auto begin = Clock::now();
	const AdoSnapshot stopped = SyncOnce(DemoTarget(), {}, counting, good, [&calls] { return (calls.load() >= 3); });
	EXPECT_LT(SecondsSince(begin), 2.0);
	EXPECT_FALSE(stopped.error.empty());
	EXPECT_EQ(stopped.fetchedAt, good.fetchedAt);
	EXPECT_EQ(stopped.pullRequests.size(), good.pullRequests.size());
	EXPECT_EQ(stopped.workItems.size(), good.workItems.size());

	// The sync thread, switched off while a slow pass runs.
	AdoSyncSetup setup;
	setup.repositoryId = repoId;
	setup.target = DemoTarget();
	std::atomic<int> slowCalls{ 0 };
	setup.fetch = [&slowCalls](const std::string& url)
	{
		++slowCalls;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		return RecordedFetch(kWorldFolder)(url);
	};
	AdoSync sync(store, setup, AdoSyncMode::Manual);
	sync.RefreshNow();
	while (slowCalls.load() < 2)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	const auto asked = Clock::now();
	sync.SetMode(AdoSyncMode::Off);
	while (SecondsSince(asked) < 5.0 && sync.Status().syncing)
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	EXPECT_LT(SecondsSince(asked), 2.0);
	EXPECT_FALSE(sync.Status().syncing);
	EXPECT_EQ(sync.Status().fetchedAt, good.fetchedAt) << "a stopped pass is not shown as a complete one";
	const auto reloaded = store.Load(repoId);
	ASSERT_TRUE(reloaded.has_value());
	EXPECT_EQ(reloaded->fetchedAt, good.fetchedAt);
	EXPECT_EQ(reloaded->pullRequests.size(), good.pullRequests.size());
}

TEST_F(FailureCoreTest, AStoppedAdoPassEndsSyncingAtOnceAndWritesNothing)
{
	ado::AdoStore store(RSCore::Instance().GetDatabase());
	const std::string repoId = RSCore::Instance().Repositories().Upsert("ado-stop", "/tmp/ado-stop").id;
	AdoSnapshot good = SyncOnce(DemoTarget(), {}, RecordedFetch(kWorldFolder), {});
	good.triedAt = good.fetchedAt = 1000;
	store.Save(repoId, good);

	AdoSyncSetup setup;
	setup.repositoryId = repoId;
	setup.target = DemoTarget();
	std::atomic<int> calls{ 0 };
	std::atomic<bool> release{ false };
	setup.fetch = [&](const std::string& url)
	{
		++calls;
		while (!release.load())
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return RecordedFetch(kWorldFolder)(url);
	};
	AdoSync sync(store, setup, AdoSyncMode::Manual);
	sync.RefreshNow();
	while (calls.load() < 1)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	sync.SetMode(AdoSyncMode::Off);   // the call in flight finishes; the next one is not made
	release = true;
	const auto asked = Clock::now();
	while (SecondsSince(asked) < 5.0 && sync.Status().syncing)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	EXPECT_LT(SecondsSince(asked), 0.5);
	EXPECT_FALSE(sync.Status().syncing);
	EXPECT_LE(calls.load(), 2);
	const auto stored = store.Load(repoId);
	ASSERT_TRUE(stored.has_value());
	EXPECT_EQ(stored->triedAt, 1000) << "a stopped pass does not rewrite the stored copy";
	EXPECT_EQ(sync.Status().fetchedAt, 1000);
}

#endif

// ---- huge lines and binary files -------------------------------------------------------------------------------

TEST_F(FailureIndexTest, AMegabyteLineAndBinaryFilesDoNotStopTheIndexOrTheFilesAroundThem)
{
	const std::string megabyte(1 << 20, 'a');
	WriteAll(folder / "repo" / "src" / "ok.cpp", "namespace m { void Fine() {} }\n");
	WriteAll(folder / "repo" / "src" / "long_comment.cpp", "// " + megabyte + "\nnamespace m { void AfterLongComment() {} }\n");
	WriteAll(folder / "repo" / "src" / "long_string.cpp", "const char* kText = \"" + megabyte + "\";\nnamespace m { void AfterLongString() {} }\n");
	WriteAll(folder / "repo" / "src" / "long_tokens.cpp", "int " + std::string(1 << 20, 'b') + " = 1;\nnamespace m { void AfterLongToken() {} }\n");
	std::string longExpression = "int sum = 0";
	for (int index = 0; index < 100000; ++index)
		longExpression += " + 1";
	WriteAll(folder / "repo" / "src" / "long_expression.cpp", longExpression + ";\nnamespace m { void AfterLongExpression() {} }\n");
	WriteAll(folder / "repo" / "README.md", "# Readme\n\n" + megabyte + "\n\nAfter the long line.\n");
	std::string binary(70000, '\0');
	std::mt19937 random(7);
	for (char& byte : binary)
		byte = static_cast<char>(random() & 0xff);
	WriteAll(folder / "repo" / "src" / "binary.cpp", binary);          // binary under a code name
	WriteAll(folder / "repo" / "src" / "binary.h", std::string("\0\0\0\0", 4) + binary);
	WriteAll(folder / "repo" / "docs.md", binary);                     // and under a document name
	WriteAll(folder / "repo" / "src" / "image.png", binary);
	WriteAll(folder / "repo" / "src" / "empty.cpp", "");
	WriteAll(folder / "repo" / "src" / "nul_in_text.cpp", std::string("namespace m { void BeforeNul() {} }\n") + '\0' + "namespace m { void AfterNul() {} }\n");

	const auto started = Clock::now();
	const IndexRun run = Run();
	EXPECT_EQ(run.status, IndexStatus::Completed) << run.error;
	EXPECT_LT(SecondsSince(started), 60.0);
	SymbolStore& symbols = RSCore::Instance().Symbols();
	for (const char* name : { "m::Fine", "m::AfterLongComment", "m::AfterLongString" })
		EXPECT_EQ(symbols.ByQualifiedName(repository.id, name).size(), 1u) << name << ": the file around the long line is indexed";
	EXPECT_GE(symbols.ByQualifiedName(repository.id, "m::BeforeNul").size(), 1u);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE file_id NOT IN (SELECT id FROM files)"), 0);

	// The binary files leave no symbols or strings that break the stored text, and a second run is quiet.
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols s JOIN files f ON f.id = s.file_id WHERE f.rel_path LIKE '%binary%'"), 0);
	const IndexRun second = Run();
	EXPECT_EQ(second.status, IndexStatus::Completed);
	EXPECT_EQ(Count("SELECT COUNT(*) FROM symbols WHERE file_id NOT IN (SELECT id FROM files)"), 0);
}

#ifdef REDSQUIRREL_FAILURE_DIFF_MODEL
TEST(FailureDiffModel, AMegabyteLineAndBinaryDiffsBecomeRowsWithoutHangingOrCrashing)
{
	const std::string megabyte(1 << 20, 'a');
	const auto started = Clock::now();
	const std::string unified = "--- a/long.cpp\n+++ b/long.cpp\n@@ -1,3 +1,3 @@\n context\n-" + megabyte + "\n+" + megabyte + "b\n tail\n";
	std::vector<DiffRow> rows = RowsFromUnified(unified);
	ASSERT_EQ(rows.size(), 4u);
	EXPECT_EQ(rows[1].text.size(), megabyte.size());
	MarkChangedWords(rows);
	for (const DiffRow& row : rows)
		for (const DiffSpan& span : row.spans)
			EXPECT_LE(span.end, row.text.size());
	const std::vector<SideBySideRow> sides = PairSideBySide(rows);
	EXPECT_FALSE(sides.empty());
	for (const SideBySideRow& side : sides)
	{
		EXPECT_LT(side.left, static_cast<int>(rows.size()));
		EXPECT_LT(side.right, static_cast<int>(rows.size()));
	}
	std::string tabs(1 << 20, '\t');
	DiffRow tabbed;
	tabbed.text = tabs + "x";
	tabbed.spans.push_back({ tabs.size(), tabs.size() + 1, SpanKind::Keyword });
	ExpandTabs(tabbed, 4);
	EXPECT_EQ(tabbed.text.size(), tabs.size() * 4 + 1);
	EXPECT_LE(tabbed.spans.front().end, tabbed.text.size());
	EXPECT_EQ(ByteOffsetOfColumn(megabyte, 1 << 30), megabyte.size());

	const std::vector<DiffFile> files = FilesFromUnified(unified);
	ASSERT_EQ(files.size(), 1u);
	EXPECT_EQ(files.front().relPath, "long.cpp");

	std::string binary(5000, '\0');
	std::mt19937 random(3);
	for (char& byte : binary)
		byte = static_cast<char>(random() & 0xff);
	const std::vector<std::string> odd = {
		"diff --git a/img.png b/img.png\nBinary files a/img.png and b/img.png differ\n",
		"diff --git a/img.png b/img.png\nindex 1..2 100644\nGIT binary patch\nliteral 12\n" + binary + "\n",
		"--- a/x.bin\n+++ b/x.bin\n@@ -1 +1 @@\n-" + binary + "\n+" + binary + "\n",
		binary, "@@", "@@ -1 +1 @@", "@@ -99999999999999999999 +1 @@\n-a\n", "+++ b/", "--- a/x\n+++ b/x\n@@ -1,0 +1,0 @@\n\\ No newline at end of file\n",
	};
	for (const std::string& text : odd)
	{
		EXPECT_NO_THROW({ (void)RowsFromUnified(text); });
		EXPECT_NO_THROW({ (void)FilesFromUnified(text); });
	}
	const std::vector<DiffFile> binaryFiles = FilesFromUnified(odd.front());
	for (const DiffFile& file : binaryFiles)
		EXPECT_TRUE(file.rows.empty() || file.added + file.removed >= 0);
	EXPECT_LT(SecondsSince(started), 20.0);
}
#endif
