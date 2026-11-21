# Demo fixture: one repository and its recorded Azure DevOps replies

`bash tests/ui/fixtures/demo_repo.sh <target_dir>` makes `<target_dir>/focus-demo` (the clone) and `<target_dir>/origin.git` (the
server snapshot, `origin`). Fixed authors and dates: the hashes are the same on every run. No network. About 1 second.
Replies for the Azure DevOps sync: `tests/ui/fixtures/demo_ado` (setting `ado_replay_folder`), made by `gen_demo_ado.py`
(same file naming as `RecordedFileName`; organisation Contoso-DevOps, project/repository Demo, signed in as Alex Morgan).
`DEMO_DIRTY=tracked` also leaves a modified tracked file (README.md) in the working tree.

## State after the script
- Checked out: `feature/replay-demo` (5 own commits, fork before master moved). Working tree: untracked `NOTES.txt`, `scratch/`.
- `master` (local) is 1 commit behind `origin/master` (`Merged PR 1173: Remove Erase button`); the server itself is 1 more
  commit ahead (`Merged PR 1176: Log the planner time`), so "Fetch" brings something. Remote-tracking refs are the earlier fetch.
- 36 commits on master (19 Oct - 18 Nov 2026), team commit format, tags `v0.1.0`, `v0.2.0` (annotated).

## Code base (src/, tests/)
Flat core: `Types.h` (Limits, Clamp, Scale, Inside), `Axis.h/.cpp` (Axis::Move calls Clamp and Scale; Drive::MoveTo), `Drive.h/.cpp`
(Drive::Run calls Axis::Move), `AxisTest.cpp`, `Log`, `Calc` (display calculator), `Path.h`. Modules: `src/planner` (PathPlanner,
Profile), `src/io` (Device base; Sensor and Valve derived; ConfigReader). Tests (gtest-style `TEST(Suite, Name)`): `src/AxisTest.cpp`,
`tests/AxisTests.cpp` (`Axis.RetriggerKeepsTarget`, assert at line 12), `IoTests.cpp` (`Io.ReadsBackSmall`), `PlannerTests.cpp`,
`DriveTests.cpp`. Also `CMakeLists.txt`, `README.md`, `.gitignore`, `.env` (made-up values, tracked: for the secret-file rule),
`.redsquirrel/rules.json` (example rules and three guideline cards), `samples/replay-axis/` (the replay sample).

## Branches
| Branch | What |
|---|---|
| `master` | see above |
| `story/1145-axis-limits` | PR !1174, 3 commits by Alex Morgan: Axis::Move(target, limits), clamp test, refuse beyond the hard stop |
| `story/1172-planner-profile` | PR !1172, 2 commits (Sam Rivera): ProfileToXml |
| `story/2102-valve-cmd` | conflicts with master in `src/io/Valve.cpp` (merge-tree shows one conflict) |
| `story/2110-soft-limit` | 4 commits (Robin Chen): soft limit, config, test, fix after the backlash |
| `story/2101-retrigger` | 3 commits on master's tip |
| `story/1114-mine` | 2 own commits on origin/master (retrigger + test) |
| `story/1031-old` | 1 old commit |
| `bugfix/1174-empty` | no own commit (at origin/master) |
| `feature/backend-timing-log` | 2 commits, no PR |
| `feature/replay-demo` | 5 own commits (clamp, trace, its revert, home speed, docs) on `samples/replay-axis`; replay onto origin/master drops the clamp commit (same patch), the squashed PR holds the home speed, the README commit conflicts |
| `backup/feature/replay-demo-old` | old backup at `feature/replay-demo~2` |
| `story/2201-retrigger-review` .. `story/2205-calc-comment` | review branches, one commit each (2201: 3), seeded slips marked `// demo: <rule>` |
| `story/90-filler` .. `story/929-filler` | 30 filler branches (long branch lists) |
| `guidelines/main`, `feature/soft-limit` | separate (orphan) history of the guidelines script: `strcpy`, `goto`, `sprintf`, a commit that breaks the format |

## Azure DevOps replies (demo_ado)
- !1174 active, `story/1145-axis-limits` -> master, author Alex Morgan, reviewers Sam Rivera (required, no vote), Jordan Lee (approved);
  threads: one system, one active on `/src/Axis.cpp` line 17 (Sam Rivera), one fixed on `/src/AxisTest.cpp` line 30 (with a reply);
  checks: work item linking approved, comment requirements queued, build approved, reviewers queued. Linked story 1145.
- !1172 active, `story/1172-planner-profile`, author Sam Rivera; one active thread on `/src/planner/Profile.cpp` line 17; build check rejected.
- !1173 completed (`bugfix/1173-remove-erase`, merged as `Merged PR 1173`, branch not in the repo).
- Work items: 1145 "Limit the axis target" (acceptance: "The target is clamped to the limits.", "A move beyond the limit is refused.",
  "Tests added or updated"), 1172 "Export a motion profile as XML", 1173 Bug "The Erase button does nothing" (closed), 1180 new story (tag ToDescribe).
- Not recorded (404): work item comments, anything else.

## Known edge cases
- `src/Axis.cpp` differs per branch on purpose: `master` has `Move(double)`, `story/1145-axis-limits` has `Move(double, const Limits&)`.
- The review branches append C-style `Retrigger(int)` to `src/Axis.cpp` (as before); they do not compile against the class, they are only text.
- Names of the other old makers that exist only partly: `story/2101..2110` keep their names but their content is this code base; there is no
  `demo/Valve.cpp` (it is `src/io/Valve.cpp`), no `AxisPanel.cpp`, no llama.cpp files.
- The recorded Azure DevOps names (Alex Morgan etc.) are invented, the same as in `world_ado`.
