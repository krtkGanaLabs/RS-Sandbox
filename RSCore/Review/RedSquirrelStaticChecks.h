#pragma once
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "RedSquirrelRuleCitation.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	struct RuleSet;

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
		StaticFinding() = default;
		// severity is optional, so the six-field form that callers always used still works.
		StaticFinding(std::string check, std::string path, int line, int endLine, std::string symbol, std::string message, std::string severity = std::string())
			: check(std::move(check)), path(std::move(path)), line(line), endLine(endLine), symbol(std::move(symbol)), message(std::move(message)),
			severity(std::move(severity))
		{
		}

		std::string check;       // StaticCheck::id
		std::string path;        // relative to the root, with '/'
		int line = 0;            // 1-based
		int endLine = 0;
		std::string symbol;      // the function or class it is in, when known
		std::string message;
		std::string severity;    // set when a rule changed it from the catalogue's (or for a rule of the team's own); empty: the catalogue's
		RuleCitation citation;   // the rule's source ("Style guide §3.2"), when the rules used name one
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
		std::vector<StaticCheck> checkInfo;   // how each ran check was named and rated by the rules used (empty: the catalogue's); reports read this
		std::map<std::string, RuleCitation> citations;   // by check id: the source the rules used name for it; reports cite it
		std::vector<StaticFinding> findings;
		// FindingKeys of the findings, taken from the files when the run read them (StartStaticChecksTask fills it), so a
		// baseline saved or compared later does not read a working tree that changed meanwhile. Empty: worked out then.
		std::vector<std::string> findingKeys;
	};

	// Every check the engine knows, in catalogue order.
	const std::vector<StaticCheck>& StaticCatalogue();
	// The catalogue's check, or a rule of the team's own that RegisterRuleChecks announced (category "Rules").
	const StaticCheck* FindStaticCheck(const std::string& id);
	void RegisterRuleChecks(const std::vector<StaticCheck>& checks);   // pattern and naming rules, so reports can name them
	// The source a run's check cites: the run's own, else the first finding of that check that carries one; null when none.
	const RuleCitation* CheckCitation(const StaticRun& run, const std::string& checkId);
	// The severity a finding is shown with: its own when a rule set one, else its check's.
	std::string FindingSeverity(const StaticFinding& finding);
	// The ids of the checks at or below a level (L1 runs L0 and L1).
	std::vector<std::string> StaticChecksUpTo(int level);

	struct StaticOptions
	{
		std::vector<std::string> checks;   // ids to run; empty: StaticChecksUpTo(1), or the rules' level 1 when rules are given
		const RuleSet* rules = nullptr;    // limits, severities and the team's own rules; null: the catalogue as it is
		std::function<bool()> cancelled;   // asked between files
		std::function<void(int done, int total)> progress;
		// path -> changed line ranges (first..last, inclusive). Set and not empty: only findings on those lines are kept, and files
		// without a range are skipped. A file-wide finding (line 0) stays only when the file's first range starts at line 1 (a new
		// file). A shared pointer so the task can fill it while it lists the files. Null or empty: every line counts.
		std::shared_ptr<std::map<std::string, std::vector<std::pair<int, int>>>> changedLines;
		bool testChecksOnTestFiles = false;   // the test-* checks look at test files only (see IsTestFile)
	};

	// A file that holds tests: under a tests/ or test/ folder, or a name with Test or Tests in it.
	bool IsTestFile(const std::string& relPath);
	// True when [line, endLine] touches one of the ranges.
	bool LinesTouchRanges(int line, int endLine, const std::vector<std::pair<int, int>>& ranges);

	// One human sentence for a finding: what it is and why it matters (the check's reason), no file or line.
	std::string FindingSentence(const StaticRun& run, const StaticFinding& finding);
	struct SummarizedFile
	{
		std::string path;
		int total = 0;                       // this file's findings in the rows given
		std::vector<StaticFinding> shown;    // the ones within the limit, worst first
	};
	struct FindingsSummary
	{
		std::vector<SummarizedFile> files;   // by file, the file with the worst finding first
		int total = 0;                       // all rows given
		int shownCount = 0;                  // the ones in `files`
	};
	// The `limit` worst rows (errors, then warnings, then notes; then path and line), grouped by file.
	FindingsSummary SummarizeFindings(const StaticRun& run, const std::vector<const StaticFinding*>& rows, std::size_t limit = 10);
	// Markdown for the top of a report: the summary as a list by file, "file:line  sentence".
	std::string SummaryMarkdown(const StaticRun& run, const std::vector<const StaticFinding*>& rows, std::size_t limit = 10);

	// The C/C++ files under root/relPaths (files or folders; empty: the whole root), skipping build and third-party folders.
	std::vector<std::string> StaticFilesUnder(const std::string& root, const std::vector<std::string>& relPaths);
	// True when StaticFilesUnder would list this relative path (a C/C++ source file outside the skipped folders): for a tree read from git objects.
	bool StaticPathScanned(const std::string& relPath);
	StaticRun RunStaticChecks(const std::string& root, const std::vector<std::string>& files, const StaticOptions& options);
	// Checks one source text; for tests and for a file open in an editor.
	std::vector<StaticFinding> CheckSource(const std::string& relPath, const std::string& source, const std::vector<std::string>& checks,
		const RuleSet* rules = nullptr);

	// lane: Interactive for checks the person pressed Run on, Background for automatic ones.
	// Runs the checks on the shared background pool, so the Activity drawer lists them with progress, Stop and Pause.
	// done gets the run (cancelled ones too) on a pool thread.
	TaskId StartStaticChecksTask(TaskHub& hub, const std::string& title, const std::string& root, std::vector<std::string> files,
		StaticOptions options, std::function<void(StaticRun)> done, TaskLane lane = TaskLane::Interactive);
	// The same, with the files listed inside the task (a whole-repository walk is not done on the caller's thread); the
	// list's length is reported as the task's total before the first file.
	TaskId StartStaticChecksTask(TaskHub& hub, const std::string& title, const std::string& root, std::function<std::vector<std::string>()> listFiles,
		StaticOptions options, std::function<void(StaticRun)> done, TaskLane lane = TaskLane::Interactive);

	// Reports. Markdown and HTML to read; SARIF 2.1.0 (Visual Studio's Error List and VS Code open it); JUnit XML for CI
	// (one test case per check, a failure per finding); CSV for a sheet; JSON to open again in RedSquirrel.
	std::string StaticReportMarkdown(const StaticRun& run);
	std::string StaticReportHtml(const StaticRun& run);
	std::string StaticReportSarif(const StaticRun& run);
	std::string StaticReportJUnit(const StaticRun& run);
	std::string StaticReportCsv(const StaticRun& run);
	std::string StaticReportJson(const StaticRun& run, int indent = 1);   // indent -1: one line, for a report that is only handed on
	bool StaticRunFromJson(const std::string& text, StaticRun& run);
}
