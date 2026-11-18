# Agent jobs: runner, budgets, journal, Jobs place (agent engine, step 2)

Status: built (core `RSCore/Agent/RedSquirrelAgentJobs.*` and `RedSquirrelAgentJobRun.*`, UI `GUI_RedSquirrelJobs.*`, tests `RedSquirrelAgentJobsTests.cpp`). Raising a budget on a running job and resuming a job after a restart are not built. The acceptance walk `tests/ui/agentjobs.rsui` (frozen, merge tier) is written before the code.
Builds on `agentpacket.md` (packet, executors, result intake) and `agentbranch.md` (agent worktree, commit cards, confirm card).

## The idea
A job is a flow preset run on the Background lane, from a packet. The preset plans the work in steps, does each step, checks it, retries a failed
check, and asks the person when retries run out. That is the existing Agent loop node, so the runner adds no second loop. What is new: a job
record, budgets, a journal saved to disk, and a Jobs place that lists running and past jobs.

## Job record
One JSON file per job: `<app data>/jobs/<job-id>/job.json`.

| Field | Meaning |
|---|---|
| `id` | `<slug>-<6 hex>`, same id as the agent branch part when there is one |
| `title` | short name shown in the list (the task title) |
| `kind` | `review` or `task` |
| `preset` | flow preset id (below) |
| `packet_id` | the packet `content_id` (12 hex) |
| `executor` | `local`, `api`, `mcp` (stub runs show `local`) |
| `status` | `Running`, `Waiting for you`, `Done`, `Failed`, `Stopped` |
| `end_reason` | empty, or `Stopped by you`, `Stopped (app closed)`, `Budget reached: steps` / `minutes` / `tokens`, or the error text |
| `budget` | `steps`, `minutes`, `tokens`: each `{limit, used}` |
| `started`, `ended` | UTC, ISO 8601 (`ended` empty while running) |
| `repo` | repository key (same key as the agent worktree folder) |
| `branch` | `agent/<job>-<id>` for a Task job once its first change exists; empty for Review |

Findings and commits stay where steps 0 and 1 keep them (result file, agent job record). The job record points at them; it does not copy them.

## A job is a flow preset
Two presets are added to the preset library (section "Agent"); both are ordinary flow files that the flow editor can open.

| Preset | Kind | Steps (flow nodes) |
|---|---|---|
| **Review a PR** (`agent-review-pr`) | Review | Build packet, Plan, then per planned step: Work, Check (read-only tools only), then Collect findings. No worktree, no commit. |
| **Task (step by step)** (`agent-task-step`) | Task | Build packet, Plan, then per planned step: Work in the worktree, Check (tests), Commit, then a Confirm pause. Task (auto) (`automode.md`) removes the pause only. |

How a preset maps to steps: the Agent loop node plans N steps (N is at most the step budget). Each journal step is one attempt of one planned step
or one fixed node (Build packet, Collect findings). The step names in the journal are the planned step texts.

## Budgets
Three limits, set when the job starts (defaults: Review 8 steps / 10 minutes / 20000 tokens; Task 6 / 30 / 40000), shown as bars in the job view.
* **steps**: attempts counted per planned step do not count, only planned steps and fixed nodes.
* **minutes**: wall time while Running; time spent in `Waiting for you` is not counted.
* **tokens**: from the loop (`tokensUsed`).
The limit is checked before each step starts. Hit: the job stops with `Budget reached: steps` (or `minutes`, `tokens`), status `Stopped`. Partial results are
kept: findings found so far, commits already on the agent branch (they stay reviewable). The person can start a new job; raising a budget of the
same job is not offered now.

## Journal
One entry per step attempt, saved to `<app data>/jobs/<job-id>/journal.json` after every entry (atomic write), so a crash loses nothing.

| Field | Meaning |
|---|---|
| `n` | 1, 2, 3 ... |
| `time` | start of the step, UTC |
| `step` | step name |
| `tool` | tool or node used (`packet_get`, `rule_check`, `symbol_find`, `file_write`, `commit`, ...) |
| `inputs` | summary of the inputs, at most 200 chars, secrets cut by `RedactSecrets` |
| `result` | summary of the result, at most 200 chars |
| `model` | model slot or source (`stub`, `local`, `rules`, `api:<name>`) |
| `tokens` | tokens of the step |
| `duration_ms` | how long it took |
| `state` | `done`, `retried`, `escalated` |

Replay means showing the journal step by step (Previous, Next). Nothing is run again, no tool is called, no file is touched.

## Retry and escalate
A failed check retries the step up to N times (default N = 2, so 3 tries in all). Each retry is a journal entry with state `retried` and the check's note.
When the tries are used up the job goes to `Waiting for you` and shows an escalation card: "Step 2 failed its check twice", the last note, buttons
**Continue** (one more try) and **Stop**. Nothing continues by itself. Continue and Stop are the Agent loop's own `Continue` and `Stop`.

## One Task job at a time per repo
Starting a Task job while another Task job of the same repo is `Running` or `Waiting for you` is refused with a reason: "A Task job is already running on this repo
(<title>). Finish or stop it first." No job record is made. Review jobs have no worktree and may run alongside any job, and alongside each other.

## Restart survival
The job list is read from `<app data>/jobs/*/job.json` at start. A record still `Running` or `Waiting for you` at start is rewritten as `Stopped` with
`end_reason` `Stopped (app closed)` (its journal and agent branch stay; the commits remain reviewable). Jobs are not resumed. Past jobs are kept
until the person removes them (no automatic deletion).

## Jobs place
A new place **Jobs** in the rail (after Tests). It is a normal place: one entry in the `Place` enum, the rail, the `place.open place=jobs` action and the
`place` key of the UI state.
* Empty state: "No jobs yet. Send a Review or Task from a branch page."
* Two lists: **Running** (including `Waiting for you`) and **Past** (newest first). Row: title, kind pill, status or end reason, budget summary, started time.
* Filter chips **All / Review / Task**.
* Open a job (row button "Open job <title>"): header with status and end reason; **Stop job** while it runs; three budget bars (steps, minutes, tokens);
  the journal table; **Replay** (Previous / Next with "Replay: step n of N"); the findings (step 0) for a Review job; the confirm card, escalation card
  and commit review cards (step 1) for a Task job. Same cards as the branch page, one implementation.
* Everything is read from the job record and journal, so past jobs open the same way after a restart.
* The job runs on the Background lane (`TaskHub`); the place only reads job state on the UI thread.

## Order of work
1. Job record, budget check, journal writer and reader (pure RSCore, tests: budget stop for each limit, journal round trip, restart rewrite).
2. The two presets and the runner that starts them from a packet; one-Task-per-repo check.
3. Jobs place: lists, filter, open job, journal, replay, budget bars, Stop.
4. Escalation card; reuse of the step 1 cards inside the job view; `agent.stub_review` and the stub options.

## Status of open areas
Auto mode for Task: built (docs/plans/automode.md). Raising a budget on a running job: not built. Real model and API executors run the same presets; only the stub is
used by tests. Resuming a job after restart: not built.
