#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelStaticChecks.h"

namespace redsquirrel
{
	// A whole-repository static run kept as the baseline of a branch: what the code already had when the team started to
	// look. A later run is compared with it, so a PR can say "new vs baseline" besides "on changed lines", and old findings
	// do not drown the new ones. Findings are matched by a key that survives line moves (see FindingKeys).
	struct BaselineEntry
	{
		std::string key;
		std::string check;
		std::string path;
		int line = 0;            // where it was when the baseline was made
		std::string symbol;
		std::string message;
	};

	struct Baseline
	{
		std::string repository;
		std::string branch;
		std::string commit;      // optional: the commit the run was made on
		std::string created;     // local time, "2026-11-11 09:30"
		std::vector<std::string> checks;   // the ids that ran, so a check that did not run is never "fixed"
		std::vector<BaselineEntry> entries;
	};

	struct KeyedFinding
	{
		StaticFinding finding;
		std::string key;
	};

	struct BaselineComparison
	{
		std::vector<KeyedFinding> added;       // new: not in the baseline
		std::vector<BaselineEntry> fixed;      // in the baseline, gone now
		std::vector<KeyedFinding> unchanged;   // in both, wherever the line is now
		std::string Summary() const;           // "3 new, 2 fixed, 40 unchanged vs baseline"
	};

	// The key of each finding, in order: check id, path, symbol and a hash of the finding's line with its white space
	// squeezed, so moving or re-indenting the line keeps the key. The line is read from root. File-wide findings
	// (large-file, header-guard) have no line text. Identical lines in one function get a "#2", "#3" in line order.
	std::vector<std::string> FindingKeys(const std::string& root, const std::vector<StaticFinding>& findings);

	Baseline MakeBaseline(const StaticRun& run, const std::string& repository, const std::string& branch, const std::string& commit = std::string());
	// scannedFiles: when given, a baseline finding in any other file is neither fixed nor unchanged (the run did not look there).
	// The run should not be narrowed to changed lines; the comparison with the changed lines is a separate filter.
	BaselineComparison CompareToBaseline(const Baseline& baseline, const StaticRun& run, const std::vector<std::string>* scannedFiles = nullptr);

	// The baseline a base ref implies: the same checks run on `files` as they were at baseRef (read with git show into the scratch
	// folder, which is emptied first). A file the base does not have (new in the branch) simply has no entries. nullopt when baseRef
	// cannot be read. options.changedLines is ignored; the cancel and progress callbacks are used as given. Blocks: not on the UI thread.
	std::optional<Baseline> BaselineFromRef(const std::string& root, const std::string& baseRef, const std::vector<std::string>& files,
		const StaticOptions& options, const std::filesystem::path& scratch, const std::string& repository, const std::string& branch);

	// <reports folder>/baseline/<branch>.json: in a subfolder, so the reports list does not show it.
	std::filesystem::path BaselineFile(const std::filesystem::path& reportsFolder, const std::string& branch);
	std::string BaselineToJson(const Baseline& baseline);
	bool BaselineFromJson(const std::string& text, Baseline& baseline);
	bool SaveBaseline(const std::filesystem::path& file, const Baseline& baseline, std::string& error);
	std::optional<Baseline> LoadBaseline(const std::filesystem::path& file);
}
