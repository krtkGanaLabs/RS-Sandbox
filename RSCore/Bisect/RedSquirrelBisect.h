#pragma once

// Regression bisect (Phase 3, step 6b; docs/plans/bisect.md): the range between a good and a bad commit, the halving walk with skip, the step budget,
// how a walk ends, and the summary text. Pure C++: no git process, no clock, no UI, no network, so the same code runs in the job and in the tests. The
// job (RedSquirrelBisectJob.h) asks git for the range and runs build and test; this file decides which commit to try next and what the tries mean.

#include <optional>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	enum class BisectVerdict { Good, Bad, Skip };
	const char* BisectVerdictName(BisectVerdict verdict);   // "good", "bad", "skip"

	// One commit of the range.
	struct BisectCommit
	{
		std::string sha;                  // full
		std::string subject;
		std::string author;
		std::string date;                 // author date, ISO 8601
		std::vector<std::string> files;   // files the commit changes (first parent)
	};

	// ---- the range -----------------------------------------------------------------------------------------------------------------
	// `git rev-list --first-parent good..bad` prints newest first; this is the oldest-first list of shas (blank lines dropped, lines trimmed).
	std::vector<std::string> BisectParseRevList(const std::string& output);
	// One commit from `git show -s --format=%H%x1f%an%x1f%aI%x1f%s <sha>` (fields split by \x1f); false when it has no sha.
	bool BisectParseCommitLine(const std::string& line, BisectCommit& commit);
	// `git log --first-parent --reverse --name-only --format=%x1e%H%x1f%an%x1f%aI%x1f%s good..bad`: the commits of the range with their files, in the order git printed
	// them (oldest first because of --reverse). Records start with \x1e; the file names follow the header line, one per line.
	std::vector<BisectCommit> BisectParseGitLog(const std::string& output);
	// A gtest filter we accept: letters, digits, _ . * : / - and a leading or inner "-" for exclusions; no spaces, quotes or shell characters. "" or why not.
	std::string BisectFilterProblem(const std::string& filter);

	// ---- the budget ----------------------------------------------------------------------------------------------------------------
	// ceil(log2 n) + 2 probes for a range of n commits (0 for an empty range). The two end checks are not probes; a skip is.
	int BisectStepBudget(int rangeSize);

	// ---- the walk --------------------------------------------------------------------------------------------------------------------
	// Indexes are positions in the range, oldest first, 0 .. n-1. The good end is at -1 (known good), the bad end is the last commit n-1 (known bad: the job checks it
	// before the walk starts). Next() is the commit to try; Record() takes its verdict. Skips are remembered and never tried again.
	enum class BisectState { Walking, Found, Ambiguous, BudgetReached };

	class BisectWalk
	{
	public:
		explicit BisectWalk(int rangeSize);
		BisectState State() const;
		// The next index to try, or nullopt when the walk is over (Found, Ambiguous or BudgetReached).
		std::optional<int> Next() const;
		void Record(int index, BisectVerdict verdict);
		int Size() const { return rangeSize; }
		int Budget() const { return budget; }
		int Steps() const { return static_cast<int>(tried.size()); }
		int Skipped() const;
		int NewestGood() const { return lo; }     // -1: the good end
		int OldestBad() const { return hi; }      // the bad end (n-1) until a probe says bad
		// Found: the first bad commit. Ambiguous: the oldest bad one (the first bad commit is it or one of CandidateIndexes()). Else -1.
		int FirstBad() const;
		// Ambiguous: the skipped commits between the newest good and the oldest bad, then the oldest bad; otherwise empty.
		std::vector<int> Candidates() const;
		// Commits strictly between the newest good and the oldest bad that are not tried yet.
		int Untested() const;

	private:
		bool IsTried(int index) const;
		int rangeSize = 0;
		int budget = 0;
		int lo = -1;
		int hi = 0;
		std::vector<int> tried;
		std::vector<int> skipped;
	};

	// ---- the result ----------------------------------------------------------------------------------------------------------------
	enum class BisectEnd
	{
		Running, FirstBad, Ambiguous, BudgetReached,
		GoodNotGood,      // the test fails at the commit named good
		BadNotBad,        // the test passes at the commit named bad
		EndDoesNotBuild,  // an end could not be built or the test could not run there
		EmptyRange,       // bad is not after good
		CannotRun,        // a ref cannot be read, the worktree could not be made, the tools are not connected
		Stopped
	};
	const char* BisectEndName(BisectEnd end);   // "running", "first-bad", "ambiguous", "budget", "needs-you" (all stops that need the person), "stopped"
	bool BisectNeedsYou(BisectEnd end);         // GoodNotGood, BadNotBad, EndDoesNotBuild, EmptyRange, CannotRun

	// One tried commit, as the table shows it.
	struct BisectTry
	{
		std::string role;      // "good end", "bad end", "probe"
		int index = -1;        // position in the range; -1 for the good end
		std::string sha;
		std::string subject;
		BisectVerdict verdict = BisectVerdict::Skip;
		std::string build;     // "ok", "failed", "not built"
		std::string test;      // "passed", "failed", "not run"
		long long millis = 0;
	};

	struct BisectResult
	{
		std::string good;      // full shas
		std::string bad;
		std::string test;      // gtest filter
		std::vector<BisectCommit> range;   // oldest first
		std::vector<BisectTry> tries;
		BisectEnd end = BisectEnd::Running;
		int steps = 0;         // probes (the ends are not counted)
		int budget = 0;
		int firstBadIndex = -1;
		std::vector<int> candidates;
		std::string problem;   // the sentence of a stop that needs the person ("The test fails at the commit you named good (...), ...")
		int Skipped() const;
		bool BudgetOk() const { return (steps <= budget); }
		const BisectCommit* FirstBadCommit() const;
		std::string Walk() const;   // "5:skip 6:good 8:bad 7:bad": the probes in order, position (1-based) and verdict
	};

	// The sentence for a stop; the subject goes in the text.
	std::string BisectGoodNotGoodText(const std::string& subject);
	std::string BisectBadNotBadText(const std::string& subject);
	// Sets end, firstBadIndex, candidates, steps, budget from the walk (the tries are already in the result).
	void BisectFinish(BisectResult& result, const BisectWalk& walk);
	// "The test passed at the parent <sha7> and failed here." (or the variant when the parent was not tested).
	std::string BisectWhy(const BisectResult& result);
	// One line: "First bad commit: 1a2b3c4 feat(stub): bisect change 7", "Needs you: ...", "Ambiguous: ...", "Budget reached: ...".
	std::string BisectHeadline(const BisectResult& result);
	// The markdown that Copy summary puts on the clipboard: headline, test, range, author, date, why, files, the table.
	std::string BisectSummaryMarkdown(const BisectResult& result);

	nlohmann::json BisectResultToJson(const BisectResult& result);
	BisectResult BisectResultFromJson(const nlohmann::json& json);
}
