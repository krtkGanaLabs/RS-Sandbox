#pragma once

// The agent branch (Phase 3, step 1): a Task job makes its own local branch agent/<job>-<id> in its own git worktree under the app
// data folder, one commit per step, and the person reviews the commits (Accept, Skip, Edit message) and merges the branch
// themselves. The person's HEAD, index and working copy are never touched: only rev-parse, show-ref, symbolic-ref, status,
// worktree add/remove/prune/list and branch -D of the agent's own branch run in the person's folder; everything else runs with the
// agent worktree as the working folder. No merge, no push, no fetch, no remote. Git runs as an argument list (no shell). Every
// function here blocks on git: call it from the Background lane of the task hub, never from a frame. Plan: docs/plans/agentbranch.md.

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

#include "RedSquirrelAgentExecutor.h"
#include "RedSquirrelAgentPacket.h"

namespace redsquirrel
{
	enum class AgentReview { Unreviewed, Accepted, Skipped, Edited };
	const char* AgentReviewName(AgentReview review);   // "unreviewed", "accepted", "skipped", "edited"

	// One card: a commit the job made. The change id (c1, c2, ...) is stable; the sha changes when the branch is rebuilt.
	struct AgentCommitRecord
	{
		std::string changeId;
		std::string sha;          // full; of the commit on the agent branch now (the last one it had when skipped)
		std::string subject;
		std::string body;         // the "why" the executor wrote
		std::string why;          // the step's journal note
		std::string testsRun;     // "StubTests: 1 passed"; empty: not run
		std::string testsResult;  // passed, failed, not run
		std::vector<std::string> files;
		int added = 0;
		int removed = 0;
		AgentReview review = AgentReview::Unreviewed;
	};

	// The job record: what the person reviewed lives here, not in git.
	struct AgentJobRecord
	{
		int version = 1;
		std::string id;            // 6 hex, new for every job
		std::string startFrom;     // a branch or revision the agent branch starts from (Fix this: the reviewed branch); empty: the person's HEAD. Not saved.
		std::string slug;          // [a-z0-9-], at most 24 characters
		std::string packetContentId;
		std::string title;
		std::string repoRoot;      // UTF-8
		std::string baseBranch;    // the person's branch when the first change was made ("(detached HEAD)" when none)
		std::string baseCommit;    // full sha
		std::string branch;        // agent/<slug>-<id>
		std::string worktree;      // UTF-8 path; empty until the first change
		std::string status = "Running";   // Running, Waiting for you, Done, Stopped, Failed
		int step = 0;
		int totalSteps = 0;
		std::vector<AgentCommitRecord> commits;
		bool worktreeRemoved = false;
		bool branchDeleted = false;
		std::string previousTip;   // the branch tip before the last rewrite; also kept as refs/agent/<slug>-<id>/undo
		std::string error;
		std::int64_t startedAt = 0;   // seconds since the epoch, for the history list

		std::string Name() const { return slug + "-" + id; }
		int Count(AgentReview review) const;
		int Live() const;          // commits not skipped (the commits on the agent branch)
		bool Finished() const { return (status == "Done" || status == "Stopped" || status == "Failed"); }
		// Unreviewed commits Home counts: those of a job that is over. While a job still steps, its latest commit belongs to the confirm card.
		int Waiting() const { return (Finished() ? Count(AgentReview::Unreviewed) : 0); }
	};
	nlohmann::json AgentJobToJson(const AgentJobRecord& record);
	bool AgentJobFromJson(const nlohmann::json& json, AgentJobRecord& record);

	// ---- git ---------------------------------------------------------------------------------------------------------------

	struct AgentGitRun
	{
		bool ok = false;
		int exitCode = -1;
		std::string output;   // stdout, without the trailing line end
		std::string errors;
		std::string Text() const { return (errors.empty() ? output : (output.empty() ? errors : output + "\n" + errors)); }
	};
	// git with these arguments in this folder: no shell, no pager, no prompt, messages in English. The one place that starts git.
	AgentGitRun AgentGit(const std::filesystem::path& folder, const std::vector<std::string>& arguments, std::chrono::seconds timeout = std::chrono::seconds(60),
		const std::string& input = std::string());

	// How many git processes this thread started and how long they took in all (read before and after a step to tell where the time went).
	struct AgentGitStats
	{
		int calls = 0;
		double seconds = 0.0;
	};
	AgentGitStats AgentGitThreadStats();

	// What the person sees of their own folder; equal before and after a job (the test and the state key compare it).
	struct AgentUserState
	{
		std::string branch;   // "(detached HEAD)" when none
		std::string head;
		std::string status;   // git status --porcelain
		bool Valid() const { return !head.empty(); }
		bool operator==(const AgentUserState& other) const { return (branch == other.branch && head == other.head && status == other.status); }
		bool operator!=(const AgentUserState& other) const { return !(*this == other); }
	};
	AgentUserState AgentReadUserState(const std::filesystem::path& repoRoot);

	// ---- names and places ----------------------------------------------------------------------------------------------------

	std::string AgentSlug(const std::string& title);    // lower case [a-z0-9-], at most 24 characters, never empty ("task")
	std::string AgentNewId(const std::string& seed);    // 6 hex; never the same twice in a process
	std::string AgentRepoKey(const std::filesystem::path& repoRoot);   // folder name + "-" + 8 hex of the hash of the full path
	std::filesystem::path AgentRepoFolder(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot);   // <data>/agent/<repo-key>
	std::filesystem::path AgentWorktreePath(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot, const std::string& slug, const std::string& id);
	bool AgentIsInside(const std::filesystem::path& parent, const std::filesystem::path& child);   // after resolving symlinks and ..; case-blind on Windows

	// ---- the worktree ---------------------------------------------------------------------------------------------------------

	struct AgentOutcome
	{
		bool ok = false;
		std::string problem;   // a plain sentence when not ok
	};

	// The first change of a job: the checks (readable HEAD, free branch name, a place outside the repository and its worktrees), then
	// git worktree add -b <branch> <path> <the person's commit>. record.repoRoot, slug and id are set by the caller; the rest is filled.
	// On any refusal nothing is created.
	AgentOutcome AgentCreateWorktree(const std::filesystem::path& dataFolder, AgentJobRecord& record);

	struct AgentCommitSpec
	{
		std::string subject;
		std::string body;                                          // the why
		std::string why;                                           // journal note
		std::string testsRun;
		std::string testsResult = "not run";
		std::vector<std::pair<std::string, std::string>> files;   // repository-relative path, new content
	};
	// Writes the files inside the worktree (each path checked with InsideRoot), stages them and makes one commit there, with the
	// trailer "Agent-Job: <slug>-<id>". Adds the card to the record.
	AgentOutcome AgentMakeCommit(AgentJobRecord& record, const AgentCommitSpec& spec);
	// Phase 3 step 3: the same commit for files a tool already wrote inside the worktree (file.write, file.patch): stages exactly these
	// paths (each checked with InsideRoot again, never .git) and commits. spec.files is not used.
	AgentOutcome AgentCommitWritten(AgentJobRecord& record, const AgentCommitSpec& spec, const std::vector<std::string>& paths);
	// The shared tail: git add, git commit with the trailer, the card. Public only because both entry points above call it.
	AgentOutcome CommitStaged(AgentJobRecord& record, const AgentCommitSpec& spec, const std::vector<std::string>& staged);

	struct AgentBranchFacts
	{
		bool branchExists = false;
		bool worktreeExists = false;
		int commitsBeyondBase = 0;
		std::vector<std::string> shas;       // oldest first
		std::vector<std::string> subjects;   // oldest first
	};
	AgentBranchFacts AgentReadFacts(const AgentJobRecord& record);

	// ---- review -----------------------------------------------------------------------------------------------------------------

	void AgentAccept(AgentJobRecord& record, std::size_t card);
	// Accept all (the review card of a finished job): every undecided commit becomes Accepted; no git change. A commit whose tests failed is not accepted
	// this way (it keeps its own "Accept anyway"). Returns how many were accepted.
	int AgentAcceptAll(AgentJobRecord& record);
	// Undecided commits whose tests did not fail: what "Accept all" would accept.
	int AgentAcceptAllCount(const AgentJobRecord& record);

	struct AgentRewrite
	{
		std::set<std::size_t> skip;                         // card indexes (0-based) to drop from the branch
		std::map<std::size_t, std::string> subjects;        // card index -> new subject line (the body and the trailer stay)
	};
	struct AgentRewriteOutcome
	{
		bool ok = false;
		bool conflict = false;
		std::string problem;
		std::size_t conflictCard = 0;                   // the card whose commit could not be applied
		std::vector<std::string> conflictFiles;
		std::string conflictHunk;                       // the first conflict hunk, as git wrote it
		std::set<std::size_t> together;                 // the skip set plus the conflicting card: what "Skip together" asks for
	};
	// Skip and Edit: the agent branch is rebuilt inside the agent worktree on a temporary branch (cherry-pick, oldest first), then the
	// branch moves to its tip and the temporary branch goes. A conflict aborts the cherry-pick, deletes the temporary branch and leaves
	// the agent branch exactly as it was (its sha is checked before and after); nothing is resolved for the person.
	AgentRewriteOutcome AgentRewriteBranch(AgentJobRecord& record, const AgentRewrite& request);

	// ---- end of a job -----------------------------------------------------------------------------------------------------------

	// Discard job: git worktree remove --force, then prune. The branch and its commits stay.
	AgentOutcome AgentDiscardWorktree(AgentJobRecord& record);
	// Delete branch (a separate, confirmed action): git branch -D of the agent branch and its undo ref. Refused while the worktree is
	// there, and refused for the person's own checked-out branch.
	AgentOutcome AgentDeleteBranch(AgentJobRecord& record);
	// "git merge agent/<slug>-<id>": shown and copied, never run.
	std::string AgentMergeCommand(const AgentJobRecord& record);
	// On app start: git worktree prune for a record whose folder is gone.
	void AgentPruneRecord(AgentJobRecord& record);

	// ---- records on disk --------------------------------------------------------------------------------------------------------

	std::filesystem::path AgentRecordFile(const std::filesystem::path& dataFolder, const AgentJobRecord& record);
	bool AgentSaveRecord(const std::filesystem::path& dataFolder, const AgentJobRecord& record, std::string& error);
	std::vector<AgentJobRecord> AgentLoadRecords(const std::filesystem::path& dataFolder, const std::filesystem::path& repoRoot);   // oldest first

	// ---- the Task job -----------------------------------------------------------------------------------------------------------

	struct AgentTaskStep
	{
		std::string title;
		AgentCommitSpec commit;
	};
	// The scripted Task executor's plan (do "agent.stub_task commits=N"): step n changes src/Stub<n>.cpp, makes the commit
	// "feat(stub): change <n>" with a body and a passing test run "StubTests: 1 passed". No model.
	std::vector<AgentTaskStep> AgentStubSteps(int commits, const std::string& jobName = {});   // jobName: written into each file, so a later job's change is never already in the branch

	// A Task packet for the branch the person is on (title, the person's notes, origin); the content id is set.
	AgentPacket AgentMakeTaskPacket(const std::string& repository, const std::string& branch, const std::string& title, const std::string& notes, int steps);

	// One step: the first call makes the worktree (checks first), every call makes one commit and then the job waits for the person
	// ("Waiting for you") or, after the last step, is Done. The result is reported the way every executor reports it: Step, Commit and
	// Journal events on the job core (the Send to job view reads them), and a terminal event at the end. A refusal fails the job.
	// finishAtLast false: after the last step the job still waits for the person (a Jobs-place job keeps its confirm card there); the job's
	// owner ends it with AgentFinishJob.
	AgentOutcome AgentRunStep(AgentJobRecord& record, const std::filesystem::path& dataFolder, const AgentTaskStep& step, JobCore& core, bool finishAtLast = true);
	// The job's owner ends it: status Done, Stopped or Failed (error: the reason of a failure). The commits so far stay for review.
	void AgentFinishJob(AgentJobRecord& record, JobCore& core, const std::string& status, const std::string& error);
	// Stop here: the job ends as Stopped; the commits so far stay for review.
	void AgentStopJob(AgentJobRecord& record, JobCore& core);
}
