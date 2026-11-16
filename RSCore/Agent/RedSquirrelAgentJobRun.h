#pragma once

// The runner of one agent job (Phase 3, step 2). It runs a job's steps through the existing Agent loop (RedSquirrelAgentLoop.h): the loop plans,
// works, checks and retries; this class adds what a job needs around it: budgets checked before each step, a journal saved after every entry,
// the pause for the person after a step, the escalation when retries run out, Stop, and the job's files. The steps themselves come from a
// script (the stub of the click walk and the tests) and, for a Task, a callback that makes the step's commit; a real executor plugs in the
// same way. Advance() blocks while it works: call it from the Background lane of the task hub, never from a frame. Everything else is a
// short call and thread-safe. Plan: docs/plans/agentjobs.md.

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "RedSquirrelAgentJobs.h"
#include "RedSquirrelAgentLoop.h"

namespace redsquirrel
{
	struct AgentJobStep
	{
		std::string title;    // the planned step's text, shown in the journal
		std::string tool;     // the tool a Review step uses (packet_get, rule_check, symbol_find ...)
		std::string result;   // what a passed try reports
	};

	// What the scripted executor does. The same shape is what a real preset's plan produces.
	struct AgentJobScript
	{
		std::string kind = "task";   // review or task
		std::vector<AgentJobStep> steps;
		std::vector<std::vector<AgentJobFinding>> findingsAfter;   // by step index: found when that step passes
		bool packetNode = false;     // a journal line for "Build packet" before the first step (not a budgeted step)
		bool collectNode = false;    // a last, budgeted "Collect findings" step after the last planned step
		bool pauseAfterStep = false;     // wait for the person after each step (Task: the confirm card)
		bool pauseAfterLast = false;     // ... also after the last one; Continue then ends the job
		int failStep = 0;            // the check of this step (1-based) fails failTimes times in a row
		int failTimes = 0;
		int stepMillis = 100;        // about how long each step takes
		std::string model = "stub";
		// Phase 3 step 3: a tools job. Each planned step's doStep makes the step's tool calls (a Review job too); the tool calls are journal rows of
		// their own (AddToolEntry), the step row says "step", and the tool time is inside the Running time.
		bool toolsJob = false;
		// Phase 3 step 4: a job whose steps cost no tokens (the PR review on rules): the stub model reports 0 for every plan, try and check.
		bool noTokens = false;
	};

	// Review: 3 planned steps with the tools packet_get, rule_check, symbol_find, then findings_collect; 2 findings. Deterministic.
	AgentJobScript AgentJobStubReview(int stepMillis);
	// Task: one commit per step (the commit itself is the doStep callback). Pauses after each step; after the last only when pauseAfterLast.
	// mode Auto (docs/plans/automode.md): no pause between steps, and none after the last (the job ends Done and the person reviews the commits).
	AgentJobScript AgentJobStubTask(int commits, int failStep, int failTimes, int stepMillis, bool pauseAfterLast, AgentTaskMode mode = AgentTaskMode::Step);

	class AgentJobRun;
	// What a job's closing flow (the Run flow node at the end of a Task flow) hands back: how the job ends.
	struct AgentJobFinish
	{
		std::string status = "Done";   // Done, Stopped or Failed
		std::string reason;            // the end reason of a Stopped or Failed job
	};

	struct AgentJobRunSetup
	{
		AgentJobMeta meta;                 // id, title, kind, preset, packetId, repo, branch, budget limits ...
		std::filesystem::path dataFolder;  // the job's files go to <data>/jobs/<id>/
		AgentJobScript script;
		int maxRetries = 2;                // more tries of a step after a failed check
		std::function<double()> clock;     // seconds, monotonic; default: steady clock (tests set their own for the minutes budget)
		// A Task step's work after its check passed, e.g. the commit. stepIndex is 0-based. Returns "" when it worked, else why not (the job fails).
		// summary: one line for the journal. Called on the thread of Advance, no lock held.
		std::function<std::string(int stepIndex, std::string& summary)> doStep;
		// Once, after the job is over and its files are saved.
		std::function<void(const AgentJobMeta&)> onEnd;
		// Review (Phase 3 step 4), once, when the planned steps are done and before the "Collect findings" row: fills the findings and returns the
		// row's result text; note is the one line saved beside the findings. No lock is held.
		std::function<std::string(std::vector<AgentJobFinding>& findings, std::string& note)> collect;
		// About how long a step takes, read at every step (so a speed chosen later also reaches a job that already runs). Default: script.stepMillis.
		std::function<int()> stepMillisNow;
		// true: the job's files are written once, when it is over (a pause for the person is written too). Every save is a flushed write, which costs
		// tens of milliseconds each on a disk watched by a virus scanner: the review eval does not need its files before the end.
		bool saveOnlyAtEnd = false;
		// Phase 3 step 5b: the Run flow node at the end of the job's own flow. Called once, on the thread of Advance, after the last step passed and before
		// the job ends, with no lock held; it may block (a Confirm card). The job's Run flow row and the nested rows are made through BeginNested / AddNestedRow.
		std::function<AgentJobFinish(AgentJobRun&)> finish;
	};

	class AgentJobRun
	{
	public:
		explicit AgentJobRun(AgentJobRunSetup setup);
		~AgentJobRun();
		AgentJobRun(const AgentJobRun&) = delete;
		AgentJobRun& operator=(const AgentJobRun&) = delete;

		// Works until the job pauses for the person (confirm card or escalation) or is over. A second call while one runs, or on a job that is
		// waiting or over, does nothing. cancel: the task hub's flag; set, the job stops as "Stopped (app closed)".
		void Advance(const std::atomic<bool>* cancel = nullptr);
		// The person's answer to a pause: the job is Running again and the next Advance goes on. False when it was not waiting.
		// A Continue that arrives while a step still works (the card was one step behind) is not lost: it is kept once and answers the
		// next confirm pause by itself, inside the same Advance. It returns false then (nothing to submit). Escalations are never answered so.
		bool Continue();
		// ---- auto mode (docs/plans/automode.md) ----
		// The mode of a Task job; read at the end of every step, so a switch reaches a job that runs. Auto to step: always allowed while the job is not over
		// (the step that works finishes, then the confirm card shows: PauseRequested). Step to auto: only between steps (the job waits for the person), never
		// while a step works. Review jobs have no steps to confirm. Returns "" or why not; nothing changes on a refusal.
		std::string SetMode(AgentTaskMode newMode);
		AgentTaskMode Mode() const;
		bool PauseRequested() const;       // switched to step while a step works: the card comes after this step
		int ConfirmsAsked() const;         // between-step confirm cards shown so far
		std::string WaitingReason() const; // none, step_confirm, escalation, approval, merge_confirm, budget (AgentWaitingReason)
		// Stopped by you. A job that works stops before its next step; a waiting one ends at once. Partial results stay.
		void Stop();
		// The app restarts: this object never writes again (the files are rewritten by AgentJobsMarkStopped).
		void Abort();

		// ---- tools (Phase 3 step 3) ----
		// One tool call as a journal row with class, outcome and reason; saved at once. Called from doStep's thread.
		void AddToolEntry(const std::string& step, const std::string& tool, const std::string& cls, const std::string& outcome, const std::string& reason,
			const std::string& inputs, const std::string& result, long long durationMs);
		// The Confirm card of an approve tool. AwaitApproval blocks the calling (Background lane) thread until AnswerApproval, Stop or Abort; the job reads
		// "Waiting for you" meanwhile and the wait is not part of its minutes. True: the person agreed.
		struct Approval
		{
			bool active = false;
			std::string tool;
			std::string question;   // "Post comment to Azure DevOps?"
			std::string accept;     // "Post comment"
			// Phase 3 step 5b: a Confirm card with its own action (AwaitConfirm).
			bool confirmCard = false;
			std::string detail;     // the line under the question
			std::string decline = "Decline";
			std::string refusal;    // why the last click was refused; the card stays
		};
		bool AwaitApproval(const std::string& tool, const std::string& question, const std::string& accept);
		// A Confirm card whose accept button does something (the move of the person's branch). Blocks like AwaitApproval; a click on accept runs `action`
		// on this thread: "" means it worked (Confirmed), else the sentence is shown on the card and the card stays. decline answers Declined.
		enum class ConfirmAnswer { Confirmed, Declined, Stopped };
		ConfirmAnswer AwaitConfirm(const std::string& tool, const std::string& question, const std::string& detail, const std::string& accept, const std::string& decline,
			const std::function<std::string()>& action);

		// ---- a nested flow (Run flow) ----
		// The Run flow row: one budgeted step of this job. Returns its n (the parent of the nested rows).
		int BeginNested(const std::string& flowName, const std::string& inputs);
		// A row of the nested flow under `parent`; save false leaves the write to SaveNow (once per step).
		void AddNestedRow(int parent, int depth, const AgentNestedRow& row, bool save);
		void EndNested(int parent, const std::string& result, long long durationMs);
		void SaveNow() { Save(); }
		void PollCancel();   // the task hub's flag becomes a stop request (a nested flow looks here between its steps)
		const std::atomic<bool>& StopFlag() const { return stopRequested; }
		std::string StopText() const;
		bool BudgetLeft(std::string& which);   // false: "Budget reached: ..." is the reason, which says steps, minutes or tokens
		void AnswerApproval(bool accepted);
		Approval Approving() const;
		bool StopRequested() const { return stopRequested.load() || aborted.load(); }
		// Stopped by you, aborted, or the task hub's flag is set: a child program of a tool should be killed.
		bool CancelRequested() const { return StopRequested() || (hubCancel != nullptr && hubCancel->load()); }
		// Tokens a step used outside the loop (the optional model step of a Review); counted in the job's budget.
		void AddTokens(int tokens);
		std::string ResultNote() const;

		AgentJobMeta Meta() const;   // the minutes are live while the job works
		std::vector<AgentJobEntry> Journal() const;
		std::vector<AgentJobFinding> Findings() const;
		struct Escalation
		{
			bool active = false;
			std::string text;   // "Step 2 failed its check twice"
			std::string note;   // the last check's note
		};
		Escalation Asking() const;
		int Retries() const;           // journal entries with state retried
		int SavedEntries() const;      // entries journal.json holds after the last successful write
		bool Working() const;          // Advance is running

	private:
		class ScriptedModel;
		friend class ScriptedModel;

		double Now() const;
		void Nap();
		void Save();
		void End(const std::string& status, const std::string& reason);
		void Settle();
		bool TakeQueuedContinue();
		void FixedNode(const std::string& step, const std::string& tool, const std::string& inputs, const std::string& result, bool budgeted);
		std::string BeforeStep(const AgentLoopState& loopState, int stepNumber);
		void AfterAttempt(const AgentLoopState& loopState, const AgentJournalEntry& entry);
		AgentStepGate StepPassed(AgentLoopState& loopState, int stepNumber);
		void UpdateTime();   // under lock

		AgentJobRunSetup setup;
		mutable std::mutex lock;
		std::mutex ioLock;
		AgentJobMeta meta;
		std::vector<AgentJobEntry> journal;
		std::vector<AgentJobFinding> findings;
		Escalation asking;
		AgentLoopState loopState;
		std::unique_ptr<AgentLoopModel> model;
		std::unique_ptr<AgentLoop> loop;
		std::condition_variable approvalChanged;
		Approval approving;
		int approvalAnswer = 0;       // 0 none yet, 1 agreed, 2 declined
		bool waitingApproval = false;
		std::atomic<bool> stopRequested{ false };
		std::atomic<bool> aborted{ false };
		const std::atomic<bool>* hubCancel = nullptr;
		std::string stopText = "Stopped by you";
		bool advancing = false;
		bool packetDone = false;
		bool collected = false;
		bool queuedContinue = false;   // a Continue that came while a step worked
		bool journalDirty = false;
		bool findingsDirty = false;
		bool pauseRequested = false;   // auto switched to step while a step works
		int savedEntries = 0;
		double accumulated = 0.0;    // seconds Running in earlier stretches
		double segmentStart = 0.0;
		int failuresDone = 0;
		int extraTokens = 0;
		std::string resultNote;
		std::string attemptTime;
		long long attemptStartMs = 0;
	};
}
