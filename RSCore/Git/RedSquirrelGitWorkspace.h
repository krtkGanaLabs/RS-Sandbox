#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace redsquirrel
{
	// What applying a diff did, or why it was refused (error set).
	struct AppliedChange
	{
		std::string commit;   // short id
		std::string branch;
		std::string message;
		std::vector<std::string> files;
		std::string error;
	};

	// Generated changes on their own local branch (llmgen/...), one commit per approved diff.
	// Rules kept here: a working tree with uncommitted changes is never touched, so the person's
	// own work is never mixed into a generated commit; only local git commands run (no fetch, no
	// push); only the files the diff names are committed. Runs git.exe; every call blocks, so
	// call it off the UI thread. Several workspaces on one folder are fine (git locks itself).
	class GitWorkspace
	{
	public:
		static constexpr const char* kBranchPrefix = "llmgen/";

		explicit GitWorkspace(std::filesystem::path root);

		bool IsRepository() const;
		// Why git cannot run at all (not installed, not on the PATH), in words; empty when git runs.
		std::string Problem() const;
		std::string CurrentBranch() const;              // empty when not a repository
		std::vector<std::string> Uncommitted() const;   // modified or staged tracked files; untracked files do not count

		// Checks the diff, switches to a generated branch (made from HEAD when not on one already),
		// applies the diff and commits exactly its files.
		// How the commit message is worded from the diff's summary line; the team-format template when empty.
		using Wording = std::function<std::string(const std::string& summary, const std::vector<std::string>& files)>;

		AppliedChange Apply(const std::string& diffText, const Wording& wording = nullptr);
		// Applies the diff to the files of the current branch and commits nothing, so the person reviews
		// it in their own tools (Visual Studio's Git Changes) and commits or undoes it there. Refuses
		// when a file the diff touches has uncommitted edits; other edits do not matter.
		AppliedChange ApplyToWorkingTree(const std::string& diffText, const Wording& wording = nullptr);

		// Moves the generated branch back by its newest own commit; the commit stays, so Redo can
		// move forward again. Returns the commit and its subject, or an error.
		AppliedChange Undo();
		AppliedChange Redo(const std::string& commit);

	private:
		struct GitResult
		{
			bool ok = false;
			std::string output;
			std::string error;
		};
		GitResult Git(const std::vector<std::string>& arguments, const std::string& input = {}) const;
		std::string GeneratedBranchProblem(std::string& branch) const;

		std::filesystem::path root;
	};

	// The diff without Markdown fences, and the summary line a model wrote above it.
	struct ParsedDiff
	{
		std::string patch;
		std::string summary;
		std::vector<std::string> files;   // every path the diff touches, without a/ and b/
	};
	ParsedDiff ParseDiff(const std::string& text);

	// The summary when it already has the team format (type(scope): text), else a safe default.
	std::string CommitMessage(const std::string& summary, const std::vector<std::string>& files);
	// Lower case words joined with '-', at most this long: "Fix the home move" -> "fix-the-home-move".
	std::string Slug(const std::string& text, std::size_t limit = 32);
}
