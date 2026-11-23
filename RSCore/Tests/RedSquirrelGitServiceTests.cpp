// Git service batching, the persistent cat-file, the result cache and the spawn count of the Git place data load.
// Git itself is the oracle: expected values come from plain git commands, one per item.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <sstream>
#include <thread>

#include "RedSquirrelFocus.h"
#include "RedSquirrelGitPlace.h"
#include "RedSquirrelGitService.h"
#include "RedSquirrelGitStatus.h"
#include "RedSquirrelPrCheck.h"
#include "RedSquirrelProcess.h"

using namespace redsquirrel;

namespace
{
	namespace fs = std::filesystem;

	std::string GitText(const fs::path& root, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, root);
		EXPECT_TRUE(result.Succeeded()) << result.errors;
		return result.output;
	}
	void Git(const fs::path& root, const std::vector<std::string>& arguments) { GitText(root, arguments); }

	std::string Trim(std::string text)
	{
		while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
			text.pop_back();
		return text;
	}

	std::vector<std::string> Lines(const std::string& text)
	{
		std::vector<std::string> lines;
		std::istringstream stream(text);
		for (std::string line; std::getline(stream, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			if (!line.empty())
				lines.push_back(line);
		}
		return lines;
	}

	void Write(const fs::path& file, const std::string& text)
	{
		fs::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}

	void Commit(const fs::path& repo, const std::string& file, const std::string& text, const std::string& message)
	{
		Write(repo / file, text);
		Git(repo, { "add", "." });
		Git(repo, { "commit", "-q", "-m", message });
	}

	// Like the focus fixture: origin/master one commit ahead of local master, a checked-out story branch with two own
	// commits, a stale local master, 30 filler branches, plus two backup/ branches (one with a commit on no other branch),
	// a remote, a dirty file and an untracked one.
	fs::path MakeRepo(const std::string& name)
	{
		const fs::path repo = fs::temp_directory_path() / ("redsquirrel_gitservice_" + name);
		fs::remove_all(repo);
		fs::create_directories(repo);
		Git(repo, { "init", "-q", "-b", "master" });
		Git(repo, { "config", "core.autocrlf", "false" });   // the tests compare exact bytes; git for Windows defaults to autocrlf
		Git(repo, { "config", "core.safecrlf", "false" });
		Git(repo, { "config", "user.name", "Test" });
		Git(repo, { "config", "user.email", "test@example.com" });
		Commit(repo, "src/Axis.cpp", "void Move(int target)\n{\n}\n", "chore: start");
		Git(repo, { "switch", "-q", "-c", "story/1031-old" });
		Commit(repo, "src/Old.cpp", "int Old() { return 1; }\n", "feat(old): add Old");
		Git(repo, { "switch", "-q", "master" });
		Commit(repo, "src/Calc.cpp", "void Calc()\n{\n\tErase();\n}\n", "Merged PR 1173: Remove Erase button");
		Git(repo, { "update-ref", "refs/remotes/origin/master", "HEAD" });
		Git(repo, { "remote", "add", "origin", "https://user:secret@example.com/org/repo.git" });
		Git(repo, { "branch", "-q", "bugfix/1174-empty", "origin/master" });
		Git(repo, { "switch", "-q", "-c", "story/1114-mine", "origin/master" });
		Git(repo, { "branch", "--set-upstream-to=origin/master", "story/1114-mine" });
		Commit(repo, "src/Axis.cpp", "void Move(int target)\n{\n\tRetrigger(target);\n}\n", "feat(axis): retrigger");
		Commit(repo, "tests/AxisTests.cpp", "TEST(Axis, Retrigger) {}\n", "test(axis): retrigger");
		for (int index = 0; index < 30; ++index)
			Git(repo, { "branch", "-q", "story/9" + std::to_string(index) + "-filler", "master" });
		Git(repo, { "branch", "-q", "backup/story-1114-mine-a", "story/1114-mine" });
		Git(repo, { "switch", "-q", "-c", "backup/story-b", "master" });
		Commit(repo, "src/OnlyBackup.cpp", "int Only() { return 2; }\n", "feat: only on the backup");
		Git(repo, { "switch", "-q", "story/1114-mine" });
		Git(repo, { "branch", "-q", "-f", "master", "master~1" });
		Write(repo / "src/Axis.cpp", "void Move(int target)\n{\n\tRetrigger(target);\n\tDirty();\n}\n");
		Write(repo / "untracked.txt", "x\n");
		return repo;
	}

	void LetSettle()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(250));   // the service keeps results only when .git has been quiet
	}

	// Puts a `git` on the PATH that counts its starts in a file and then runs the real one.
	class GitCounter
	{
	public:
		GitCounter()
		{
#ifdef _WIN32
			return;   // the counting shim is a shell script: Linux only
#else
			folder = fs::temp_directory_path() / "redsquirrel_gitservice_shim";
			fs::remove_all(folder);
			fs::create_directories(folder);
			countFile = folder / "count.txt";
			const ProcessResult found = RunProcess("sh", { "-c", "command -v git" }, folder);
			realGit = Trim(found.output);
			usable = found.Succeeded() && !realGit.empty();
			if (!usable)
				return;
			Write(folder / "git", "#!/bin/sh\necho \"$*\" >> '" + countFile.string() + "'\nexec '" + realGit + "' \"$@\"\n");
			fs::permissions(folder / "git", fs::perms::owner_all);
			const char* old = std::getenv("PATH");
			oldPath = old == nullptr ? "" : old;
			setenv("PATH", (folder.string() + ":" + oldPath).c_str(), 1);
			Reset();
#endif
		}
		~GitCounter()
		{
#ifndef _WIN32
			if (usable)
				setenv("PATH", oldPath.c_str(), 1);
			std::error_code error;
			fs::remove_all(folder, error);
#endif
		}
		bool Usable() const { return usable; }
		void Reset() { std::ofstream(countFile, std::ios::trunc); }
		int Count() const { return static_cast<int>(Lines(ReadAll(countFile)).size()); }
		std::string Commands() const { return ReadAll(countFile); }

	private:
		static std::string ReadAll(const fs::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}
		fs::path folder, countFile;
		std::string realGit, oldPath;
		bool usable = false;
	};

	// Everything the Git place and the status line load, as text, for comparing runs. Times are left out (they move).
	std::string LoadEverything(const fs::path& repo)
	{
		std::ostringstream out;
		const GitOverview overview = ReadGitOverview(repo);
		out << "overview " << overview.repository << '|' << overview.branch << '|' << overview.head << '|' << overview.upstream << '|' << overview.ahead << '|'
			<< overview.behind << '|' << overview.error << '\n';
		for (const std::string& line : overview.dirty)
			out << " dirty " << line << '\n';
		for (const std::string& backup : overview.backups)
			out << " backup " << backup << '\n';
		for (const GitRemoteInfo& remote : overview.remotes)
			out << " remote " << remote.name << ' ' << remote.url << '\n';
		std::string error;
		for (const GitBranchRow& row : ReadGitBranches(repo, error))
			out << "branch " << row.name << '|' << row.commit << '|' << row.upstream << '|' << row.track << '|' << row.remote << row.current << row.backup << '|' << row.unique << '\n';
		out << "branches error " << error << '\n';
		GitHistoryFilter filter;
		for (const GitLogEntry& entry : ReadGitHistory(repo, "master", filter, error))
			out << "log " << entry.hash << '|' << entry.shortHash << '|' << entry.author << '|' << entry.subject << '|' << entry.merge << '\n';
		GitStatus status(repo);
		const GitSnapshot snapshot = status.Read();
		out << "status " << snapshot.repository << '|' << snapshot.branch << '|' << snapshot.base << '|' << snapshot.aheadOfBase << '|' << snapshot.behindBase << '|'
			<< snapshot.uncommitted << '|' << snapshot.busy << '|' << snapshot.error << '\n';
		for (const GitBranch& branch : snapshot.local)
			out << " local " << branch.name << '|' << branch.ahead << '|' << branch.behind << '|' << branch.current << '\n';
		for (const GitBranch& branch : snapshot.remote)
			out << " remote " << branch.name << '|' << branch.ahead << '|' << branch.behind << '\n';
		FocusState focus(repo);
		out << "focus " << focus.SelectBranch("story/1114-mine") << '\n';
		const FocusData& data = focus.Current();
		out << " " << data.branchSha << '|' << data.checkedOut << '|' << data.base << '|' << data.baseSha << '|' << data.mergeBase << '\n';
		for (const FocusCommit& commit : data.commits)
			out << "  " << commit.sha << ' ' << commit.subject << '\n';
		for (const std::string& file : data.files)
			out << "  file " << file << '\n';
		return out.str();
	}
}

TEST(GitServiceBatch, DataLoadSpawnCountAndTime)
{
	GitCounter counter;
	if (!counter.Usable())
		GTEST_SKIP() << "no sh or git to count";
	const fs::path repo = MakeRepo("load");
	LetSettle();
	counter.Reset();
	const auto began = std::chrono::steady_clock::now();
	const std::string cold = LoadEverything(repo);
	const double coldMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
	const int coldSpawns = counter.Count();
	counter.Reset();
	const auto again = std::chrono::steady_clock::now();
	const std::string warm = LoadEverything(repo);
	const double warmMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - again).count();
	const int warmSpawns = counter.Count();
	std::fprintf(stderr, "GIT-LOAD warm commands:\n%s", counter.Commands().c_str());
	std::fprintf(stderr, "GIT-LOAD cold: %d git processes, %.0f ms; warm: %d git processes, %.0f ms\n", coldSpawns, coldMs, warmSpawns, warmMs);
	Write(fs::temp_directory_path() / "rs_b2_dump.txt", cold);
	EXPECT_EQ(cold, warm);
	EXPECT_FALSE(cold.empty());
	// Before batching this load started 34 git processes (and again 34 the second time).
	EXPECT_LE(coldSpawns, 16);
	EXPECT_LE(warmSpawns, 3);   // the two status commands follow edits to files, so they always run
}

TEST(GitServiceBatch, BranchRowsEqualOnePerItemAnswers)
{
	const fs::path repo = MakeRepo("branches");
	std::string error;
	const std::vector<GitBranchRow> rows = ReadGitBranches(repo, error);
	ASSERT_TRUE(error.empty()) << error;
	const std::vector<std::string> refs = Lines(GitText(repo, { "for-each-ref", "--sort=-committerdate", "--format=%(refname)", "refs/heads", "refs/remotes" }));
	const std::string current = Trim(GitText(repo, { "symbolic-ref", "--quiet", "--short", "HEAD" }));
	std::vector<std::string> expectedNames;
	for (const std::string& ref : refs)
		if (ref.size() < 5 || ref.compare(ref.size() - 5, 5, "/HEAD") != 0)
			expectedNames.push_back(ref);
	ASSERT_EQ(rows.size(), expectedNames.size());
	for (std::size_t index = 0; index < rows.size(); ++index)
	{
		const std::string& ref = expectedNames[index];   // same order: newest commit first
		const GitBranchRow& row = rows[index];
		EXPECT_EQ(row.name, Trim(GitText(repo, { "for-each-ref", "--format=%(refname:short)", ref }))) << ref;
		EXPECT_EQ(row.commit, Trim(GitText(repo, { "rev-parse", "--short", ref }))) << ref;
		EXPECT_EQ(row.upstream, Trim(GitText(repo, { "for-each-ref", "--format=%(upstream:short)", ref }))) << ref;
		EXPECT_EQ(row.track, Trim(GitText(repo, { "for-each-ref", "--format=%(upstream:track)", ref }))) << ref;
		EXPECT_EQ(row.remote, ref.rfind("refs/remotes/", 0) == 0) << ref;
		EXPECT_EQ(row.current, (!row.remote && row.name == current)) << ref;
		EXPECT_EQ(row.backup, (!row.remote && row.name.rfind("backup/", 0) == 0)) << ref;
		if (row.backup)
		{
			EXPECT_EQ(row.unique, std::atoi(Trim(GitText(repo, { "rev-list", "--count", ref, "--not", "--exclude=" + ref, "--branches", "--remotes" })).c_str())) << ref;
		}
	}
}

TEST(GitServiceBatch, OverviewAndStatusEqualOnePerItemAnswers)
{
	const fs::path repo = MakeRepo("overview");
	const GitOverview overview = ReadGitOverview(repo);
	ASSERT_TRUE(overview.repository) << overview.error;
	EXPECT_EQ(overview.branch, Trim(GitText(repo, { "symbolic-ref", "--quiet", "--short", "HEAD" })));
	EXPECT_EQ(overview.head, Trim(GitText(repo, { "rev-parse", "--short", "HEAD" })));
	EXPECT_EQ(overview.upstream, Trim(GitText(repo, { "rev-parse", "--abbrev-ref", "--symbolic-full-name", "story/1114-mine@{upstream}" })));
	std::istringstream counts(GitText(repo, { "rev-list", "--left-right", "--count", "HEAD...origin/master", "--" }));
	int ahead = -1, behind = -1;
	counts >> ahead >> behind;
	EXPECT_EQ(overview.ahead, ahead);
	EXPECT_EQ(overview.behind, behind);
	EXPECT_EQ(overview.dirty, Lines(GitText(repo, { "status", "--porcelain=v1" })));
	EXPECT_EQ(overview.backups, Lines(GitText(repo, { "for-each-ref", "--format=%(refname:short)", "refs/heads/backup/" })));
	ASSERT_EQ(overview.remotes.size(), 1u);
	EXPECT_EQ(overview.remotes[0].name, "origin");
	EXPECT_EQ(overview.remotes[0].url, "https://example.com/org/repo.git");   // the token is gone
	EXPECT_EQ(overview.top, Trim(GitText(repo, { "rev-parse", "--show-toplevel" })));

	const GitSnapshot snapshot = GitStatus(repo).Read();
	EXPECT_EQ(snapshot.branch, "story/1114-mine");
	EXPECT_EQ(snapshot.base, "origin/master");
	std::istringstream baseCounts(GitText(repo, { "rev-list", "--left-right", "--count", "origin/master...HEAD" }));
	int behindBase = -1, aheadBase = -1;
	baseCounts >> behindBase >> aheadBase;
	EXPECT_EQ(snapshot.behindBase, behindBase);
	EXPECT_EQ(snapshot.aheadOfBase, aheadBase);
	EXPECT_EQ(snapshot.uncommitted, static_cast<int>(Lines(GitText(repo, { "status", "--porcelain", "--untracked-files=no" })).size()));
	EXPECT_EQ(snapshot.local.size(), Lines(GitText(repo, { "for-each-ref", "refs/heads" })).size());
	EXPECT_EQ(snapshot.remote.size(), 1u);
}

TEST(GitServiceBatch, UpstreamThatIsGoneAndDetachedHeadReadLikeBefore)
{
	const fs::path repo = MakeRepo("gone");
	Git(repo, { "update-ref", "-d", "refs/remotes/origin/master" });
	GitOverview overview = ReadGitOverview(repo);
	EXPECT_EQ(overview.branch, "story/1114-mine");
	EXPECT_EQ(overview.upstream, "");   // `rev-parse branch@{upstream}` fails when the remote branch is gone
	EXPECT_EQ(overview.ahead, 0);
	Git(repo, { "stash", "-q", "-u" });
	Git(repo, { "checkout", "-q", "--detach" });
	overview = ReadGitOverview(repo);
	EXPECT_EQ(overview.branch, "");
	EXPECT_FALSE(overview.head.empty());
	const GitSnapshot snapshot = GitStatus(repo).Read();
	EXPECT_EQ(snapshot.branch, overview.head);
}

TEST(GitServiceBatch, CatFileBatchReadsManyBlobsExactly)
{
	const fs::path repo = MakeRepo("catfile");
	std::map<std::string, std::string> expected;
	for (int index = 0; index < 150; ++index)
	{
		std::string content = "file " + std::to_string(index) + "\r\nline two\n\n";
		if (index % 7 == 0)
			content += std::string("bin\0ary\r\n", 9) + std::string(5000, 'x');
		if (index % 11 == 0)
			content.clear();   // an empty blob
		if (index % 13 == 0)
			content += "no end of line";
		expected["bulk/f" + std::to_string(index) + ".txt"] = content;
		Write(repo / "bulk" / ("f" + std::to_string(index) + ".txt"), content);
	}
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "bulk" });
	GitService service(repo);
	for (const auto& [path, content] : expected)
	{
		const GitObject object = service.ReadObject("HEAD:" + path);
		ASSERT_TRUE(object.found) << path;
		EXPECT_EQ(object.type, "blob");
		EXPECT_EQ(object.content, content) << path;
	}
	EXPECT_EQ(service.CatFileStartCount(), 1u) << "one process for every blob";
	EXPECT_EQ(service.SpawnCount(), 1u);
	const GitObject missing = service.ReadObject("HEAD:no/such/file");
	EXPECT_FALSE(missing.found);
	EXPECT_FALSE(missing.failed);
	EXPECT_TRUE(service.ReadObject("HEAD:bulk/f1.txt").found) << "still in step after a miss";
	const GitObject tree = service.ReadObject("HEAD:bulk");
	EXPECT_TRUE(tree.found);
	EXPECT_EQ(tree.type, "tree");
	// A ref moves: the process restarts so it cannot answer from old refs.
	Commit(repo, "bulk/f1.txt", "changed\n", "change one");
	service.Invalidate();
	EXPECT_EQ(service.ReadObject("HEAD:bulk/f1.txt").content, "changed\n");
	EXPECT_EQ(service.CatFileStartCount(), 2u);
	const std::vector<GitObject> many = service.ReadObjects({ "HEAD:bulk/f2.txt", "HEAD:bulk/f3.txt" });
	ASSERT_EQ(many.size(), 2u);
	EXPECT_EQ(many[1].content, expected["bulk/f3.txt"]);
}

TEST(GitServiceBatch, CatFileRestartsWhenItDied)
{
	const fs::path repo = MakeRepo("catdied");
	GitService service(repo);
	ASSERT_TRUE(service.ReadObject("HEAD:src/Axis.cpp").found);
	service.KillCatFileForTest();   // only this service's own process
	const GitObject again = service.ReadObject("HEAD:src/Axis.cpp");
	EXPECT_TRUE(again.found);
	EXPECT_EQ(service.CatFileStartCount(), 2u);
}

TEST(GitServiceBatch, CachedReadsRunOnceAndInvalidateWhenGitChanges)
{
	const fs::path repo = MakeRepo("cache");
	LetSettle();
	GitService service(repo);
	const std::vector<std::string> log = { "log", "-n", "5", "--format=%H" };
	const ProcessResult first = service.ExecuteCached(log);
	const ProcessResult second = service.ExecuteCached(log);
	ASSERT_TRUE(first.Succeeded());
	EXPECT_EQ(first.output, second.output);
	EXPECT_EQ(service.SpawnCount(), 1u);
	EXPECT_EQ(service.CacheHitCount(), 1u);
	const std::uint64_t generation = service.CacheGeneration();

	// A commit made by someone else changes .git; the next read notices without being told.
	Commit(repo, "extra.txt", "x\n", "extra");
	LetSettle();
	const ProcessResult third = service.ExecuteCached(log);
	EXPECT_NE(third.output, first.output);
	EXPECT_GT(service.CacheGeneration(), generation);
	EXPECT_EQ(service.SpawnCount(), 2u);

	// Told explicitly (the index watcher's hook), and a command that may move refs through the service clears it too.
	service.ExecuteCached(log);
	EXPECT_EQ(service.SpawnCount(), 2u);
	service.Invalidate();
	service.ExecuteCached(log);
	EXPECT_EQ(service.SpawnCount(), 3u);
	service.Execute(std::vector<std::string>{ "branch", "cache-test" });
	LetSettle();
	service.ExecuteCached(std::vector<std::string>{ "for-each-ref", "refs/heads/cache-test" });
	service.ExecuteCached(std::vector<std::string>{ "for-each-ref", "refs/heads/cache-test" });
	EXPECT_EQ(service.SpawnCount(), 5u);

	// A failed command is never kept; one that depends on the working tree is never kept either.
	EXPECT_FALSE(service.ExecuteCached(std::vector<std::string>{ "rev-parse", "--verify", "--quiet", "refs/heads/nope" }).Succeeded());
	EXPECT_FALSE(service.ExecuteCached(std::vector<std::string>{ "rev-parse", "--verify", "--quiet", "refs/heads/nope" }).Succeeded());
	const std::uint64_t before = service.SpawnCount();
	service.ExecuteCached(std::vector<std::string>{ "status", "--porcelain" });
	Write(repo / "late.txt", "edited after the status\n");
	EXPECT_NE(service.ExecuteCached(std::vector<std::string>{ "status", "--porcelain" }).output.find("late.txt"), std::string::npos);
	EXPECT_EQ(service.SpawnCount(), before + 2u);
}

// A status is run every time, unless the caller allows a result a few seconds old; a change through the service ends the reuse.
TEST(GitServiceBatch, StatusIsReusedOnlyWhenAllowedAndOnlyBriefly)
{
	const fs::path root = fs::temp_directory_path() / "redsquirrel_gitservice_status_reuse";
	fs::remove_all(root);
	fs::create_directories(root / ".git" / "refs");
	Write(root / ".git" / "HEAD", "ref: refs/heads/main\n");
	LetSettle();
	std::atomic<int> runs{ 0 };
	GitService service(root, 1, [&runs](const std::vector<std::string>&, const std::atomic<bool>&)
	{
		++runs;
		ProcessResult result;
		result.exitCode = 0;
		result.output = " M a.cpp\n";
		return result;
	});
	const auto status = [&service](std::chrono::milliseconds reuse)
	{
		GitRequest request;
		request.args = { "status", "--porcelain", "--untracked-files=no" };
		request.reuseFor = reuse;
		return service.ExecuteCached(std::move(request));
	};
	status(std::chrono::milliseconds(0));
	status(std::chrono::milliseconds(0));
	EXPECT_EQ(runs.load(), 2);   // not allowed: always run
	status(std::chrono::seconds(5));
	status(std::chrono::seconds(5));
	status(std::chrono::seconds(5));
	EXPECT_EQ(runs.load(), 3);   // one run answers the three
	service.Invalidate();
	status(std::chrono::seconds(5));
	EXPECT_EQ(runs.load(), 4);   // a change was announced: read again
	status(std::chrono::milliseconds(50));
	std::this_thread::sleep_for(std::chrono::milliseconds(120));
	status(std::chrono::milliseconds(50));
	EXPECT_EQ(runs.load(), 5);   // too old for this caller
	fs::remove_all(root);
}

// The stamp no longer walks every ref file on each call, and still sees a ref move inside a nested branch folder, a new folder, and a
// ref moved inside that new folder.
TEST(GitServiceBatch, TheRepositoryStampStillSeesNestedRefFolders)
{
	const fs::path repo = MakeRepo("stampnested");
	LetSettle();
	GitService service(repo);
	const std::vector<std::string> question = { "for-each-ref", "--format=%(refname) %(objectname)", "refs/heads" };
	const ProcessResult first = service.ExecuteCached(question);
	service.ExecuteCached(question);
	service.ExecuteCached(question);
	EXPECT_EQ(service.SpawnCount(), 1u) << "nothing changed: kept";
	// A ref moved inside a folder that already existed (refs/heads/story/).
	Git(repo, { "branch", "-q", "-f", "story/1031-old", "master" });
	LetSettle();
	const ProcessResult second = service.ExecuteCached(question);
	EXPECT_NE(second.output, first.output);
	EXPECT_EQ(service.SpawnCount(), 2u);
	// A new folder (its parent's time moves), then a ref moved inside it: the folder was not in the list the last walk made.
	Git(repo, { "branch", "-q", "fresh/one", "master" });
	LetSettle();
	const ProcessResult third = service.ExecuteCached(question);
	EXPECT_NE(third.output, second.output);
	EXPECT_EQ(service.SpawnCount(), 3u);
	Git(repo, { "branch", "-q", "-f", "fresh/one", "story/1114-mine" });
	LetSettle();
	const ProcessResult fourth = service.ExecuteCached(question);
	EXPECT_NE(fourth.output, third.output);
	EXPECT_EQ(service.SpawnCount(), 4u);
	service.ExecuteCached(question);
	EXPECT_EQ(service.SpawnCount(), 4u) << "kept again";
	// A remote-tracking ref in a nested folder.
	Git(repo, { "update-ref", "refs/remotes/origin/story/x", "master" });
	LetSettle();
	service.ExecuteCached(std::vector<std::string>{ "for-each-ref", "refs/remotes" });
	Git(repo, { "update-ref", "refs/remotes/origin/story/x", "story/1114-mine" });
	LetSettle();
	const std::uint64_t generation = service.CacheGeneration();
	service.ExecuteCached(std::vector<std::string>{ "for-each-ref", "refs/remotes" });
	EXPECT_GT(service.CacheGeneration(), generation);
}

TEST(GitServiceBatch, RegistryGivesOneServicePerRootAndInvalidatesByRoot)
{
	const fs::path repo = MakeRepo("registry");
	const std::shared_ptr<GitService> first = GitServiceFor(repo);
	const std::shared_ptr<GitService> second = GitServiceFor(repo / "." / "..");   // another spelling of another folder
	EXPECT_NE(first.get(), second.get());
	EXPECT_EQ(first.get(), GitServiceFor(repo / "src" / "..").get());
	const std::uint64_t generation = first->CacheGeneration();
	GitInvalidateRepository(repo);
	EXPECT_GT(first->CacheGeneration(), generation);
	GitInvalidateRepository(fs::temp_directory_path() / "redsquirrel_gitservice_never_used");   // nothing known: nothing happens
}

TEST(GitServiceBatch, RealGitNeverRunsMoreThanThreeAtOnce)
{
	const fs::path repo = MakeRepo("limit");
	GitService service(repo);
	std::vector<std::future<ProcessResult>> pending;
	for (int index = 0; index < 24; ++index)
		pending.push_back(service.Run({ "rev-parse", "HEAD" }, index % 2 == 0 ? GitPriority::Background : GitPriority::Interactive));
	for (std::future<ProcessResult>& one : pending)
		EXPECT_TRUE(one.get().Succeeded());
	EXPECT_LE(service.PeakRunningCount(), GitService::kMostWorkers);
	EXPECT_GE(service.PeakRunningCount(), 1);
	std::vector<GitRequest> together(10);
	for (GitRequest& request : together)
		request.args = { "rev-parse", "--short", "HEAD" };
	const std::vector<ProcessResult> answers = service.ExecuteMany(together, GitPriority::Normal, false);
	ASSERT_EQ(answers.size(), 10u);
	EXPECT_LE(service.PeakRunningCount(), GitService::kMostWorkers);
	for (const ProcessResult& answer : answers)
		EXPECT_EQ(answer.output, answers[0].output);
}

TEST(GitServiceBatch, ReadOnlyCommandsAreTold)
{
	EXPECT_TRUE(GitCommandIsReadOnly({ "-c", "core.pager=", "log", "-n", "1" }));
	EXPECT_TRUE(GitCommandIsReadOnly({ "symbolic-ref", "--quiet", "--short", "HEAD" }));
	EXPECT_FALSE(GitCommandIsReadOnly({ "symbolic-ref", "HEAD", "refs/heads/x" }));
	EXPECT_TRUE(GitCommandIsReadOnly({ "remote", "-v" }));
	EXPECT_TRUE(GitCommandIsReadOnly({ "remote", "get-url", "origin" }));
	EXPECT_FALSE(GitCommandIsReadOnly({ "remote", "add", "x", "y" }));
	EXPECT_TRUE(GitCommandIsReadOnly({ "branch", "--list" }));
	EXPECT_FALSE(GitCommandIsReadOnly({ "branch", "-D", "x" }));
	EXPECT_FALSE(GitCommandIsReadOnly({ "checkout", "x" }));
	EXPECT_FALSE(GitCommandIsReadOnly({ "fetch" }));
	EXPECT_FALSE(GitCommandIsCacheable({ "status" }));
	EXPECT_FALSE(GitCommandIsCacheable({ "diff", "--name-only" }));
	EXPECT_TRUE(GitCommandIsCacheable({ "diff", "--name-only", "a...b" }));
	EXPECT_TRUE(GitCommandIsCacheable({ "for-each-ref" }));
}

TEST(GitHistoryAge, ShortAgeIsCompactAndEmptyWhenUnknown)
{
	const long long now = 1000000000;
	EXPECT_EQ(ShortAge(0, now), "");
	EXPECT_EQ(ShortAge(now - 5, now), "just now");
	EXPECT_EQ(ShortAge(now - 5 * 60, now), "5 min ago");
	EXPECT_EQ(ShortAge(now - 3 * 3600, now), "3 h ago");
	EXPECT_EQ(ShortAge(now - 4 * 86400, now), "4 d ago");
	EXPECT_EQ(ShortAge(now - 21 * 86400, now), "3 w ago");
	EXPECT_EQ(ShortAge(now - 150 * 86400, now), "5 mo ago");
	EXPECT_EQ(ShortAge(now - 900 * 86400, now), "2 y ago");
	EXPECT_EQ(ShortAge(now + 100, now), "just now") << "a clock a little ahead never shows a negative age";
}

// Whether many names exist is one for-each-ref, not one `rev-parse --verify` per name.
TEST(GitServiceBatch, ManyBranchNameChecksCostOneGitProcess)
{
	GitCounter counter;
	if (!counter.Usable())
		GTEST_SKIP() << "no sh or git to count";
	const fs::path repo = MakeRepo("name_checks");
	LetSettle();
	GitServiceFor(repo)->Invalidate();
	counter.Reset();
	EXPECT_EQ(PreferRemoteBranch(repo, "master"), "origin/master");
	EXPECT_EQ(PreferRemoteBranch(repo, "nothere"), "nothere");
	EXPECT_EQ(PreferRemoteBranch(repo, "story/1114-mine"), "story/1114-mine");   // no origin copy
	EXPECT_EQ(PreferRemoteBranch(repo, "develop"), "develop");
	EXPECT_LE(counter.Count(), 1) << counter.Commands();
	EXPECT_EQ(counter.Commands().find("--verify"), std::string::npos) << counter.Commands();

	counter.Reset();
	const std::vector<BaseCandidate> candidates = FindBaseCandidates(repo, "story/1114-mine");
	const auto has = [&candidates](const std::string& name)
	{
		return std::any_of(candidates.begin(), candidates.end(), [&name](const BaseCandidate& candidate) { return candidate.name == name; });
	};
	EXPECT_TRUE(has("origin/master"));
	EXPECT_FALSE(has("origin/develop"));
	EXPECT_FALSE(has("develop"));
	std::size_t verifies = 0;
	for (const std::string& line : Lines(counter.Commands()))
		verifies += (line.find("--verify") != std::string::npos ? 1 : 0);
	EXPECT_LE(verifies, 1u) << counter.Commands();   // the head of the comparison; none per candidate name
}

// Several blobs through one cat-file process that ends before the call returns: nothing holds the repository folder.
TEST(GitServiceBatch, ReadObjectsOnceAnswersTogetherAndLeavesNothingOpen)
{
	const fs::path repo = MakeRepo("catonce");
	Commit(repo, "src/Crlf.cpp", "void A()\r\n{\r\n}\r\n", "chore: crlf");
	Commit(repo, "src/Empty.cpp", "", "chore: empty");
	{
		GitService service(repo);
		const std::uint64_t before = service.SpawnCount();
		const std::vector<GitObject> objects = service.ReadObjectsOnce({ "HEAD:src/Crlf.cpp", "HEAD:src/None.cpp", "HEAD:src/Empty.cpp", "HEAD:src", "-bad", "HEAD:src/Axis.cpp" });
		ASSERT_EQ(objects.size(), 6u);
		EXPECT_TRUE(objects[0].found);
		EXPECT_EQ(objects[0].type, "blob");
		EXPECT_EQ(objects[0].content, "void A()\r\n{\r\n}\r\n");   // CRLF kept
		EXPECT_FALSE(objects[1].found);
		EXPECT_FALSE(objects[1].failed);   // missing, as before
		EXPECT_TRUE(objects[2].found);
		EXPECT_EQ(objects[2].content, "");
		EXPECT_TRUE(objects[3].found);
		EXPECT_EQ(objects[3].type, "tree");
		EXPECT_TRUE(objects[4].failed);   // an option is never handed to git
		EXPECT_TRUE(objects[5].found);
		EXPECT_EQ(objects[5].content, GitText(repo, { "show", "HEAD:src/Axis.cpp" }));
		EXPECT_EQ(service.SpawnCount() - before, 1u) << "one process for all";
		EXPECT_EQ(service.CatFileStartCount(), 0u) << "no persistent process";
		// The process has ended: the folder can go while the service object still lives (the Windows lock regression).
		std::error_code error;
		fs::remove_all(repo, error);
		EXPECT_FALSE(error) << error.message();
		EXPECT_FALSE(fs::exists(repo));
	}
}
