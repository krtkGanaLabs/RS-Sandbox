#pragma once

// Where failure triage reads from the machine: the files of a Nightly report folder (suite logs, fail screenshots) and the commits git lists between two
// revisions. Read-only: a log read, a directory listing and `git log`. Safe on any thread.

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelTriage.h"

namespace redsquirrel
{
	// Readers over a Nightly store: <root>/<report.folder>/<relative>; screenshots are the files of <report folder>/screens that start with the test name.
	TriageReaders TriageFileReaders(const std::filesystem::path& storeRoot);

	// git log --name-only <from>..<to> in the repository, newest first, at most 200 commits. Empty when git fails or a revision is unknown.
	std::vector<TriageCommit> TriageGitCommits(const std::filesystem::path& repoRoot, const std::string& from, const std::string& to);
	// The text of `git log` output in the format TriageGitCommits asks for (exposed for tests).
	std::vector<TriageCommit> TriageParseGitLog(const std::string& output);
	// git rev-parse <revision>: the full hash, or empty.
	std::string TriageGitRevision(const std::filesystem::path& repoRoot, const std::string& revision);
}
