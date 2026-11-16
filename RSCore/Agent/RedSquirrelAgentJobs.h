#pragma once

// Agent jobs (Phase 3, step 2): the record of a job, its budgets, its journal and the store that keeps them on disk. A job is a flow
// preset run from a packet on the Background lane (the runner is RedSquirrelAgentJobRun.h); this file is the data and the files, pure
// and thread-safe by value (no globals): one folder per job, <data>/jobs/<job-id>/{job.json, journal.json, result.json}. Every file is
// written atomically (name.tmp, then moved over), so a crash loses at most the entry being written. Nothing here runs git, a model or a
// network call. Plan: docs/plans/agentjobs.md.

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	// The three limits of a job. The limit is checked before each step starts; the first one used up stops the job.
	struct AgentJobBudget
	{
		int stepsLimit = 6;
		int stepsUsed = 0;
		int minutesLimit = 30;
		double minutesUsed = 0.0;   // wall time while Running; time spent waiting for the person is not counted
		int tokensLimit = 40000;
		int tokensUsed = 0;

		static AgentJobBudget ForKind(const std::string& kind);   // review: 8 steps, 10 minutes, 20000 tokens; task: 6, 30, 40000
		// "" while all three have room; else "steps", "minutes" or "tokens" (the first one used up, in that order).
		std::string Exhausted() const;
		std::string Summary() const;   // "4 of 8 steps"
	};

	// Auto mode (docs/plans/automode.md): a Task job either waits for the person after every step (Step, the default) or does all its steps and lets the
	// person review the commits at the end (Auto). Both stop and ask on a failing check, a budget, an approve-class tool and the final move of the person's branch.
	enum class AgentTaskMode { Step, Auto };
	const char* AgentTaskModeName(AgentTaskMode mode);                              // "step", "auto"
	AgentTaskMode AgentTaskModeFromText(const std::string& text, AgentTaskMode fallback = AgentTaskMode::Step);   // "auto" or "step", any case; else the fallback

	// job.json
	struct AgentJobMeta
	{
		int version = 1;
		std::string id;          // <slug>-<6 hex>, the same name as the agent branch part of a Task job
		std::string title;
		std::string kind = "task";   // "review" or "task"
		std::string preset;      // flow preset id: agent-review-pr, agent-task-step
		std::string packetId;    // packet content id (12 hex)
		std::string executor = "local";
		std::string status = "Running";   // Running, Waiting for you, Done, Failed, Stopped
		std::string endReason;   // empty, "Stopped by you", "Stopped (app closed)", "Budget reached: steps|minutes|tokens", or the error text
		AgentJobBudget budget;
		std::string started;     // UTC, ISO 8601
		std::string ended;       // empty while the job is not over
		std::string repo;        // repository key (AgentRepoKey), the same key as the agent worktree folder
		std::string branch;      // agent/<job>-<id> for a Task job; empty for a Review job
		std::string mode = "step";   // "step" or "auto" (Task jobs); a file without the field reads step
		int confirmsAsked = 0;       // between-step confirm cards the job showed (0 for a clean auto job)

		bool IsTask() const { return (kind == "task"); }
		bool Over() const { return (status == "Done" || status == "Failed" || status == "Stopped"); }
		bool Active() const { return !Over(); }   // Running or Waiting for you
		std::string KindLabel() const { return (IsTask() ? "Task" : "Review"); }
		// steps, minutes or tokens when the job stopped on a budget; "none" otherwise.
		std::string StopReason() const;
		bool IsAuto() const { return (mode == "auto"); }
	};

	// One line of journal.json: one attempt of one step.
	struct AgentJobEntry
	{
		int n = 0;                  // 1, 2, 3 ...
		std::string time;           // start of the step, UTC
		std::string step;           // step name
		std::string tool;           // packet_get, rule_check, symbol_find, findings_collect, file_write, commit ...
		std::string inputs;         // at most 200 characters, secrets cut
		std::string result;         // at most 200 characters
		std::string model;          // stub, local, rules, api:<name>
		int tokens = 0;
		long long durationMs = 0;
		std::string state = "done";   // done, retried, escalated
		// A tool call (Phase 3 step 3): its class, whether it was allowed, and the denial sentence. Empty for a plain step row.
		std::string cls;          // read, change, approve
		std::string outcome;      // allowed, refused, declined
		std::string reason;
		// A row of a nested flow (Run flow, docs/plans/mergeflow.md): parent is the n of the Run flow row, depth 1, 2 ... Both 0 for the job's own rows.
		int parent = 0;
		int depth = 0;
		bool IsToolCall() const { return !cls.empty(); }
	};

	// A row a nested flow adds to its job's journal (Run flow, docs/plans/mergeflow.md); the job gives it n, time, parent and depth.
	struct AgentNestedRow
	{
		std::string step;                 // "Check the branches"
		std::string tool;                 // merge.begin, build ... or the node type
		std::string cls;                  // read, change, approve; empty for a plain node
		std::string outcome;              // allowed, refused, declined, confirmed ...
		std::string reason;
		std::string inputs;
		std::string result;
		std::string model = "rules";
		std::string state = "done";
		long long durationMs = 0;
	};

	// A Review job's finding (the result file; the job record points at it).
	struct AgentJobFinding
	{
		AgentJobFinding() = default;
		AgentJobFinding(std::string check, std::string path, int line, std::string severity, std::string text)
			: check(std::move(check)), path(std::move(path)), line(line), severity(std::move(severity)), text(std::move(text))
		{
		}
		std::string check;      // the rule id
		std::string path;
		int line = 0;
		std::string severity;
		std::string text;       // the reason
		// Phase 3 step 4 (the PR review job, docs/plans/prreview.md); empty for the older scripted jobs.
		std::string id;           // <rule>@<path>:<line>
		std::string evidence;
		std::string source;       // rules, local, api:<name>
		std::string explainedBy;  // rules or local
		std::string confidence;   // high, medium, low
		int rank = 0;             // 1 = look first
		std::string symbol;
		std::vector<std::string> alsoSeenBy;
	};

	nlohmann::json AgentJobMetaToJson(const AgentJobMeta& meta);
	bool AgentJobMetaFromJson(const nlohmann::json& json, AgentJobMeta& meta);
	nlohmann::json AgentJobEntryToJson(const AgentJobEntry& entry);
	AgentJobEntry AgentJobEntryFromJson(const nlohmann::json& json);

	// A text for the journal: secrets cut (RedactSecrets), at most 200 characters, never cut inside a UTF-8 character.
	std::string AgentJobClip(const std::string& text);

	// ---- the files --------------------------------------------------------------------------------------------------------------

	std::filesystem::path AgentJobsFolder(const std::filesystem::path& dataFolder);                       // <data>/jobs
	std::filesystem::path AgentJobFolder(const std::filesystem::path& dataFolder, const std::string& id);   // <data>/jobs/<id>

	bool AgentJobSaveMeta(const std::filesystem::path& dataFolder, const AgentJobMeta& meta, std::string& error);
	bool AgentJobSaveJournal(const std::filesystem::path& dataFolder, const std::string& id, const std::vector<AgentJobEntry>& journal, std::string& error);
	// note: one line for the result ("nothing to review: the branch has no commit of its own"); saved in result.json beside the findings.
	bool AgentJobSaveFindings(const std::filesystem::path& dataFolder, const std::string& id, const std::vector<AgentJobFinding>& findings, std::string& error,
		const std::string& note = std::string());
	std::string AgentJobLoadResultNote(const std::filesystem::path& dataFolder, const std::string& id);
	std::vector<AgentJobEntry> AgentJobLoadJournal(const std::filesystem::path& dataFolder, const std::string& id);
	std::vector<AgentJobFinding> AgentJobLoadFindings(const std::filesystem::path& dataFolder, const std::string& id);
	// Every job.json under <data>/jobs, oldest first (started, then id). A folder with no readable job.json is skipped.
	std::vector<AgentJobMeta> AgentJobLoadAll(const std::filesystem::path& dataFolder);

	// App start: a record still Running or Waiting for you is rewritten as Stopped with the end reason "Stopped (app closed)". Its journal,
	// result and agent branch stay; jobs are not resumed. Returns the ids rewritten.
	std::vector<std::string> AgentJobsMarkStopped(const std::filesystem::path& dataFolder);

	// ---- rules ----------------------------------------------------------------------------------------------------------------------

	// What the Task's confirm card shows, from the job's own state and nothing else (the agent branch record lags it): a step works
	// ("Running step k of N"), the job waits after step k ("Step k of N done" with Continue and Stop here), or no confirm card
	// (the job is over, or it asks something else: its escalation or approval card).
	enum class AgentConfirmPhase { None, Running, Paused };
	AgentConfirmPhase AgentConfirmCardPhase(const AgentJobMeta& meta, bool asksSomethingElse);

	// Why a job needs the person, one word for the ui_state key job_waiting_reason: step_confirm (the card between steps), escalation (retries used up on a
	// failing check), approval (an approve-class tool), merge_confirm (the final move of the person's branch), budget (the job stopped on a budget);
	// "none" when the job does not wait for the person.
	std::string AgentWaitingReason(const AgentJobMeta& meta, bool escalation, bool approval, bool confirmCard);

	// Starting a Task job while another Task job of the same repository is Running or Waiting for you is refused: the reason, or "" when it
	// may start. Review jobs are never refused.
	std::string AgentJobRefusal(const std::vector<AgentJobMeta>& jobs, const std::string& kind, const std::string& repo);
}
