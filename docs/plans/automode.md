# Auto mode for Task jobs (Phase 3, step 7)

Status: built (core: RSCore/Agent/RedSquirrelAgentJobRun.* and RedSquirrelAgentJobs.*; UI: GUI_RedSquirrelJobs.*, GUI_RedSquirrelAgentBranch.*; tests: RedSquirrelAgentAutoModeTests.cpp). The acceptance walk `tests/ui/automode.rsui` (frozen, merge tier) is written before the code.
Builds on `agentjobs.md` (runner, budgets, journal, escalation), `agentbranch.md` (agent branch, commit cards, confirm card) and `mergeflow.md`
(the nested Merge agent branch flow and its final Confirm).

## The idea
Today a Task job runs step by step: after every step's commit the job waits on a confirm card ("Step 2 of 3 done", Continue / Stop here). The owner
asked for "auto later: does it all and then checks with the user". Auto mode removes the **between-step confirm** and nothing else. The job still
plans, works, checks and retries the same way, still makes one commit per logical step on the agent branch only, spends the same budgets and writes the
same journal. At the end the person reviews all commits at once. Step by step stays the default everywhere.

## Choosing the mode
The mode belongs to a job and is chosen when it starts (`job.json` field `mode`: `step` or `auto`; a file without the field reads `step`).
* Preset **Task (auto)** (`agent-task-auto`) next to **Task (step by step)** in the Agent section. Same flow, the Agent loop node has `mode=auto`.
* A mode switch at the top of the Jobs place ("New Task jobs: Step by step / Auto") decides the mode of the next Task job (Fix this, and `agent.stub_task` without `mode`).
  It changes the next job only, not the setting.
* `do "agent.stub_task" mode=auto` (and `mode=step`). Without `mode` the switch decides, and the switch starts at the setting.
* Setting `agent_task_mode_default` (`step` or `auto`, default `step`). It is what the switch shows after a restart.

## What auto does and does not do
| Situation | Step by step | Auto |
|---|---|---|
| Between two steps | confirm card, Continue / Stop here | no card, the next step starts (a journal row says nothing extra) |
| After the last step | the job ends (a named stub job also waits once) | the job ends `Done`; the review card appears |
| Check fails | retries up to N, then the escalation card | the same: retries, then **Needs you** |
| Budget used up | `Stopped`, `Budget reached: ...` | the same, shown as **Needs you: budget reached (...)**; commits stay reviewable |
| Approve-class tool (e.g. post to Azure DevOps) | Confirm card | the same Confirm card, never skipped |
| Read / change tools | run freely inside the worktree | the same |
| Merge agent branch (nested) | runs at the end when asked | may run `merge.begin / resolve / commit`; **the final move of the person's branch always asks** (Confirm move) |
| Push, fetch, checkout of the person's branch | never | never |

"Needs you" is one idea with four causes: `escalation` (retries used up on a failing check), `budget`, `approval` (an approve-class tool) and
`merge_confirm` (the final move). The job stays `Waiting for you` (or `Stopped` for a budget) and nothing continues by itself. A person who is away
finds it the same way after a restart as today: the job reads `Stopped (app closed)`, the commits stay.

## The review card at the end
When an auto job is over and has commits that nobody decided, the job view and the branch page show one card:

    3 commits waiting
    #1  feat(stub): change 1  (waiting)
    #2  feat(stub): change 2  (waiting)
    #3  feat(stub): change 3  (waiting)
    [Accept all]

* **Accept all** marks every undecided commit accepted (no git change, as Accept). A commit whose tests failed is not accepted by Accept all; it keeps its own "Accept anyway".
* **Skip n** and **Edit message n** are the existing per-commit actions (rebuild of the agent branch inside the worktree). They sit on the commit cards right under the review card, so there is one set of buttons and no duplicate label.
* Reviewing can wait: Home keeps saying "N commits waiting" (sum over jobs) until every commit is decided. After the last decision the usual summary line reads "2 commits accepted, 1 skipped".
* The card exists for step-by-step jobs too once they are over and have undecided commits, so one implementation serves both.

## Switching the mode of a running job
* **Auto to step**: button **Pause after this step** while the job runs in auto. The step that works finishes (its commit is made), then the confirm card appears and the job waits. The job's mode reads `step` from the click on.
* **Step to auto**: allowed between steps, i.e. on the confirm card: **Continue in auto mode** (sets auto and continues). While a step works the switch is not offered.
* A switch never changes budgets, retries or the journal.

## State keys (ui_state)
| Key | Meaning |
|---|---|
| `job_mode` | `auto` or `step`, of the open job |
| `job_confirms_asked` | how many between-step confirm cards the open job has shown (0 for a clean auto job) |
| `job_waiting_reason` | `none`, `step_confirm`, `escalation`, `budget`, `approval`, `merge_confirm` |
| `commits_waiting` | unreviewed commits of jobs that are over, over all jobs (what Home says) |
| `job_mode_next` | the mode the Jobs place switch will give the next Task job |

## Safety
Everything an auto job writes stays on the agent branch in the agent worktree, as before. Nothing is pushed, no network is used, no Azure DevOps key is read.
The person's branch, HEAD, index and files change only through the merge Confirm, as in `mergeflow.md`.

## Where it lives
* `AgentTaskMode`, `mode` and `confirms_asked` in `job.json`, `AgentWaitingReason`: `RedSquirrelAgentJobs.*`. A file without the fields reads step / 0.
* `AgentJobRun::SetMode / Mode / PauseRequested / ConfirmsAsked / WaitingReason`: `RedSquirrelAgentJobRun.*`. The mode is read when a step has passed its check, so a switch reaches a running job. Auto to step never refuses (until the job is over); step to auto refuses while a step works ("between steps, on the confirm card"). Review jobs refuse both.
* `AgentAcceptAll` / `AgentAcceptAllCount`: `RedSquirrelAgentBranch.*`.
* Preset `agent-task-auto` (loop node property `mode=auto`), setting `agent_task_mode_default`.
* Pause after this step and Continue in auto mode run on the Background lane (the switch saves the job file).

## Order of work
1. This plan and the frozen script `tests/ui/automode.rsui`.
2. Core: `AgentTaskMode`, `mode` in the job record, the runner's mode switch and `ConfirmsAsked / WaitingReason`, `AgentAcceptAll`, the setting; unit tests (`RedSquirrelAgentAutoModeTests.cpp`).
3. UI: preset **Task (auto)**, the mode switch, `agent.stub_task mode=`, the review card, Pause after this step, the state keys.

## Status of open areas
Real model executors use the same switch; only the stub is walked. Raising a budget on a running job: not built. Auto for Review jobs: not applicable (they never ask between steps).
