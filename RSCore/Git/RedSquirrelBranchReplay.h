#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	struct ProcessResult;

	// Replays a branch onto the latest main branch when the main branch moved underneath it (a squashed pull request,
	// a rewrite): back the branch up, start a new branch at the remote's main branch and cherry-pick the person's own
	// commits onto it, oldest first, in groups. Every step is one call that returns what it ran and what git said.
	// Rules kept here: nothing starts on a working tree with uncommitted changes; the backup branch is made and its hash
	// compared before anything writes; any failure can be undone with Abort, which leaves the repository as it was
	// (the original branch checked out at its commit, the backup kept); nothing is ever pushed, the push command is only
	// shown. Git runs with argument lists, never a shell line; names that start with '-' are refused. Every call blocks,
	// so call it off the UI thread.

	// Every scheme://user:secret@ in a text without what signs in, for anything shown or logged.
	std::string HideCredentials(const std::string& text);

	// One git call: the arguments after "git" as run, what it printed (stdout and stderr), and whether it worked.
	struct ReplayCommand
	{
		std::string program = "git";   // the setup's build and test commands run their own program
		std::vector<std::string> arguments;
		std::string output;
		int exitCode = -1;
		bool ok = false;
		std::string Line() const;   // "git fetch origin", an argument with a space or a quote in double quotes
	};

	enum class ReplayStep { Check, Fetch, Backup, List, Start, Pick, Verify, Push };
	constexpr int kReplayStepCount = 8;
	const char* ReplayStepName(ReplayStep step);    // "check", "fetch", "backup", "list", "start", "pick", "verify", "push"
	const char* ReplayStepTitle(ReplayStep step);   // "Check the repository", ...

	struct ReplayResult
	{
		ReplayStep step = ReplayStep::Check;
		bool ok = false;
		std::string summary;     // what happened, in one line
		std::string problem;     // why it stopped; empty when it worked
		std::vector<std::string> notes;   // things to know that did not stop it (untracked files, an empty pick skipped)
		std::vector<ReplayCommand> commands;
		bool conflict = false;   // a pick stopped on a conflict: Conflicts() has the files
		std::string CommandText() const;   // the command lines, one per line
		std::string OutputText() const;    // "$ line" and its output, per command
		nlohmann::json ToJson() const;
	};

	// Why a commit might not need replaying.
	enum class SkipReason { None, InMaster, MaybeSquashed, RevertPair };
	const char* SkipReasonText(SkipReason reason);   // "already in master (certain)", "maybe squashed (check)", "add/revert pair"
	const char* SkipReasonName(SkipReason reason);   // "", "in_master", "maybe_squashed", "revert_pair"

	struct ReplayCommit
	{
		std::string hash;
		std::string shortHash;
		std::string subject;
		std::vector<std::string> files;
		SkipReason reason = SkipReason::None;
		std::string because;   // what matched: the master commit, or the other half of the pair
		bool skip = false;     // the suggestion; the person decides
		int group = 0;         // consecutive picked commits that touch the same files share a group (1, 2, ...); 0 when skipped
	};

	// One conflicted region of a file. Ours is the new branch (the main branch's side), theirs the commit being picked (mine).
	struct ConflictHunk
	{
		int line = 0;   // 1-based line of the "<<<<<<<" marker
		std::string ours;
		std::string base;
		std::string theirs;
	};

	struct ConflictFile
	{
		std::string path;
		std::vector<ConflictHunk> hunks;
		bool markersLeft = false;   // the file still has conflict markers
		bool deleted = false;       // one side deleted it (no hunks to show)
		std::string rule;           // what the setup's rule for this path takes: "master", "mine" or empty
	};

	enum class ConflictChoice { Master, Mine, Both };

	struct ReplayConflictRule
	{
		std::string glob;   // "generated/**", "*.Designer.cs": * within a folder, ** over folders, ? one character
		std::string take;   // "master" or "mine"
	};

	// The per-repository setup: <repository>/.redsquirrel/replay.json (the team's), else UserData/replay.json
	// ({ "repositories": { "<folder>": { ... } } }, yours). Without either, the defaults below.
	struct ReplaySetup
	{
		std::string remote = "origin";
		std::string mainBranch = "master";
		std::string backupPattern = "backup/<branch>-<date>";   // <branch>, <date> (YYYY-MM-DD)
		std::string newBranchPattern = "<branch>-replay";
		std::vector<ReplayConflictRule> conflictRules;
		std::vector<std::string> buildCommand;   // a program and its arguments, never a shell line
		std::vector<std::string> testCommand;
		std::vector<std::string> checklist;      // what to look at before pushing, as the person wrote it
		std::string source;                      // the file it came from; empty for the defaults
		std::string Upstream() const { return (remote + "/" + mainBranch); }
	};
	ReplaySetup ReplaySetupFromJson(const nlohmann::json& json, std::string& problem);
	nlohmann::json ReplaySetupToJson(const ReplaySetup& setup);
	ReplaySetup ReadReplaySetup(const std::filesystem::path& root, const std::filesystem::path& userDataFolder, std::string& problem);
	bool PathMatchesGlob(const std::string& path, const std::string& glob);
	// The rule's side for a path: "master", "mine" or empty when no rule matches (the first match wins).
	std::string ConflictRuleFor(const ReplaySetup& setup, const std::string& path);
	// Why a branch name cannot be used; empty when it can. Refuses a name that starts with '-'.
	std::string BranchNameProblem(const std::string& name);

	// What a replay knows between steps. Kept in the repository's git folder (not the working tree), so the page, a flow
	// and a restart continue the same replay.
	struct ReplayState
	{
		std::string originalBranch;
		std::string originalHead;
		std::string backupBranch;
		bool backupVerified = false;
		std::string base;        // the remote main branch's commit the new branch starts at
		std::string newBranch;
		bool started = false;    // the new branch exists and is checked out
		std::vector<std::string> picks;        // the commits to pick, oldest first
		std::vector<std::string> pickSubjects;
		std::vector<std::vector<std::string>> pickFiles;
		std::vector<int> groups;               // per pick
		std::size_t picked = 0;                // how many of picks are on the new branch
		std::size_t groupEnd = 0;              // the end of the group being picked
		std::vector<std::string> skipped;      // the commits the person left out
		std::string head;                      // the new branch's commit after the last pick, to tell when something else moved it
		nlohmann::json setup;                  // the setup as it was at the backup
		bool Active() const { return !originalBranch.empty(); }
		bool Done() const { return (started && picked >= picks.size()); }
		nlohmann::json ToJson() const;
		static ReplayState FromJson(const nlohmann::json& json);
	};

	class BranchReplay
	{
	public:
		explicit BranchReplay(std::filesystem::path root, ReplaySetup setup = ReplaySetup());

		const ReplaySetup& Setup() const { return setup; }
		const ReplayState& State() const { return state; }
		const std::filesystem::path& Root() const { return root; }
		std::string Upstream() const { return setup.Upstream(); }
		static std::string BackupNameFor(const ReplaySetup& setup, const std::string& branch);
		static std::string NewBranchFor(const ReplaySetup& setup, const std::string& branch);
		std::string SuggestedBackupName(const std::string& branch) const;
		std::string SuggestedNewBranch(const std::string& branch) const;
		std::string CurrentBranch() const;

		// 1. The right repository, a branch (not the main branch, not detached), a clean working tree, nothing half done.
		ReplayResult Check(const std::string& expectedBranch = std::string());
		// 2. git fetch <remote>: only the remote's branches move.
		ReplayResult Fetch();
		// 3. A backup branch at the current commit, its hash compared with the branch's. Starts the replay's state.
		ReplayResult Backup(const std::string& name = std::string());
		// 4. The own commits (first parent, no merges, oldest first) with skip suggestions and groups. Reads only.
		ReplayResult List(std::vector<ReplayCommit>& commits);
		// 5. The person's choice: the commits not skipped, in order, are the picks; then a new branch at the remote main
		// branch, checked out, HEAD compared with it.
		ReplayResult Start(const std::vector<ReplayCommit>& choice, const std::string& newBranch = std::string());
		// 6. Cherry-picks the next group (oldest first); stops on a conflict. PickAll goes on group by group.
		ReplayResult PickNextGroup();
		ReplayResult PickAll();
		bool PickInProgress() const;   // a cherry-pick waits for its conflicts
		std::string ConflictCommit() const;   // the commit that stopped, when PickInProgress
		std::vector<ConflictFile> Conflicts() const;
		ReplayResult Resolve(const std::string& path, ConflictChoice choice);
		ReplayResult ApplyRules();     // every conflicted file a setup rule matches
		// anyway: also when the file still looks like it has conflict markers (the person checked it).
		ReplayResult MarkResolved(const std::string& path, bool anyway = false);
		// Adds the files without markers, continues the cherry-pick (git -c core.editor=true cherry-pick --continue) and
		// picks the remaining groups.
		ReplayResult Continue(bool pickRest = true);
		// Back to how it was: the cherry-pick aborted, the original branch checked out at its commit, the new branch deleted,
		// the backup kept.
		ReplayResult Abort();
		// 7. A clean working tree, HEAD on the remote main branch, and the diff against it only in the picked commits' files.
		ReplayResult Verify();
		// Runs the setup's build or test command in the repository folder (an argument list, no shell).
		ReplayResult RunConfigured(bool tests, std::chrono::seconds timeout = std::chrono::seconds(1800));
		// 8. The command to push, for the person to copy. RedSquirrel never runs it.
		std::string PushCommand() const;
		// Stops a fetch or the picks between groups when it says so (the task hub's Stop).
		void SetCancel(std::function<bool()> cancel) { cancelled = std::move(cancel); }
		// Forgets a finished or aborted replay (the branches stay).
		void Forget();

	private:
		ProcessResult RunGit(const std::vector<std::string>& arguments, std::chrono::seconds timeout) const;
		ReplayCommand Git(const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60)) const;
		ReplayCommand Run(ReplayResult& result, const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60)) const;
		std::string Value(const std::vector<std::string>& arguments) const;   // trimmed stdout, empty on failure
		std::vector<std::string> Unmerged() const;
		std::filesystem::path StateFile() const;
		void Load();
		bool Save() const;
		std::set<int> Stages(const std::string& path) const;   // the index stages of an unmerged path (1 base, 2 ours, 3 theirs)
		bool OnDisk(const std::string& path) const;
		std::string HeadProblem(const std::string& branch, const std::string& head) const;
		ReplayResult PickFrom(ReplayResult result, const ReplayCommand& run);
		bool WasEmptyPick(const ReplayCommand& run) const;

		std::filesystem::path root;
		ReplaySetup setup;
		ReplayState state;
		std::function<bool()> cancelled;
	};

	// The steps as Markdown for a colleague or a model to follow outside the app: the commands, the two judgment points
	// (what to skip, how to resolve a conflict), and with the setup its names, rules, build and test commands and checklist.
	std::string ReplayMarkdown(const ReplaySetup& setup, bool withSetup, const std::string& branch = std::string());
}
