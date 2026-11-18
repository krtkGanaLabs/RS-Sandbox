# Windows test suite

The Windows suite builds the app and the unit tests, then plays the click scripts of `tests/ui` against the real app. The manifest
`tests/ui/suite.json` lists every script with its maker (which repository or world it needs), tier, time limit, whether it is
frozen, and a one-line purpose. Nothing runs that is not in the manifest, and the unit tests fail when a script and the manifest differ.

## Tiers

A tier runs its own scripts and those of the tiers below it.

| Tier | When | What |
|---|---|---|
| fast | on each merge batch | about six scripts covering Home, Code, PR, Git, Chains and GEAR; under 5 minutes in total |
| merge | on each merge batch, after fast | the pages most merges touch: PR checks, branch update, chain editor, integration, focus pages, guidelines |
| full | at integration points | every other script on the llama repository and the fixtures |
| nightly | every night | everything, plus the world scripts (the demo world), the freeze probe `hangprobe`, and the scale run (see below) |

`python tools/queue/suite_requests.py <tier>` prints the queue request lines for a tier: first `buildtest`, then the unit tests
`RedSquirrelTests` and `RedSquirrelGearRecorderTests`, then one `uitestset <maker> a,b,c limit=N` per maker, the world scripts as single
`uitest` lines, and `hangprobe` with `work=hang` at nightly. (The request syntax is taken from the queue history; check it against the watcher.)

## Guards

* **Unit tests run first.** The queue builds and runs `RedSquirrelTests` before any script, so a drifted manifest fails before an app starts.
* **Manifest and scripts agree.** Every `.rsui` is in `suite.json` and the other way round; every script loads; its `# maker:` header line matches
  the manifest; frozen scripts are marked both in the manifest and in their header.
* **Script rules** (checked by the unit test; a frozen script, whose steps may not change, can be excused per rule with `lint_allow`):
  1. A script on an indexed repository (llama, guidelines) waits for its index before the first step that needs data: `wait ready index`, or an
     `expect state` on `index_ready`. (Readiness of the app itself is implicit, see below.)
  2. Every `scroll` has a `hover` within the 3 steps before it, or an explicit step count, so it never scrolls at an unknown place.
  3. No `wait` is longer than 10 s. Wait for what the step needs instead.
* **Implicit wait.** Before the first step of every script, frozen ones included, the runner waits up to 90 s for `app_ready=yes`. If it never comes,
  step 1 fails with the screen state and the script goes on, so a slow start is reported as one clear failure.
* **`wait ready [index]`.** The runner waits (up to 90 s, or the step timeout when longer) until the app reports `app_ready=yes` (window drawn,
  startup repository list arrived) and `repo_open=yes`. With `index` it also waits for `index_ready=yes` (no index run active, the repository has an
  index). Use `index` only for a repository that is already indexed; a fresh fixture repository would wait for an index nobody starts.
  The keys are in the screen state (`ui_state`, `expect state`).

## Freeze watch

While a click script runs, the runner watches every frame. The app measures each frame with `SlowFrames` (the same numbers as the
`WARN Slow frame` log line, read directly, not parsed from the log). A frame is a **freeze** when it is over 1000 ms, or over 250 ms and
spent in a scope marked `SlowKind::Wait` (a wait, lock or IO on the UI thread; the database calls are marked so). Freezes go into the report as a
"Freezes" section (`report.md`) and a `freezes` array (`report.json`) with time, frame length, the panel that drew slowest, the waiting scope
and the step line. A script with a freeze **fails**.

Not counted: the first 10 s after the script started (startup, first open of the repository), and the step after an `allow freeze` line:

    allow freeze
    click "Rebuild index"

`allow freeze` is for a deliberately heavy step. It covers the one step after it; a following `wait` or `expect` that still sees the freeze needs its
own `allow freeze` before it. Put new wait/lock/IO code on the UI thread in a `SlowScope(name, SlowKind::Wait)` so the watch sees it.

## Golden screenshots

A script can compare the screen with a picture a person accepted:

    expect screenshot "home-start" tolerance=1 mask=240,60,1340,170;240,560,1340,420

The step takes the frame like `screenshot` (the PNG is encoded on a Background task) and the comparison runs when the script is over, after every
picture is written. The golden is `golden/<script name>/<name>.png` next to the script file (`tests/ui/golden/home/home-start.png`).

* **How it compares.** Pixel by pixel. A pixel differs when any colour channel is off by more than 16. The step fails when more than `tolerance`
  percent of the pixels differ (0.5 when not given). A picture of another size differs in every pixel outside the common part.
* **Masks.** `mask=x,y,w,h` (several with `;`, in window pixels, top left is 0,0) leaves a moving area out of the comparison: a clock, counts, timings,
  dates. Masked pixels are not counted in the percentage. Keep masks as small as the moving thing; a mask over a whole page tests nothing.
* **Tolerance.** Raise it only for noise that cannot be masked (anti-aliasing of moving text). A real change of a layout is far over 1 percent.
* **No golden yet counts as new and fails.** Nothing passes silently: a new `expect screenshot` fails on its first run on purpose.
* **What a failure leaves.** In the shots folder: `<name>.png` (this run), `<name>.golden.png` and `<name>.diff.png` (golden washed out, red where
  different, blue-grey where masked). `report.md` has a "Screenshot changes" section and `report.json` a `screenshots_changed` array with name, state
  (`changed`, `new` or `error`), percent and files.

### Accepting or rejecting

1. Open `report.md` of the run and look at each listed picture: `<name>.diff.png` first, then `<name>.png` against `<name>.golden.png`.
2. If the change is wanted (a deliberate layout or text change), accept it from the repository root:

       python tools/golden/accept.py <run folder>\shots home-start flowedit-canvas
       python tools/golden/accept.py <run folder>\shots --all

   This copies the chosen `<name>.png` files into `tests/ui/golden/<script>/` and writes `accepted.json` (and, with `--list`, `changes.json`) in the
   shots folder for a review page. Commit the new pictures with the change that caused them.
3. If the change is not wanted, it is a bug: fix the app, do not touch the golden.

Never accept blindly. A golden taken from a broken screen makes the broken screen the expected one. `--all` is for a new script whose every
picture was looked at one by one. Goldens come from the Windows run, with the same window size, theme and fixture repository as the suite uses; a
picture made on another machine setup will differ in fonts and spacing.

Status: the start page, the chain editor canvas and the Git history have golden pictures. The chain editor canvas golden was re-accepted on 2026-11-18 after the Chain wording change, and the Git history golden was re-taken with the ages, the fetch chip and "Fetched origin" masked.

## Failures that must be loud

* A script with **no report** counts as FAIL, not as "nothing to compare". The same for a **missing test executable** ("exe not found").
* A suite named in a result but not run is a FAIL.
* **Flaky policy.** A test that fails and then passes on a rerun is reported as **FLAKY** with its name, never hidden and never counted as a clean pass.
  The one known case is `SyncTest.ReadsAndSmallWritesStayQuickWhileTheLinksAreSaved`; it is listed as FLAKY while it keeps doing this.
* A script not run for a long time is not safe: the full tier exists so every script runs at least at each integration point.

## Needs the PC (watcher side, not done in the repository)

1. Run every suite named in a result, and treat "exe not found" and "no report" as FAIL with a non-zero exit code.
2. A `world` maker that builds the demo world itself (`fixtures/world_repo.sh`, `world_ado`), so nobody swaps folders by hand.
3. An `uitestsuite <tier>` action that reads `suite.json` and expands to the request lines above.
4. Capture the app's stderr next to the report, so a crash before the first step is visible.
5. Report FLAKY (fail, then pass on rerun) by test name in the result.
6. A `scale` action for the nightly tier (see "Scale run"): generate the repository, run `RSScaleTests` with `REDSQUIRREL_SCALE_REPO` set, delete the
   repository, and fail the night when the test fails. Until it exists, `python tools/queue/suite_requests.py nightly --notes` prints the steps as comments.

Status (2026-11-18): the `world` and `self` makers exist and the world scripts run in the queue. A hang guard kills a test that is silent for 150 seconds as HUNG and the shard goes on. The other items were not re-checked against the watcher for this page.

## Scale run

`RSScaleTests` (RSCore, `RSCore/Tests/RedSquirrelScaleTests.cpp`) indexes a large synthetic repository with the real indexer and times the steps
people wait for: full index, a run with nothing changed, a run after 1% of the files changed, the link stages, the Atlas, 20 searches, a
static-analysis dry run (jobs built for every file, a stub in place of the tools, no compiler needed) and opening the repository list.
It is skipped unless `REDSQUIRREL_SCALE_REPO` is set, so the normal unit-test run is unaffected.

Steps for the queue (about 5000 files, 120k symbols, about 45 MB; without `--history`, which only matters for the Git pages):

    python tests/scale/gen_scale_repo.py <work>\scale_repo --files 5000 --modules 40 --seed 1
    set REDSQUIRREL_SCALE_REPO=<work>\scale_repo
    RSScaleTests.exe                       (--update-baseline writes this run as the new baseline of this platform)
    rmdir /s /q <work>\scale_repo

* The generator is seeded and byte-identical for the same options, so numbers are comparable from night to night. It needs only Python.
* The test writes `tests/scale/results/<date>-<machine>.json` (steps in ms, counts, database size, peak memory, per-stage times and a
  `suspicious` list) and compares `steps_ms` with the entry of its platform in `tests/scale/baseline.json`. A step that is more than 20% **and** more
  than 40 ms slower is a failure. The `windows` entry does not exist until the first run on the PC with `--update-baseline`; until then the run only records.
  A baseline taken on another repository size is refused (regenerate with the same options).
* Give it a quiet machine and the release build; debug builds and a running antivirus scan change the numbers by factors, not percent.
* Disk: repository about 45 MB, index database a few hundred MB while it runs (removed afterwards).
