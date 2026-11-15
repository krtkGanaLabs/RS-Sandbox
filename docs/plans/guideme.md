# Guide me routes (Phase 2)

Status: design, written before any code. Nothing in the repository mentions a "Guide me" feature yet. The only related things are the
*Replay branch (guided)* flow presets (`RSCore/Agent/RedSquirrelDefaultFlows.cpp`) and the Home tour (`tests/ui/tour.rsui`); both stay as they are.
The project plans (docs/plans did not exist in this worktree) were not available, so nothing here overrides them.

## What it is

A newcomer picks a goal and gets a **route**: an ordered list of steps through the app. Examples: "Understand this repo", "Review a branch
before merge", "Find why a test fails", "Set up nightly checks". Opened from a **Guide me** button on Home.

## A step

* **Place**: where it happens (Git, PR, Tests, ...). The route panel has a "Go there" button that opens that place and page.
* **Highlight**: the one control to use gets a ring and a short label. The highlight follows the control, never blocks it.
* **Why**: one or two plain sentences on what the step gives you.
* **Done when**: an app event (for example `branch.focused`, `pr.checks.ran`). The step ticks itself when the event happens. There is no "Next" button.
* **Skip**: every step can be skipped (unless the route marks it `required`). A skipped step shows as skipped, not done.
* **Note**: one line per finished step for the summary (what was found or done), filled from the event's data (counts, branch name).

## The route panel

A side panel (not a modal) with the route title, "step 2 of 5", the current step, the list of all steps with tick / skipped / open, and
**Leave**. Leaving keeps the progress. **Resume** is shown on the Guide me page and on Home for a route that was left half way.
When the last step is done or skipped the panel turns into the **summary card**: each step with its note, what was skipped, and a Close button.

## Progress

Kept per repository in the app's own store (not in the repository): route id, route version, state per step, notes, started and last-used time.
A route whose file changed its steps (version differs) starts again for that repo, with a line saying so.

## Routes are data

`data/guideme/routes/*.json`, one route per file, checked against `data/guideme/route.schema.json`.

    { "id": "review-branch", "version": 1, "title": "Review a branch before merge", "goal": "...",
      "steps": [ { "id": "pick", "place": "git", "page": "branches", "highlight": "Focus on this branch",
                   "title": "Pick the branch", "why": "...", "done_on": "branch.focused",
                   "note": "Reviewing {branch}", "required": false } ] }

Rules: ids are unique; at least one step; `done_on` must be a known app event (the list is in the schema); `highlight` is a visible control label.
New routes need no code. A route file that fails the schema is **not loaded**: the Guide me page lists it under "Problems" with the file, the
step and the reason ("review.json: step 3 'checks': unknown event 'pr.chekcs.ran'"). Other routes keep working. It never crashes and never loads half a route.

## Rules

Offline: no network, no model needed to walk a route. Guide me only shows and highlights; it never runs a step for the person and never pushes,
commits or writes to the repository. The person does the real action; the app event ticks the step.

## Events and actions needed (new)

Events: `branch.focused`, `git.page.opened`, `pr.checks.ran`, `tests.static.ran`, `review.done`. Test actions: `guideme.open`, `guideme.reload`,
`guideme.event` is deliberately not offered (the walk must use the real actions). See the header of `tests/ui/guideme.rsui`.

## Acceptance

`tests/ui/guideme.rsui` (frozen, demo world, tier merge). It changes only by a decision, not to fit the code.
