#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelBranchReplay.h"
#include "RedSquirrelCommandRegistry.h"
#include "RedSquirrelDefaultFlows.h"
#include "RedSquirrelFixtureCache.h"
#include "RedSquirrelFlowRun.h"
#include "RedSquirrelGitPlace.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelReplayCommands.h"

using namespace redsquirrel;

namespace
{
	// A server repository with master, and a clone with the person's branch on it. Master moves on the server.
	// A relative path given as UTF-8 text (git's way): a plain std::string path would be read as the ANSI code page on Windows.
	std::filesystem::path Utf8Path(const std::string& text)
	{
		return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
	}

	class BranchReplayTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			const std::filesystem::path testFolder = TestFolder();
			std::filesystem::remove_all(testFolder);
			// The server repository and the clone are built once; the clone's remote is pointed at this test's own origin folder.
			testing_support::FixtureCopy("branchreplay-start", [this](const std::filesystem::path& template_)
				{
					folder = template_;
					std::filesystem::create_directories(folder / "origin");
					GitIn("origin", { "init", "-q", "-b", "master" });
					Identity("origin");
					WriteIn("origin", "a.txt", "one\ntwo\nthree\n");
					WriteIn("origin", "b.txt", "b\n");
					WriteIn("origin", "c.txt", "c\n");
					GitIn("origin", { "add", "." });
					GitIn("origin", { "commit", "-q", "-m", "chore: start" });
					RunProcess("git", { "clone", "-q", "-c", "core.autocrlf=false", "origin", "work" }, folder);   // bytes as written, whatever the machine's autocrlf says
					Identity("work");
					GitIn("work", { "checkout", "-q", "-b", "feature" });
				}, testFolder);
			folder = testFolder;
		}

		static std::filesystem::path TestFolder()
		{
			return (std::filesystem::temp_directory_path() / ("redsquirrel_replay_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name())));
		}

		void TearDown() override { std::filesystem::remove_all(folder); }

		void Identity(const std::string& where)
		{
			GitIn(where, { "config", "user.name", "Test" });
			GitIn(where, { "config", "user.email", "test@example.com" });
			GitIn(where, { "config", "core.autocrlf", "false" });   // Windows would turn the LF files into CRLF
		}

		std::string GitIn(const std::string& where, const std::vector<std::string>& arguments)
		{
			const ProcessResult result = RunProcess("git", arguments, folder / where);
			EXPECT_TRUE(result.Succeeded()) << result.errors;
			std::string output = result.output;
			while (!output.empty() && (output.back() == '\n' || output.back() == '\r'))
				output.pop_back();
			return output;
		}

		std::string Git(const std::vector<std::string>& arguments) { return GitIn("work", arguments); }

		void WriteIn(const std::string& where, const std::string& relPath, const std::string& text)
		{
			std::ofstream(folder / where / Utf8Path(relPath), std::ios::binary) << text;
		}

		std::string Read(const std::string& relPath)
		{
			std::ifstream stream(folder / "work" / Utf8Path(relPath), std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			return text.str();
		}

		void CommitIn(const std::string& where, const std::string& relPath, const std::string& text, const std::string& message)
		{
			WriteIn(where, relPath, text);
			GitIn(where, { "add", "--", relPath });
			GitIn(where, { "commit", "-q", "-m", message });
		}

		std::filesystem::path Work() const { return (folder / "work"); }

		// Check, fetch and backup, each expected to work.
		void Prepare(BranchReplay& replay)
		{
			const ReplayResult check = replay.Check("feature");
			ASSERT_TRUE(check.ok) << check.problem;
			const ReplayResult fetch = replay.Fetch();
			ASSERT_TRUE(fetch.ok) << fetch.problem;
			const ReplayResult backup = replay.Backup();
			ASSERT_TRUE(backup.ok) << backup.problem;
		}

		std::filesystem::path folder;
	};

	const ReplayCommit* Find(const std::vector<ReplayCommit>& commits, const std::string& subject)
	{
		for (const ReplayCommit& commit : commits)
			if (commit.subject == subject)
				return &commit;
		return nullptr;
	}
}

TEST_F(BranchReplayTest, ReplaysOwnCommitsOntoTheMovedMaster)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("origin", "c.txt", "c master\n", "feat(c): change c on master");
	const std::string oldHead = Git({ "rev-parse", "HEAD" });

	BranchReplay replay(Work());
	Prepare(replay);
	EXPECT_EQ(replay.State().backupBranch.rfind("backup/feature-", 0), 0u);
	EXPECT_EQ(Git({ "rev-parse", replay.State().backupBranch }), oldHead);
	std::vector<ReplayCommit> commits;
	const ReplayResult list = replay.List(commits);
	ASSERT_TRUE(list.ok) << list.problem;
	ASSERT_EQ(commits.size(), 1u);
	EXPECT_FALSE(commits[0].skip);
	EXPECT_EQ(commits[0].group, 1);
	EXPECT_EQ(commits[0].files, std::vector<std::string>({ "b.txt" }));
	EXPECT_NE(list.CommandText().find("git log --first-parent --no-merges --oneline origin/master..feature"), std::string::npos);

	const ReplayResult start = replay.Start(commits);
	ASSERT_TRUE(start.ok) << start.problem;
	EXPECT_EQ(Git({ "branch", "--show-current" }), "feature-replay");
	EXPECT_EQ(Git({ "rev-parse", "HEAD" }), Git({ "rev-parse", "origin/master" }));
	const ReplayResult pick = replay.PickAll();
	ASSERT_TRUE(pick.ok) << pick.problem;
	EXPECT_TRUE(replay.State().Done());
	EXPECT_EQ(Read("b.txt"), "b mine\n");
	EXPECT_EQ(Read("c.txt"), "c master\n");
	const ReplayResult verify = replay.Verify();
	EXPECT_TRUE(verify.ok) << verify.problem;
	EXPECT_NE(verify.CommandText().find("git diff " + replay.State().base + " --stat"), std::string::npos);   // against where it started

	// Only shown, never run: the server has no new branch.
	EXPECT_NE(replay.PushCommand().find("git push -u origin feature-replay"), std::string::npos);
	EXPECT_EQ(GitIn("origin", { "branch", "--list", "feature-replay" }), "");
	EXPECT_EQ(Git({ "rev-parse", "feature" }), oldHead);   // the old branch is untouched
}

TEST_F(BranchReplayTest, CommitsAlreadyInMasterAreSuggestedAndEmptyPicksAreSkipped)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("work", "c.txt", "c mine\n", "feat(c): change c for the panel");
	CommitIn("work", "a.txt", "one\ntwo\nthree\nfour\n", "feat(a): add four");
	// The first one exactly (the same patch), the second one squashed with other work under another subject.
	CommitIn("origin", "b.txt", "b mine\n", "feat(b): change b, picked on master");   // the same patch, another commit
	WriteIn("origin", "c.txt", "c mine\n");
	WriteIn("origin", "d.txt", "other work\n");
	GitIn("origin", { "add", "." });
	GitIn("origin", { "commit", "-q", "-m", "Merged PR 7: panel work", "-m", "* feat(c): change c for the panel\n* other work" });

	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_EQ(commits.size(), 3u);
	const ReplayCommit* same = Find(commits, "feat(b): change b");
	const ReplayCommit* squashed = Find(commits, "feat(c): change c for the panel");
	const ReplayCommit* own = Find(commits, "feat(a): add four");
	ASSERT_TRUE(same && squashed && own);
	EXPECT_EQ(same->reason, SkipReason::InMaster);
	EXPECT_TRUE(same->skip);
	EXPECT_STREQ(SkipReasonText(same->reason), "already in master (certain)");
	EXPECT_EQ(squashed->reason, SkipReason::MaybeSquashed);
	EXPECT_FALSE(squashed->skip);   // a maybe is for the person to check
	EXPECT_NE(squashed->because.find("panel work"), std::string::npos);
	EXPECT_EQ(own->reason, SkipReason::None);

	// Picked anyway, the squashed one has nothing left to apply: it is skipped with a note, not a conflict.
	ASSERT_TRUE(replay.Start(commits).ok);
	const ReplayResult pick = replay.PickAll();
	ASSERT_TRUE(pick.ok) << pick.problem;
	ASSERT_FALSE(pick.notes.empty());
	EXPECT_NE(pick.notes[0].find("nothing left to apply"), std::string::npos);
	EXPECT_EQ(Git({ "rev-list", "--count", "origin/master..HEAD" }), "1");
	EXPECT_TRUE(replay.Verify().ok);
}

TEST_F(BranchReplayTest, AnAddAndItsRevertArePaired)
{
	CommitIn("work", "d.txt", "debug\n", "chore: add debug output");
	Git({ "revert", "--no-edit", "HEAD" });
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("origin", "c.txt", "c master\n", "feat(c): change c on master");

	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_EQ(commits.size(), 3u);
	EXPECT_EQ(commits[0].reason, SkipReason::RevertPair);
	EXPECT_EQ(commits[1].reason, SkipReason::RevertPair);
	EXPECT_TRUE(commits[0].skip && commits[1].skip);
	EXPECT_NE(commits[0].because.find("reverted by"), std::string::npos);
	EXPECT_EQ(commits[2].reason, SkipReason::None);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().ok);
	EXPECT_FALSE(std::filesystem::exists(Work() / "d.txt"));
	EXPECT_EQ(Git({ "rev-list", "--count", "origin/master..HEAD" }), "1");
}

TEST_F(BranchReplayTest, AConflictIsResolvedAndTheRestIsPicked)
{
	CommitIn("work", "a.txt", "one\ntwo mine\nthree\n", "feat(a): change two");
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("origin", "a.txt", "one\ntwo master\nthree\n", "feat(a): change two on master");
	ReplaySetup setup;
	setup.conflictRules.push_back({ "generated/**", "master" });
	BranchReplay replay(Work(), setup);
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	EXPECT_EQ(commits[0].group, 1);
	EXPECT_EQ(commits[1].group, 2);   // other files: a group of its own
	ASSERT_TRUE(replay.Start(commits).ok);
	const ReplayResult pick = replay.PickAll();
	EXPECT_FALSE(pick.ok);
	EXPECT_TRUE(pick.conflict);
	EXPECT_TRUE(replay.PickInProgress());
	const std::vector<ConflictFile> conflicts = replay.Conflicts();
	ASSERT_EQ(conflicts.size(), 1u);
	EXPECT_EQ(conflicts[0].path, "a.txt");
	ASSERT_EQ(conflicts[0].hunks.size(), 1u);
	EXPECT_EQ(conflicts[0].hunks[0].ours, "two master\n");
	EXPECT_EQ(conflicts[0].hunks[0].base, "two\n");
	EXPECT_EQ(conflicts[0].hunks[0].theirs, "two mine\n");
	EXPECT_TRUE(conflicts[0].rule.empty());

	// Continuing with the markers still in is refused; then mine is kept and marked resolved.
	EXPECT_FALSE(replay.Continue().ok);
	EXPECT_FALSE(replay.MarkResolved("a.txt").ok);
	ASSERT_TRUE(replay.Resolve("a.txt", ConflictChoice::Mine).ok);
	ASSERT_TRUE(replay.MarkResolved("a.txt").ok);
	const ReplayResult rest = replay.Continue();
	ASSERT_TRUE(rest.ok) << rest.problem;
	EXPECT_NE(rest.CommandText().find("git -c core.editor=true -c merge.conflictStyle=diff3 cherry-pick --continue"), std::string::npos);
	EXPECT_TRUE(replay.State().Done());
	EXPECT_EQ(Read("a.txt"), "one\ntwo mine\nthree\n");
	EXPECT_EQ(Read("b.txt"), "b mine\n");
	EXPECT_TRUE(replay.Verify().ok);
}

TEST_F(BranchReplayTest, KeepBothAndTheSetupsRules)
{
	std::filesystem::create_directories(folder / "origin" / "generated");
	CommitIn("origin", "generated/ids.h", "#define A 1\n", "chore: generated ids");
	Git({ "pull", "-q", "origin", "master" });
	std::filesystem::create_directories(Work() / "generated");
	WriteIn("work", "generated/ids.h", "#define A 2\n");
	WriteIn("work", "a.txt", "one\ntwo mine\nthree\n");
	Git({ "add", "." });
	Git({ "commit", "-q", "-m", "feat(a): ids and two" });
	WriteIn("origin", "generated/ids.h", "#define A 3\n");
	WriteIn("origin", "a.txt", "one\ntwo master\nthree\n");
	GitIn("origin", { "add", "." });
	GitIn("origin", { "commit", "-q", "-m", "feat: master side" });

	ReplaySetup setup;
	setup.conflictRules.push_back({ "generated/**", "master" });
	BranchReplay replay(Work(), setup);
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().conflict);
	const std::vector<ConflictFile> conflicts = replay.Conflicts();
	ASSERT_EQ(conflicts.size(), 2u);
	const ReplayResult rules = replay.ApplyRules();
	ASSERT_TRUE(rules.ok) << rules.problem;
	EXPECT_EQ(Read("generated/ids.h"), "#define A 3\n");
	ASSERT_EQ(replay.Conflicts().size(), 1u);
	ASSERT_TRUE(replay.Resolve("a.txt", ConflictChoice::Both).ok);
	EXPECT_EQ(Read("a.txt"), "one\ntwo master\ntwo mine\nthree\n");
	ASSERT_TRUE(replay.Continue().ok);
	EXPECT_TRUE(replay.Verify().ok);
}

TEST_F(BranchReplayTest, AbortPutsEverythingBack)
{
	CommitIn("work", "a.txt", "one\ntwo mine\nthree\n", "feat(a): change two");
	CommitIn("origin", "a.txt", "one\ntwo master\nthree\n", "feat(a): change two on master");
	const std::string oldHead = Git({ "rev-parse", "HEAD" });
	BranchReplay replay(Work());
	Prepare(replay);
	const std::string backup = replay.State().backupBranch;
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().conflict);

	const ReplayResult abort = replay.Abort();
	ASSERT_TRUE(abort.ok) << abort.problem;
	EXPECT_EQ(Git({ "branch", "--show-current" }), "feature");
	EXPECT_EQ(Git({ "rev-parse", "HEAD" }), oldHead);
	EXPECT_EQ(Git({ "rev-parse", backup }), oldHead);
	EXPECT_EQ(Git({ "branch", "--list", "feature-replay" }), "");
	EXPECT_EQ(Git({ "status", "--porcelain" }), "");
	EXPECT_EQ(Read("a.txt"), "one\ntwo mine\nthree\n");
	EXPECT_FALSE(replay.PickInProgress());
	EXPECT_FALSE(BranchReplay(Work()).State().Active());   // the state is gone, a new replay can start
}

TEST_F(BranchReplayTest, ADirtyTreeIsRefused)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	WriteIn("work", "b.txt", "half done\n");
	WriteIn("work", "notes.txt", "untracked\n");
	BranchReplay replay(Work());
	const ReplayResult check = replay.Check();
	EXPECT_FALSE(check.ok);
	EXPECT_NE(check.problem.find("Uncommitted changes in 1 file"), std::string::npos);
	EXPECT_NE(check.problem.find("b.txt"), std::string::npos);
	// Nothing writes without a verified backup.
	EXPECT_FALSE(replay.Start({}).ok);
	EXPECT_EQ(Git({ "branch", "--list", "feature-replay" }), "");
	Git({ "checkout", "--", "b.txt" });
	const ReplayResult clean = replay.Check();
	EXPECT_TRUE(clean.ok) << clean.problem;
	ASSERT_EQ(clean.notes.size(), 1u);   // the untracked file is mentioned, not refused
}

TEST_F(BranchReplayTest, TheBackupIsVerifiedAndNamesAreChecked)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	BranchReplay replay(Work());
	EXPECT_FALSE(replay.Backup("-D").ok);
	EXPECT_FALSE(replay.Backup("--force").ok);
	EXPECT_EQ(Git({ "for-each-ref", "refs/heads/-D", "refs/heads/--force" }), "");
	Git({ "branch", "taken" });
	EXPECT_FALSE(replay.Backup("taken").ok);
	const ReplayResult backup = replay.Backup("backup/mine");
	ASSERT_TRUE(backup.ok) << backup.problem;
	EXPECT_TRUE(replay.State().backupVerified);
	EXPECT_NE(backup.CommandText().find("git rev-parse feature backup/mine"), std::string::npos);
	EXPECT_EQ(Git({ "rev-parse", "backup/mine" }), Git({ "rev-parse", "feature" }));
	// The state survives a new engine on the same folder (a restart, a flow step).
	EXPECT_EQ(BranchReplay(Work()).State().backupBranch, "backup/mine");
	ASSERT_TRUE(replay.Fetch().ok);
	EXPECT_FALSE(replay.Start({}, "-x").ok);
	EXPECT_FALSE(replay.Start({}, "taken").ok);
	EXPECT_EQ(Git({ "branch", "--show-current" }), "feature");
}

TEST(RedSquirrelBranchReplay, NamesGlobsSetupAndSteps)
{
	EXPECT_FALSE(BranchNameProblem("-x").empty());
	EXPECT_FALSE(BranchNameProblem("a..b").empty());
	EXPECT_FALSE(BranchNameProblem("a b").empty());
	EXPECT_TRUE(BranchNameProblem("backup/feature-2026-11-11").empty());
	EXPECT_TRUE(PathMatchesGlob("src/generated/ids.h", "**/generated/**"));
	EXPECT_TRUE(PathMatchesGlob("generated/ids.h", "generated/**"));
	EXPECT_TRUE(PathMatchesGlob("ui/Form.Designer.cs", "*.Designer.cs"));
	EXPECT_FALSE(PathMatchesGlob("src/a.cpp", "src/*.h"));
	EXPECT_FALSE(PathMatchesGlob("src/deep/a.h", "src/*.h"));

	ReplayCommand command;
	command.arguments = { "commit", "-m", "two words", "--", "a.txt" };
	EXPECT_EQ(command.Line(), "git commit -m \"two words\" -- a.txt");

	std::string problem;
	const ReplaySetup setup = ReplaySetupFromJson(nlohmann::json::parse(R"({ "mainBranch": "main", "backupPattern": "safe/<branch>",
		"conflictRules": [ { "glob": "*.g.cs", "take": "master" } ], "build": ["cmake", "--build", "out"], "checklist": ["Run the machine test"] })"), problem);
	EXPECT_EQ(problem, "");
	EXPECT_EQ(setup.Upstream(), "origin/main");
	EXPECT_EQ(ConflictRuleFor(setup, "ui/View.g.cs"), "master");
	EXPECT_EQ(ConflictRuleFor(setup, "ui/View.cs"), "");
	ReplaySetupFromJson(nlohmann::json::parse(R"({ "build": "cmake --build out" })"), problem);
	EXPECT_NE(problem.find("must be a list"), std::string::npos);

	const std::string plain = ReplayMarkdown(setup, false, "feature/x");
	EXPECT_NE(plain.find("git fetch origin"), std::string::npos);
	EXPECT_NE(plain.find("origin/master..feature/x"), std::string::npos);
	EXPECT_NE(plain.find("which commits to skip"), std::string::npos);
	EXPECT_EQ(plain.find("## Setup"), std::string::npos);
	const std::string full = ReplayMarkdown(setup, true, "feature/x");
	EXPECT_NE(full.find("origin/main..feature/x"), std::string::npos);
	EXPECT_NE(full.find("git branch safe/feature/x"), std::string::npos);
	EXPECT_NE(full.find("cmake --build out"), std::string::npos);
	EXPECT_NE(full.find("- [ ] Run the machine test"), std::string::npos);
	EXPECT_NE(full.find("`*.g.cs`"), std::string::npos);
}

TEST_F(BranchReplayTest, TheCommandsRunTheStepsAndNeverPush)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("work", "c.txt", "c mine\n", "feat(c): change c");
	CommitIn("origin", "b.txt", "b mine\n", "feat(b): change b, picked on master");   // the same patch, another commit
	CommandRegistry registry({ "repo", Work() }, nullptr);
	AddReplayCommands(registry, Work(), folder / "UserData");
	const CommandCaller person{ "ui", CommandTier::Approve, {}, {} };
	const CommandCaller model{ "mcp:claude", CommandTier::Navigate, {}, {} };
	EXPECT_EQ(registry.Find("replay_backup")->tier, CommandTier::Approve);
	EXPECT_FALSE(registry.Run("replay_backup", Json::object(), model).error.empty());   // a model cannot write
	EXPECT_EQ(registry.Run("replay_check", Json::object(), model).error, "");
	EXPECT_EQ(registry.Run("replay_fetch", Json::object(), person).error, "");
	EXPECT_EQ(registry.Run("replay_backup", Json::object(), person).error, "");
	const CommandResult plan = registry.Run("replay_plan", Json::object(), model);
	ASSERT_EQ(plan.error, "");
	EXPECT_NE(plan.text.find("already in master (certain)"), std::string::npos) << plan.text;
	EXPECT_NE(plan.text.find("Suggested to skip: "), std::string::npos);
	EXPECT_FALSE(registry.Run("replay_start", { { "skip", "zzzz" } }, person).error.empty());
	EXPECT_EQ(registry.Run("replay_start", { { "skip", "suggested" } }, person).error, "");
	EXPECT_EQ(registry.Run("replay_pick", Json::object(), person).error, "");
	EXPECT_NE(registry.Run("replay_verify", Json::object(), model).text.find("Clean"), std::string::npos);
	EXPECT_NE(registry.Run("replay_push_command", Json::object(), model).text.find("git push -u origin feature-replay"), std::string::npos);
	EXPECT_NE(registry.Run("replay_steps", { { "with_setup", true } }, model).text.find("## Setup"), std::string::npos);
	EXPECT_EQ(registry.Find("replay_push"), nullptr);   // there is no command that pushes
	EXPECT_EQ(GitIn("origin", { "branch", "--list", "feature-replay" }), "");
}

TEST_F(BranchReplayTest, TheGuidedFlowAsksAtTheJudgmentsAndWaitsForApprovals)
{
	CommitIn("work", "a.txt", "one\ntwo mine\nthree\n", "feat(a): change two");
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("origin", "a.txt", "one\ntwo master\nthree\n", "feat(a): change two on master");
	FlowRegistry nodes;
	RegisterAgentNodes(nodes);
	std::unique_ptr<FlowGraph> flow;
	for (std::unique_ptr<FlowGraph>& candidate : MakeBuiltInFlows(nodes))
		if (candidate->name == kReplayGuidedFlowName)
			flow = std::move(candidate);
	ASSERT_TRUE(flow);
	CommandRegistry commands({ "repo", Work() }, nullptr);
	AddReplayCommands(commands, Work(), folder / "UserData");
	std::vector<std::string> names = ReplayWriteCommandNames();
	for (const Command* command : commands.List())
		if (command->tier == CommandTier::Navigate)
			names.push_back(command->name);
	ToolRegistry actions;
	AddCommandTools(actions, commands, names, { "flow", CommandTier::Approve, {}, {} });
	AgentServices services;
	services.caller = { "ui", CommandTier::Approve, {}, {} };
	services.actions = &actions;
	FlowContext context;
	context.services = &services;
	FlowRun run(*flow, context);
	run.Start();
	const auto waitsFor = [&run](const std::string& text)
	{
		run.WaitUntilStopped();
		EXPECT_EQ(run.Status(), RunStatus::Waiting) << run.Snapshot().message;
		EXPECT_NE(run.Snapshot().message.find(text), std::string::npos) << run.Snapshot().message;
	};
	waitsFor("Waiting for approval");
	EXPECT_EQ(Git({ "branch", "--list", "backup/*" }), "");   // nothing was written before the approval
	run.Decide(true);
	waitsFor("Which commits should be left out");
	run.Decide(true, "none");
	waitsFor("Waiting for approval");
	run.Decide(true);
	waitsFor("Resolve each file");
	{
		BranchReplay page(Work());   // the person resolves it, as on the Update branch page
		ASSERT_TRUE(page.Resolve("a.txt", ConflictChoice::Mine).ok);
		ASSERT_TRUE(page.MarkResolved("a.txt").ok);
	}
	run.Decide(true, "continue");
	run.WaitUntilStopped();
	ASSERT_EQ(run.Status(), RunStatus::Finished) << run.Snapshot().message;
	const std::string answer = run.Snapshot().values.at("answer");
	EXPECT_NE(answer.find("git push -u origin feature-replay"), std::string::npos);
	EXPECT_NE(answer.find("Clean"), std::string::npos);
	EXPECT_EQ(Read("a.txt"), "one\ntwo mine\nthree\n");
	EXPECT_EQ(GitIn("origin", { "branch", "--list", "feature-replay" }), "");
}

TEST_F(BranchReplayTest, WithoutASetupTheMainBranchIsFound)
{
	GitIn("origin", { "branch", "-m", "master", "main" });
	Git({ "fetch", "-q", "--prune", "origin" });
	Git({ "remote", "set-head", "origin", "--auto" });
	const BranchReplay replay(Work());
	EXPECT_EQ(replay.Setup().mainBranch, "main");
	EXPECT_EQ(replay.Upstream(), "origin/main");
}

TEST_F(BranchReplayTest, TheGitPlaceReadsTheRepositoryAndDeletesOnlyLocalBackups)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("work", "c.txt", "c mine\n", "fix(c): change c");
	Git({ "push", "-q", "-u", "origin", "feature" });
	CommitIn("work", "a.txt", "one\n", "feat(a): one line");
	WriteIn("work", "notes.txt", "untracked\n");
	Git({ "branch", "backup/feature-old" });
	Git({ "branch", "keep-me" });

	const GitOverview overview = ReadGitOverview(Work());
	ASSERT_TRUE(overview.repository);
	EXPECT_EQ(overview.branch, "feature");
	EXPECT_EQ(overview.upstream, "origin/feature");
	EXPECT_EQ(overview.ahead, 1);
	EXPECT_EQ(overview.behind, 0);
	ASSERT_EQ(overview.dirty.size(), 1u);
	EXPECT_EQ(overview.backups, std::vector<std::string>({ "backup/feature-old" }));

	std::string error;
	GitHistoryFilter filter;
	std::vector<GitLogEntry> history = ReadGitHistory(Work(), "origin/master", filter, error);
	ASSERT_EQ(error, "");
	ASSERT_EQ(history.size(), 3u);
	EXPECT_EQ(history[0].subject, "feat(a): one line");   // newest first
	filter.text = "FIX";
	history = ReadGitHistory(Work(), "origin/master", filter, error);
	ASSERT_EQ(history.size(), 1u);
	EXPECT_NE(ReadGitCommit(Work(), history[0].hash, error).find("+c mine"), std::string::npos);
	EXPECT_EQ(ReadGitCommit(Work(), "--output=x", error), "");
	EXPECT_TRUE(ReadGitHistory(Work(), "--all", filter, error).empty());

	const std::vector<GitBranchRow> branches = ReadGitBranches(Work(), error);
	const auto row = [&branches](const std::string& name) { return std::find_if(branches.begin(), branches.end(), [&name](const GitBranchRow& branch) { return branch.name == name; }); };
	ASSERT_NE(row("feature"), branches.end());
	EXPECT_TRUE(row("feature")->current);
	EXPECT_TRUE(row("backup/feature-old")->backup);
	EXPECT_TRUE(row("origin/feature")->remote);
	EXPECT_EQ(row("origin/HEAD"), branches.end());

	// Only a local backup/ branch goes; never another branch, a remote one or an option.
	EXPECT_NE(DeleteBackupBranch(Work(), "keep-me"), "");
	EXPECT_NE(DeleteBackupBranch(Work(), "origin/feature"), "");
	EXPECT_NE(DeleteBackupBranch(Work(), "-D"), "");
	EXPECT_NE(DeleteBackupBranch(Work(), "backup/none"), "");
	EXPECT_EQ(DeleteBackupBranch(Work(), "backup/feature-old"), "");
	EXPECT_EQ(Git({ "branch", "--list", "backup/*" }), "");
	EXPECT_NE(Git({ "branch", "--list", "keep-me" }), "");
	EXPECT_NE(GitIn("origin", { "branch", "--list", "feature" }), "");   // the server is untouched

	// The backup of a replay under way stays.
	BranchReplay replay(Work());
	Git({ "stash", "-u", "-q" });
	ASSERT_TRUE(replay.Backup("backup/live").ok);
	EXPECT_NE(DeleteBackupBranch(Work(), "backup/live"), "");
}

TEST_F(BranchReplayTest, TheConnectionsShowTheRemoteWithoutSecretsAndFetchSaysWhatWentWrong)
{
	EXPECT_EQ(StripCredentials("https://user:secret-token@dev.azure.com/org/project/_git/repo"), "https://dev.azure.com/org/project/_git/repo");
	EXPECT_EQ(StripCredentials("https://token@github.com/org/repo.git"), "https://github.com/org/repo.git");
	EXPECT_EQ(StripCredentials("git@github.com:org/repo.git"), "git@github.com:org/repo.git");
	EXPECT_EQ(StripCredentials("https://host/path/with@sign"), "https://host/path/with@sign");
	EXPECT_NE(FetchProblem("fatal: Authentication failed for 'https://host/x'").find("authentication needed: run a fetch once in your terminal"), std::string::npos);
	EXPECT_NE(FetchProblem("fatal: could not read Username for 'https://host': terminal prompts disabled").find("authentication needed"), std::string::npos);
	EXPECT_NE(FetchProblem("fatal: unable to access 'https://x/': Could not resolve host: x").find("cannot be reached"), std::string::npos);

	Git({ "remote", "set-url", "origin", (folder / "origin").string() });
	const GitOverview before = ReadGitOverview(Work());
	ASSERT_EQ(before.remotes.size(), 1u);
	EXPECT_EQ(before.remotes[0].name, "origin");
	CommitIn("origin", "c.txt", "c master\n", "feat(c): change c on master");
	const GitFetchResult fetched = FetchRemote(Work(), "origin");
	EXPECT_TRUE(fetched.ok) << fetched.output;
	EXPECT_EQ(Git({ "rev-parse", "origin/master" }), GitIn("origin", { "rev-parse", "master" }));
	EXPECT_FALSE(ReadGitOverview(Work()).lastFetch.empty());
	EXPECT_FALSE(FetchRemote(Work(), "-origin").ok);
	EXPECT_FALSE(FetchRemote(Work(), "nowhere").ok);
	const GitFetchResult stopped = FetchRemote(Work(), "origin", [] { return true; });
	EXPECT_TRUE(stopped.cancelled);
	Git({ "remote", "add", "broken", (folder / "missing").string() });
	const GitFetchResult broken = FetchRemote(Work(), "broken");
	EXPECT_FALSE(broken.ok);
	EXPECT_NE(broken.message.find("does not lead to a repository"), std::string::npos) << broken.output;
}

// ---- review fixes ------------------------------------------------------------------------------------------------------

TEST_F(BranchReplayTest, ANonAsciiConflictIsNeverDroppedAsDeleted)
{
	const std::string name = "\xC3\xBC-notiz.txt";   // ü-notiz.txt, UTF-8 as git prints it
	CommitIn("work", name, "mine\n", "feat(n): a note");
	CommitIn("origin", name, "master\n", "feat(n): the same note on master");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().conflict);
	const std::vector<ConflictFile> conflicts = replay.Conflicts();
	ASSERT_EQ(conflicts.size(), 1u);
	EXPECT_EQ(conflicts[0].path, name);
	EXPECT_FALSE(conflicts[0].deleted);   // both sides have it
	ASSERT_EQ(conflicts[0].hunks.size(), 1u);
	// Gone from the disk although both sides have it: not dropped from the index.
	std::filesystem::remove(Work() / std::filesystem::path(std::u8string(u8"ü-notiz.txt")));
	EXPECT_FALSE(replay.MarkResolved(name).ok);
	EXPECT_EQ(replay.Conflicts().size(), 1u);
	ASSERT_TRUE(replay.Resolve(name, ConflictChoice::Mine).ok);
	ASSERT_TRUE(replay.MarkResolved(name).ok);
	ASSERT_TRUE(replay.Continue().ok);
	EXPECT_EQ(Git({ "show", "HEAD:" + name }), "mine");
}

TEST_F(BranchReplayTest, MergeCommitsAreRefusedAndMissingWorkIsFound)
{
	Git({ "checkout", "-q", "-b", "sub" });
	CommitIn("work", "c.txt", "c sub\n", "feat(c): on a sub-branch");
	Git({ "checkout", "-q", "feature" });
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	Git({ "merge", "-q", "--no-ff", "-m", "Merge sub", "sub" });
	CommitIn("origin", "a.txt", "one\n", "feat(a): master moves");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	const ReplayResult listed = replay.List(commits);
	ASSERT_TRUE(listed.ok);
	ASSERT_FALSE(listed.notes.empty());
	EXPECT_NE(listed.notes[0].find("merge commit"), std::string::npos);
	const ReplayResult start = replay.Start(commits);
	EXPECT_FALSE(start.ok);
	EXPECT_NE(start.problem.find("merge commit"), std::string::npos);
	EXPECT_EQ(Git({ "branch", "--show-current" }), "feature");
}

TEST_F(BranchReplayTest, VerifyFindsWorkASkipLeftBehind)
{
	CommitIn("work", "b.txt", "b one\n", "feat(b): first");
	CommitIn("work", "b.txt", "b two\n", "feat(b): second");
	CommitIn("origin", "a.txt", "one\n", "feat(a): master moves");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	commits[1].skip = true;   // a wrong skip: master does not have it
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().ok);
	const ReplayResult verify = replay.Verify();
	EXPECT_FALSE(verify.ok);
	EXPECT_NE(verify.problem.find("not on the new branch (b.txt)"), std::string::npos) << verify.problem;
}

TEST_F(BranchReplayTest, GitRunsUntranslatedAndCredentialsAreHidden)
{
#ifndef _WIN32
	const ProcessResult shown = RunProcess("sh", { "-c", "echo $LC_ALL-$LANGUAGE" }, Work(), {}, std::chrono::seconds(10), { { "LC_ALL", "C" }, { "LANGUAGE", "C" } });
	EXPECT_EQ(shown.output, "C-C\n");
#endif
	EXPECT_EQ(HideCredentials("fatal: unable to access 'https://user:tok3n@host/org/x.git/' and http://abc@h2/y"),
		"fatal: unable to access 'https://host/org/x.git/' and http://h2/y");
	EXPECT_EQ(StripCredentials("https://user:tok3n@host/org/x.git"), "https://host/org/x.git");
}

TEST_F(BranchReplayTest, AbortLeavesAPersonsOwnCherryPickAlone)
{
	CommitIn("origin", "a.txt", "one\ntwo master\nthree\n", "feat(a): master");
	Git({ "fetch", "-q", "origin" });
	CommitIn("work", "a.txt", "one\ntwo mine\nthree\n", "feat(a): mine");
	EXPECT_FALSE(RunProcess("git", { "cherry-pick", "origin/master" }, Work()).Succeeded());   // the person's own, stopped on a conflict
	const ReplayResult abort = BranchReplay(Work()).Abort();
	EXPECT_TRUE(abort.ok);
	EXPECT_EQ(abort.summary, "Nothing to undo");
	EXPECT_TRUE(RunProcess("git", { "rev-parse", "--verify", "--quiet", "CHERRY_PICK_HEAD" }, Work()).Succeeded());   // still theirs
}

TEST_F(BranchReplayTest, AbortAfterTheBranchMovedKeepsTheNewCommitAndTheBackup)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	BranchReplay replay(Work());
	Prepare(replay);
	const std::string backup = replay.State().backupBranch;
	const std::string backupHead = replay.State().originalHead;
	CommitIn("work", "c.txt", "c later\n", "feat(c): made after the backup");
	const std::string moved = Git({ "rev-parse", "HEAD" });
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	const ReplayResult start = replay.Start(commits);   // the branch moved: refused
	EXPECT_FALSE(start.ok);
	EXPECT_NE(start.problem.find("moved"), std::string::npos);
	const ReplayResult abort = replay.Abort();
	ASSERT_TRUE(abort.ok) << abort.problem;
	ASSERT_FALSE(abort.notes.empty());
	EXPECT_EQ(Git({ "rev-parse", "HEAD" }), moved);
	EXPECT_EQ(Git({ "rev-parse", backup }), backupHead);
	EXPECT_FALSE(BranchReplay(Work()).State().Active());
}

TEST_F(BranchReplayTest, PicksAndVerifyRefuseWhenTheBranchMovedOrIsAnother)
{
	CommitIn("work", "b.txt", "b mine\n", "feat(b): change b");
	CommitIn("work", "c.txt", "c mine\n", "feat(c): change c");
	CommitIn("origin", "a.txt", "one\n", "feat(a): master moves");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickNextGroup().ok);
	CommitIn("work", "d.txt", "d\n", "chore: someone else's commit");
	const ReplayResult next = replay.PickNextGroup();
	EXPECT_FALSE(next.ok);
	EXPECT_NE(next.problem.find("moved"), std::string::npos);
	Git({ "reset", "-q", "--hard", "HEAD~1" });
	ASSERT_TRUE(replay.PickAll().ok);
	Git({ "checkout", "-q", "feature" });
	const ReplayResult verify = replay.Verify();
	EXPECT_FALSE(verify.ok);
	EXPECT_NE(verify.problem.find("not feature-replay"), std::string::npos) << verify.problem;
	Git({ "checkout", "-q", "feature-replay" });
	EXPECT_TRUE(replay.Verify().ok);
}

TEST_F(BranchReplayTest, InARevertChainTheFirstCommitStays)
{
	CommitIn("work", "d.txt", "debug\n", "feat(d): add d");
	Git({ "revert", "--no-edit", "HEAD" });
	Git({ "revert", "--no-edit", "HEAD" });
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_EQ(commits.size(), 3u);
	EXPECT_EQ(commits[0].reason, SkipReason::None);   // A stays
	EXPECT_EQ(commits[1].reason, SkipReason::RevertPair);
	EXPECT_EQ(commits[2].reason, SkipReason::RevertPair);
}

TEST_F(BranchReplayTest, KeepBothKeepsLineEndsAndOrderedMarkersDecide)
{
	CommitIn("origin", "w.txt", "one\r\ntwo\r\nthree", "chore: windows file");
	Git({ "pull", "-q", "origin", "master" });
	CommitIn("work", "w.txt", "one\r\ntwo mine\r\nthree", "feat(w): mine");
	CommitIn("origin", "w.txt", "one\r\ntwo master\r\nthree", "feat(w): master");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().conflict);
	ASSERT_TRUE(replay.Resolve("w.txt", ConflictChoice::Both).ok);
	EXPECT_EQ(Read("w.txt"), "one\r\ntwo master\r\ntwo mine\r\nthree");   // CRLF kept, no newline added at the end
	EXPECT_EQ(replay.Conflicts().size(), 1u);   // not marked resolved by itself

	// A lone ======= is text (a Markdown underline); only the ordered triple is a conflict.
	WriteIn("work", "w.txt", "Title\n=======\ntext\n");
	EXPECT_TRUE(replay.MarkResolved("w.txt").ok);
	EXPECT_TRUE(replay.Continue().ok);
}

TEST_F(BranchReplayTest, MarkResolvedAnywayAfterTheMarkersAreChecked)
{
	CommitIn("work", "a.txt", "one\ntwo mine\nthree\n", "feat(a): mine");
	CommitIn("origin", "a.txt", "one\ntwo master\nthree\n", "feat(a): master");
	BranchReplay replay(Work());
	Prepare(replay);
	std::vector<ReplayCommit> commits;
	ASSERT_TRUE(replay.List(commits).ok);
	ASSERT_TRUE(replay.Start(commits).ok);
	ASSERT_TRUE(replay.PickAll().conflict);
	WriteIn("work", "a.txt", "<<<<<<< kept on purpose\na\n=======\nb\n>>>>>>> example\n");
	EXPECT_FALSE(replay.MarkResolved("a.txt").ok);
	EXPECT_TRUE(replay.MarkResolved("a.txt", true).ok);
}
