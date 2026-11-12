#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// The focus: what is selected right now, app-wide. Every page, flow and context reads it; only explicit picks change it.
// Spec: docs/design/RedSquirrel_Focus.md. States: Repo (nothing selected), Branch, PullRequest (always includes its
// source branch). Git is the source of truth for every field below.
namespace redsquirrel
{
	enum class FocusKind { Repo, Branch, PullRequest };

	struct FocusCommit
	{
		std::string sha;       // short sha
		std::string subject;
	};

	struct FocusData
	{
		FocusKind kind = FocusKind::Repo;
		std::filesystem::path repoRoot;
		std::string repoName;                 // folder name of repoRoot

		// Branch and PullRequest only; empty in Repo.
		std::string branch;                   // the focused branch (the PR's source branch for PullRequest)
		std::string branchSha;                // short sha of its tip
		bool checkedOut = false;              // branch == the branch checked out in repoRoot
		std::string base;                     // "origin/master" when it exists, else "master" (see ResolveFocusBase)
		std::string baseSha;                  // short sha of the base tip
		std::string mergeBase;                // short sha where branch left base
		std::vector<FocusCommit> commits;     // git log base..branch, newest first
		std::vector<std::string> files;       // git diff --name-only base...branch, sorted, '/' separators
		int workItemId = 0;                   // from the branch name "<prefix>/<id>-…", 0 when none

		// PullRequest only.
		int pullRequest = 0;

		std::uint64_t version = 0;            // +1 on every change of any field above
	};

	// "origin/<name>" when that remote-tracking branch exists, else "<name>" when it exists, else "".
	std::string ResolveFocusBase(const std::filesystem::path& repoRoot, const std::string& name);
	// 1174 for "bugfix/1174-nodeprocess-…" or "story/1174-x"; 0 when the name has no "<prefix>/<digits>-" part.
	int WorkItemFromBranch(const std::string& branch);

	// Owns the focus of one repository. Not thread-safe: the owner calls it from one worker and publishes copies
	// of Current() to the UI. Every call that changes data increments version.
	class FocusState
	{
	public:
		explicit FocusState(std::filesystem::path repoRoot);   // OpenRepo: kind Repo, version 1

		const FocusData& Current() const { return data; }

		// Branch focus on a local or remote branch name ("story/x" or "origin/story/x"); base = ResolveFocusBase(master|main).
		// Returns false (focus unchanged) when the branch does not exist.
		bool SelectBranch(const std::string& branch);
		// PullRequest focus: branch = sourceBranch, base = ResolveFocusBase(targetBranch). False when the source is missing.
		bool SelectPullRequest(int pullRequest, const std::string& sourceBranch, const std::string& targetBranch);
		// Back to Repo: branch fields cleared.
		void Clear();
		// Re-reads git (tips, checked-out branch, commits, files). True when anything changed; then version increments.
		bool Refresh();

	private:
		bool Load(FocusKind kind, const std::string& branch, const std::string& baseName, int pullRequest);
		FocusData data;
	};
}
