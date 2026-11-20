#pragma once

#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelStaticChecks.h"
#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// The files of a repository's Reports folder (Tests › Reports): static check runs, My PRs packets and the files
	// exported from them, with index.json listing them all. Each JSON names its schema (rs schema get <kind>).

	// A My PRs packet as data: the flow's header prompt, the sections as Markdown and the footer prompt.
	nlohmann::json PacketDocument(const std::string& branch, const std::string& base, const std::string& flow, const std::string& header,
		const std::vector<std::pair<std::string, std::string>>& sections, const std::string& footer, const std::string& made);
	// The packet as one Markdown text, as Copy to Copilot / Claude gives it: header, the sections, footer.
	std::string PacketMarkdownText(const nlohmann::json& packet);
	// Reads a packet file's text; false when it is not one.
	bool PacketFromJson(const std::string& text, nlohmann::json& packet);

	// Where a repository's reports are kept: <data>/Reports/<repository id>. Without an id (an older caller) the folder of its
	// name, or "unnamed". Two repositories with one name never share a folder.
	std::filesystem::path ReportsFolderFor(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& repositoryName);
	// Reports were once kept in a folder named after the repository. The first repository with that name to ask gets a COPY of
	// those files in its own folder (the old folder is left as it is, nothing is deleted, and a marker in it says who took
	// it). Returns how many files were copied. Slow on a big folder: call it off the UI thread.
	int AdoptNameKeyedReports(const std::filesystem::path& dataFolder, const std::string& repositoryId, const std::string& repositoryName);

	// "static", "packet" or "" for a JSON report file's text.
	std::string ReportKindOf(const std::string& text);

	// index.json for the folder: every report in it, newest first. Written atomically; false when it could not be.
	nlohmann::json ReportIndexDocument(const std::filesystem::path& folder, const std::string& repository);
	bool WriteReportIndex(const std::filesystem::path& folder, const std::string& repository);

	// Tests › Reports › Import a report: a static report or packet JSON from anywhere, copied into the folder as
	// "imported-<stamp>-<name>.json" and listed in the index. Returns the new file, or empty with the reason.
	std::filesystem::path ImportReportFile(const std::filesystem::path& source, const std::filesystem::path& folder, const std::string& repository,
		const std::string& stamp, std::string& error);

	// The newest saved static run (static-*.json) whose scope is the branch's ("Branch <branch> ..."); false when there is none.
	bool LoadLastStaticRun(const std::filesystem::path& folder, const std::string& branch, StaticRun& run);
	// The analysers' findings of a run (checks named "tool:rule", like "msvc:C6011") on the given files; no files: all of them.
	std::vector<StaticFinding> AnalyserFindings(const StaticRun& run, const std::set<std::string>& files);
	// "tool rule path:line message" per finding, up to maxCount, one Markdown bullet each; empty when there are none.
	std::string AnalyserFindingsMarkdown(const std::vector<StaticFinding>& findings, std::size_t maxCount = 20);
}
