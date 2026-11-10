#pragma once
#include <functional>
#include <string>
#include <vector>

namespace redsquirrel
{
	// Static checks over C++ sources, from the tree-sitter syntax tree alone: no model, no build, nothing leaves the PC.
	// One engine for every scope: the person passes the files (a repository, a branch's changed files, a folder or one
	// file); limitTo narrows the findings to line ranges (a pull request's changed lines).
	struct StaticCheck
	{
		std::string id;          // "empty-catch"
		std::string name;        // "Empty catch block"
		std::string category;    // "Risky constructs"
		int level = 1;           // 0 Essentials, 1 Team, 2 Style, 3 Everything
		std::string severity;    // "error", "warning", "note"
		std::string why;         // one sentence: why it matters
	};

	struct StaticFinding
	{
		std::string check;       // StaticCheck::id
		std::string path;        // relative to the root, with '/'
		int line = 0;            // 1-based
		int endLine = 0;
		std::string symbol;      // the function or class it is in, when known
		std::string message;
	};

	struct StaticRun
	{
		std::string scope;       // "Repository", "Folder src/planner", "Branch story/1145 vs master", ...
		std::string root;
		std::string started;     // local time, "2026-11-10 21:04"
		double seconds = 0.0;
		int files = 0;
		int lines = 0;
		bool cancelled = false;
		std::vector<std::string> checks;   // the ids that ran
		std::vector<StaticFinding> findings;
	};

	// Every check the engine knows, in catalogue order.
	const std::vector<StaticCheck>& StaticCatalogue();
	const StaticCheck* FindStaticCheck(const std::string& id);
	// The ids of the checks at or below a level (L1 runs L0 and L1).
	std::vector<std::string> StaticChecksUpTo(int level);

	struct StaticOptions
	{
		std::vector<std::string> checks;   // ids to run; empty: StaticChecksUpTo(1)
		std::function<bool()> cancelled;   // asked between files
		std::function<void(int done, int total)> progress;
	};

	// The C/C++ files under root/relPaths (files or folders; empty: the whole root), skipping build and third-party folders.
	std::vector<std::string> StaticFilesUnder(const std::string& root, const std::vector<std::string>& relPaths);
	StaticRun RunStaticChecks(const std::string& root, const std::vector<std::string>& files, const StaticOptions& options);
	// Checks one source text; for tests and for a file open in an editor.
	std::vector<StaticFinding> CheckSource(const std::string& relPath, const std::string& source, const std::vector<std::string>& checks);

	// Reports. Markdown and HTML to read; SARIF 2.1.0 (Visual Studio's Error List and VS Code open it); JUnit XML for CI
	// (one test case per check, a failure per finding); CSV for a sheet; JSON to open again in RedSquirrel.
	std::string StaticReportMarkdown(const StaticRun& run);
	std::string StaticReportHtml(const StaticRun& run);
	std::string StaticReportSarif(const StaticRun& run);
	std::string StaticReportJUnit(const StaticRun& run);
	std::string StaticReportCsv(const StaticRun& run);
	std::string StaticReportJson(const StaticRun& run);
	bool StaticRunFromJson(const std::string& text, StaticRun& run);
}
