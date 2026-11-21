#pragma once

// Merge agent branch (Phase 3, step 5b): bringing the agent's work into the person's branch. Everything happens in the agent worktree, on a merge
// branch agent/<job>-merge that starts at the tip of the branch the person has checked out NOW; the person's checkout and index are not touched
// until the very last step, the Confirm card's move, which is a fast-forward of the person's branch and nothing else. Nothing is ever pushed or
// fetched. This file is the git side and the rules: the checks, merge begin / resolve / commit / abort in the worktree (the merge tools of the
// registry call these), the v1 conflict rules (whitespace, identical change, include order; anything else is "Needs you"), the facts the UI
// shows, and the move. Every function that runs git blocks: call it from the Background lane, never from a frame. Plan: docs/plans/mergeflow.md.

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "RedSquirrelAgentBranch.h"

namespace redsquirrel
{
	// ---- the rules (pure) -----------------------------------------------------------------------------------------------------

	// One conflict hunk of a file: the lines of both sides (line ends kept) and the lines around it that are part of the same block.
	struct AgentMergeHunk
	{
		std::vector<std::string> ours;      // the target's side
		std::vector<std::string> theirs;    // the agent's side
		std::vector<std::string> before;    // the lines just before the hunk (up to 8), for the order of an include block
		std::vector<std::string> after;     // the lines just after it
	};
	struct AgentMergeHunkResult
	{
		bool covered = false;
		std::string rule;                   // identical-change, whitespace, import-order
		std::string reason;                 // "only whitespace differs"
		std::vector<std::string> lines;     // what replaces the hunk
	};
	// The first rule that covers the hunk: identical-change (the sides are the same text), whitespace (they differ only in spaces, tabs, line
	// ends or blank lines: the target's side stays), import-order (only #include / using / import lines: the union, sorted the way the block
	// around it is sorted; no clear order: not covered).
	AgentMergeHunkResult AgentMergeApplyRules(const AgentMergeHunk& hunk);

	struct AgentMergeTextResult
	{
		bool resolved = false;
		std::string text;                   // the file with every hunk replaced
		std::string rule;                   // the rules used, "whitespace" or "whitespace, import-order"
		std::string reason;
		std::string unresolved;             // when not resolved: why ("a hunk no rule covers", "conflict markers could not be read")
		std::string firstHunk;              // the first hunk as git wrote it (at most 40 lines)
		int hunks = 0;
	};
	// A conflicted file's text: every hunk must be covered by a rule or the file counts as unresolved (no half files).
	AgentMergeTextResult AgentMergeResolveText(const std::string& conflicted);

	// ---- the merge in the agent worktree ---------------------------------------------------------------------------------

	struct AgentMergeContext
	{
		std::filesystem::path worktree;     // the agent worktree: the working folder of every call but the person-side reads
		std::filesystem::path personRepo;   // the person's folder: only read here (rev-parse, symbolic-ref, status, show-ref, merge-base)
		std::string job;                    // <slug>-<id>
		std::string agentBranch;            // agent/<job>
	};

	struct AgentMergeCheck
	{
		bool ok = false;
		std::string problem;                // "Your repository is not on a branch", "The agent branch is missing" ...
		bool nothingToMerge = false;
		std::string targetName;             // the branch the person has checked out now
		std::string targetTip;              // full sha, read once
		std::string agentTip;
		int agentCommits = 0;               // commits of the agent branch that the target does not have
		std::string mergeBranch;            // agent/<job>-merge, or -merge-2 ... : the first free name
	};
	AgentMergeCheck AgentMergeCheckBranches(const AgentMergeContext& context);

	struct AgentMergeConflict
	{
		std::string path;
		std::string kind;                   // content, both added, deleted by us, deleted by the agent
		std::string firstHunk;
	};
	struct AgentMergeBegin
	{
		bool ok = false;
		std::string problem;
		bool nothingToMerge = false;        // the agent branch is already in the target
		bool clean = false;
		std::string mergeBranch;
		std::vector<AgentMergeConflict> conflicts;
	};
	// Creates mergeBranch at targetTip (by sha) in the worktree and runs "merge --no-ff --no-commit" of the job's agent branch there. Refuses a
	// merge branch name that is not this job's, an existing one, a target that is not a local branch at that tip, a dirty worktree.
	AgentMergeBegin AgentMergeBeginMerge(const AgentMergeContext& context, const std::string& mergeBranch, const std::string& targetName, const std::string& targetTip);

	struct AgentMergeResolved
	{
		std::string path;
		std::string rule;
		std::string reason;
	};
	struct AgentMergeResolve
	{
		bool resolved = false;
		std::string rule;
		std::string reason;
		std::string unresolved;             // why not
		std::string firstHunk;
	};
	// One unmerged file: the rules, then the resolved file is written in the worktree and staged. Binary files, .rs and .xml data files,
	// deleted-versus-modified files and anything a rule does not cover stay as git left them.
	AgentMergeResolve AgentMergeResolveFile(const AgentMergeContext& context, const std::string& relativePath);

	struct AgentMergeCommitted
	{
		bool ok = false;
		std::string problem;
		std::string sha;
		std::string subject;
		std::string body;
	};
	// The one merge commit: subject "merge(<job>): agent branch into <target>", the agent commits and every resolution with its rule and reason in
	// the body, trailer "Agent-Job: <job>". Refused while a file is unmerged or when the merge in progress is not the agent branch's.
	AgentMergeCommitted AgentMergeCommitMerge(const AgentMergeContext& context, const std::string& targetName, const std::vector<AgentMergeResolved>& resolutions);

	// merge --abort in the worktree (when mid-merge), back to the agent branch, and the merge branch is deleted (it must be this job's).
	AgentOutcome AgentMergeAbortMerge(const AgentMergeContext& context, const std::string& mergeBranch);
	bool AgentMergeIsMerging(const std::filesystem::path& worktree);   // MERGE_HEAD exists in the worktree

	// ---- what the UI and the state keys show ------------------------------------------------------------------------------

	struct AgentMergeSnapshot
	{
		AgentUserState user;                // the person's folder when the merge flow started
		std::string targetName;
		std::string targetTip;
		std::string agentTip;
		std::string mergeBranch;
	};
	struct AgentMergeFacts
	{
		bool branchExists = false;
		bool nameOk = false;                // agent/<job>-merge
		bool isMerge = false;               // two parents, the second is the agent branch tip, the first is the target tip taken at the start
		bool merging = false;               // the worktree is mid-merge
		std::string mergeTip;
		bool userTipUnchanged = true;       // the target branch tip equals the one at the start
		bool userCleanUntilConfirm = true;  // branch name, HEAD, index and files equal the start (ignoredUntracked is not counted)
		bool userTipIsMergeTip = false;
		bool userStatusClean = false;       // status --porcelain is empty (ignoredUntracked is not counted)
	};
	AgentMergeFacts AgentMergeReadFacts(const AgentMergeContext& context, const AgentMergeSnapshot& snapshot, const std::vector<std::string>& ignoredUntracked = {});

	// ---- the move (the Confirm card's action) -----------------------------------------------------------------------------

	struct AgentMoveRequest
	{
		std::filesystem::path personRepo;
		std::string targetName;
		bool targetCheckedOut = true;       // when the card was made
		std::string mergeBranch;
		std::string mergeTip;               // full sha
		std::string agentBranch;
		std::string agentTip;               // the second parent the merge commit must have
		// Test seam: called after the checks and before git moves the branch (the guard of the last step is then what holds).
		std::function<void()> beforeMove;
	};
	struct AgentMoveResult
	{
		bool moved = false;
		std::string refusal;                // the sentence to show; the card stays
		std::string newTip;
	};
	// Re-checks at click time, in this order, the first that fails refuses: (1) the target is still checked out (or not) as when the card was made
	// and the merge tip descends from its current tip; (2) the merge commit's second parent is still the agent branch's tip; (3) the person's
	// tracked files are clean (untracked files do not block); then (4) "merge --ff-only" in the person's folder (or update-ref with the old tip as the
	// guard when the branch is not checked out). Never push, fetch, reset, rebase, stash or checkout.
	AgentMoveResult AgentMoveBranch(const AgentMoveRequest& request);
	std::string AgentMoveFirstSentence(const std::string& refusal);   // "Your working copy has changes. Commit ..." -> "Your working copy has changes"
}
