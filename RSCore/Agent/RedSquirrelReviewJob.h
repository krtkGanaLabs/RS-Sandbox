#pragma once

// The PR review job (Phase 3, step 4): a branch in, a findings card out, and nothing else. The job reads, never writes: its tool session is a Review
// sandbox (the registry refuses every change tool), its files are read from the reviewed branch's git objects (no checkout, nothing is written to disk), and nothing is
// committed, pushed or posted. Its steps are fixed, so every run has the same journal:
//   1 Changed functions (git.diff)      2 Callers (symbol.callers)        3 PR checks (pr.checks)       4 Analysers (static.run)
//   5 Heuristics (file.read)            6 Targeted tests (tests.targeted) 7 Explain and rank (a local model, only when the slot is local)
//   and the "Collect findings" row the runner adds. The local model never adds a finding: it writes the reason sentence and an order for findings
// that exist. Everything blocks: run it on the Background lane. Plan: docs/plans/prreview.md.

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelAgentJobRun.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelAgentTools.h"
#include "RedSquirrelReviewFindings.h"

namespace redsquirrel
{
	// What the local model answers for one finding: a sentence and a priority (1 = look first, 3 = last).
	struct ReviewExplanation
	{
		std::string reason;
		int priority = 0;
		int tokens = 0;
		std::string error;   // set: the rule text stays
	};
	using ReviewExplainFn = std::function<ReviewExplanation(const ReviewFinding& finding)>;

	// The prompt a model gets for one finding, and the reading of its answer ("<1-3> | <one sentence>"). Pure.
	std::string ReviewExplainPrompt(const ReviewFinding& finding);
	ReviewExplanation ReviewParseExplanation(const std::string& answer);

	// Where a review's time went: one row per step (and a few parts of the first), with the git processes started in it.
	struct ReviewStepTime
	{
		std::string name;       // "Changed functions", "Changed functions: read the tree", "Collect findings"
		double seconds = 0.0;
		int gitCalls = 0;       // git processes started during the step
		double gitSeconds = 0.0;   // and the time they took in all
	};

	struct ReviewJobConfig
	{
		std::filesystem::path repoRoot;      // the person's folder: only read commands run there
		std::filesystem::path dataFolder;    // <data>/jobs/<id>/ for the job's files
		std::filesystem::path userDataFolder;   // the person's own rules.json; empty: only the team's rules and the built-in ones
		std::string repositoryName;
		std::string branch;                  // the reviewed branch (or any revision)
		std::string base;                    // empty: the base the branch page would pick
		std::string title;                   // empty: "Review <branch>"
		std::string source = "rules";        // "rules" (no model, 0 tokens) or "local" (the explain step)
		ReviewExplainFn explain;
		std::function<int()> stepMillisNow;  // about how long each step takes (the walk's speed); empty: no pause
		std::function<void(const AgentJobMeta&)> onEnd;   // after the job is over
		int maxFilesParsed = 4000;
		bool saveOnlyAtEnd = false;          // the job's files are written once, at the end (the eval: dozens of flushed writes per case cost seconds on Windows)
	};

	class ReviewJobEngine;

	// The tool session of a running job, made at its first step.
	struct ReviewJobShared
	{
		mutable std::mutex lock;
		std::shared_ptr<AgentToolSession> session;
	};

	struct ReviewJobHandle
	{
		std::string error;                   // set: no job was made
		std::string id;
		std::string packetId;
		std::shared_ptr<AgentJobRun> run;
		std::shared_ptr<ReviewJobEngine> engine;
		std::shared_ptr<ReviewJobShared> shared;
		std::vector<PickedTest> LastPicked() const;   // the last tests.targeted of this job
	};
	// The job, ready to Advance on the Background lane. Nothing runs until the first step.
	ReviewJobHandle MakeReviewJob(const ReviewJobConfig& config);

	// The steps' titles for a slot, in order (the runner adds "Collect findings").
	std::vector<std::string> ReviewStepTitles(bool withModel);

	class ReviewJobEngine
	{
	public:
		explicit ReviewJobEngine(ReviewJobConfig config);
		~ReviewJobEngine();
		ReviewJobEngine(const ReviewJobEngine&) = delete;
		ReviewJobEngine& operator=(const ReviewJobEngine&) = delete;

		// The first step: the tip of the branch and its merge base. "" or a plain sentence.
		std::string Prepare();
		// One planned step; its tool calls go through the session. "" or why the job fails.
		std::string RunStep(int index, AgentToolSession& session, std::string& summary);
		// The time of every step so far (the "Collect findings" row included once Collect ran).
		std::vector<ReviewStepTime> StepTimes() const;
		// After the planned steps: merge, dedupe, keep the changed lines, rank. Returns the row's result text; note is the line saved with the result.
		std::string Collect(std::vector<AgentJobFinding>& findings, std::string& note);
		void Cleanup();

		AgentSandbox Sandbox() const;
		AgentToolBackend Backend();
		std::string StepTitle() const;
		void SetTokenSink(std::function<void(int)> sink);
		void SetStopCheck(std::function<bool()> stopped);   // true: the job was stopped; the steps end early
		const ReviewJobConfig& Config() const { return config; }
		// The findings as they stand now (after Collect), for tests and for the eval.
		std::vector<ReviewFinding> Findings() const;
		bool NothingToReview() const;

	private:
		struct State;
		std::string RunStepInner(int index, AgentToolSession& session, std::string& summary);
		ReviewJobConfig config;
		std::unique_ptr<State> state;
	};

	// The Task packet of "Fix this": the same packet as any Task, with the one finding in findings[].
	AgentPacket ReviewFixPacket(const std::string& repositoryName, const std::string& branch, const AgentJobFinding& finding);
	std::string ReviewFixTitle(const AgentJobFinding& finding);   // "Fix: <rule> in <path>:<line>"
	AgentJobFinding ReviewToJobFinding(const ReviewFinding& finding);
	ReviewFinding ReviewFromJobFinding(const AgentJobFinding& finding);
}
