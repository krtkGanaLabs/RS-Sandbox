#pragma once

// ReviewEval: known review cases, each with the findings a right review names (expect), the findings that are real but unseeded (allowed) and
// the places a review must not name (must_not). Per case: found / missed / invented, seconds, steps, tokens and where the reasons came from.
// A run is saved under the app data (revieweval/<date and time>.json) and compared with the run before. The scorer is pure; the runner runs
// the same Review job as the app (RedSquirrelReviewJob.h) on a detached checkout of each case's branch. Plan: docs/plans/prreview.md.

#include <atomic>
#include <condition_variable>
#include <ctime>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "RedSquirrelReviewFindings.h"
#include "RedSquirrelReviewJob.h"
#include "RedSquirrelTaskHub.h"

namespace redsquirrel
{
	struct ReviewExpect
	{
		std::string path;
		int line = 0;
		std::vector<std::string> ruleAny;
	};

	// Real findings that nobody seeded: a path plus rules, or a line range. They count neither as found nor as invented.
	struct ReviewAllowed
	{
		std::string path;
		std::vector<std::string> ruleAny;   // empty: any rule
		int lineFrom = 0;                   // 0 and 0: any line
		int lineTo = 0;
	};

	struct ReviewMustNot
	{
		std::string path;
		int line = 0;   // 0: any line of the file
	};

	struct ReviewCase
	{
		std::string id;
		std::string repo;
		std::string base;
		std::string branch;
		std::vector<ReviewExpect> expect;
		std::vector<ReviewAllowed> allowed;
		std::vector<ReviewMustNot> mustNot;
		int lineSlack = 2;
	};

	// What a review produced for one case.
	struct ReviewGiven
	{
		std::vector<ReviewFinding> findings;
		double seconds = 0.0;
		int steps = 0;
		int tokens = 0;
		std::string source = "rules";   // where the reasons came from: rules or local
		std::string error;
		std::string note;                // "nothing to review ..."
		std::vector<ReviewStepTime> stepTimes;   // where the seconds went
	};

	struct ReviewRow
	{
		std::string id;
		std::string branch;
		std::string source = "rules";
		int expected = 0;
		int found = 0;
		std::vector<std::string> missed;     // "src/Watcher.cpp:9 thread-unlocked-member"
		int invented = 0;
		std::vector<std::string> inventedFindings;   // "src/Axis.cpp:5 h-no-test"
		int forbidden = 0;
		std::vector<std::string> forbiddenFindings;
		int findings = 0;
		double seconds = 0.0;
		int steps = 0;
		int tokens = 0;
		std::string error;
		std::vector<ReviewStepTime> stepTimes;   // per step: seconds and the git processes in it
	};

	struct ReviewRun
	{
		std::string when;   // "2026-11-15 12:03:41"
		std::string slot;   // rules or local
		bool externalAnalysers = false;   // the eval always reviews with the built-in checks only; recorded so a run says so
		std::vector<ReviewRow> rows;
		int Cases() const { return static_cast<int>(rows.size()); }
		int Expected() const;
		int Found() const;
		int Missed() const;
		int Invented() const;
		int Forbidden() const;
		double Seconds() const;
		int Tokens() const;
		int Steps() const;
		int MaxInventedPerCase() const;
		int InventedOnCleanCases() const;   // invented findings on the cases that expect nothing
		std::string Score() const;          // "Score 4 of 5 found, 1 invented"
	};

	std::vector<ReviewCase> ReadReviewCases(const std::filesystem::path& file, std::string& error);
	// found: the path is equal, the line is within lineSlack and the rule is one of ruleAny. invented: a finding that matches no expect and no allowed,
	// or that is on a must_not place (those are also listed as forbidden).
	ReviewRow ScoreReview(const ReviewCase& reviewCase, const ReviewGiven& given);
	bool ReviewMatchesExpect(const ReviewCase& reviewCase, const ReviewExpect& expect, const ReviewFinding& finding);
	bool ReviewMatchesAllowed(const ReviewAllowed& allowed, const ReviewFinding& finding);
	bool ReviewOnMustNot(const ReviewCase& reviewCase, const ReviewFinding& finding);

	Json ReviewRunToJson(const ReviewRun& run);
	ReviewRun ReviewRunFromJson(const Json& json);
	// "vs last run: +1 found, -1 invented, -0.4 s" (moves only); "vs last run: no change"; "vs last run: none yet". Seconds count only when both runs
	// measured them and the total moved by at least half a second and a fifth.
	std::string CompareReviewRuns(const ReviewRun& now, const ReviewRun* last);
	// "+1", "-2", "0": the change in found since the last run; empty when there is none.
	std::string ReviewFoundChange(const ReviewRun& now, const ReviewRun* last);

	class ReviewEvalStore
	{
	public:
		explicit ReviewEvalStore(std::filesystem::path folder) : folder(std::move(folder)) {}
		static std::filesystem::path DefaultFolder();   // <app data>/revieweval
		std::filesystem::path Save(const ReviewRun& run) const;
		std::optional<ReviewRun> Latest() const;
		std::vector<std::filesystem::path> Files() const;
		const std::filesystem::path& Folder() const { return folder; }

	private:
		std::filesystem::path folder;
	};

	// Where tests/eval/reviews.json is: next to the program (data/eval) or in the source tree.
	std::filesystem::path ReviewCasesFile();

	// How a case is run for real: the same Review job, on a detached checkout of the case's branch.
	struct ReviewEvalSetup
	{
		std::filesystem::path repoRoot;     // the repository the cases name (their "repo" is its folder name)
		std::filesystem::path dataFolder;   // the eval jobs' own folder, not the Jobs place's
		std::string source = "rules";       // rules or local
		ReviewExplainFn explain;
	};
	ReviewGiven RunReviewCase(const ReviewCase& reviewCase, const ReviewEvalSetup& setup, const std::atomic<bool>* cancel);

	class ReviewEvalService
	{
	public:
		using Runner = std::function<ReviewGiven(const ReviewCase& reviewCase, const std::atomic<bool>* cancel)>;
		enum class State { Idle, Running, Done, Problem };

		ReviewEvalService(TaskHub& hub, ReviewEvalStore store, std::function<std::filesystem::path()> casesFile = ReviewCasesFile);
		~ReviewEvalService();
		static ReviewEvalService& Shared();

		// Starts a run on the Background lane; ignored while one runs. The runner is called off the UI thread, one case after the other.
		void Start(Runner runner, const std::string& slot = "rules");
		void Cancel();
		// Saves earlier runs as "last run": every case scored as a review that names exactly its expected findings, then `fewer` found taken away (the
		// first expected entries; one more for every older run). Seconds are 0 (not measured). Deterministic; the walk uses it. Cheap: no job runs.
		void SeedLastRun(int runs, int fewer);

		State GetState() const;
		std::string Message() const;
		ReviewRun Current() const;
		std::optional<ReviewRun> Last() const;
		std::string Comparison() const;
		int Cases() const;
		bool Saved() const;                       // the run was written under the store's folder
		std::filesystem::path SavedFile() const;
		bool WaitDone(double seconds) const;
		Json StateJson() const;                   // review_eval_*
		const ReviewEvalStore& Store() const { return store; }

	private:
		void Run(Runner runner, std::string slot, TaskContext& task);

		TaskHub& hub;
		ReviewEvalStore store;
		std::function<std::filesystem::path()> casesFile;
		mutable std::mutex mutex;
		State state = State::Idle;
		std::string message;
		ReviewRun current;
		std::optional<ReviewRun> last;
		std::filesystem::path savedFile;
		int cases = 0;
		std::shared_ptr<std::atomic<bool>> cancel = std::make_shared<std::atomic<bool>>(false);
		std::mutex flightMutex;
		std::condition_variable flightDone;
		int inFlight = 0;
	};

	// The command review_eval (area "review", Navigate): the eval set run against this repository (rs review-eval [source=local]).
	// verbose: under each case, the time of every step (and of parts of the first) with the git processes started in it.
	std::string ReviewRunText(const ReviewRun& run, const std::string& comparison, bool verbose = false);
	// "Changed functions  1.20 s  (9 git, 1.05 s)" per line, for a tooltip or a detail row.
	std::string ReviewStepTimesText(const std::vector<ReviewStepTime>& times);
}
