# Guide me routes (Phase 2)

Status: built (RSCore/GuideMe, ui GUI_RedSquirrelGuideMe, data/guideme). It was written as a design before any code. The only related older things are the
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

`data/guideme/routes/*.json`, one route per file, checked against `data/guideme/routes.schema.json`.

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

Events: `branch.focused` (the focus hub picks a branch), `git.page.opened` (the Git place shows a page; `page` is overview, update, changes, history or
branches, and `changes` is the PR & commit page, which `git.page` also accepts under that name), `pr.checks.ran` (the PR checks finished), `tests.static.ran`
(a static run finished), `review.done` (the review of a branch is built or shown). They are reported on `GuideEventBus` and drained once a frame.
Test actions: `guideme.open`, `guideme.reload` (folder; empty is the shipped routes), `guideme.demo_world` (clean progress for this repository), `guideme.start`,
`guideme.skip`, `guideme.leave`, `guideme.close`, `guideme.restart`. `guideme.event` is deliberately not offered (the walk must use the real actions).
`pr.review_branch` without a branch takes the focused one. See the header of `tests/ui/guideme.rsui`.

## Acceptance

`tests/ui/guideme.rsui` (frozen, tier merge). Repository `focus-demo` (`tests/ui/fixtures/focus_repo.sh`), branch `bugfix/1174-empty`. It changes only by a decision, not to fit the code.
Unit tests: `RSCore/Tests/RedSquirrelGuideMeTests.cpp` (loader problems, ticking, skip, resume, progress per repository).
