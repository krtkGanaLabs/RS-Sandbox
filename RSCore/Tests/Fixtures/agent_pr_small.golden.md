# Review story/1145-axis-limits against its story

Goal: Review this pull request against its story and the team's rules. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master · abc1234
Where: module `src`
Size: Small · ≈838 tokens

## Answer format

1. Findings, one per line: file:line · severity (high/medium/low) · problem · suggested fix.
2. Story check: each acceptance criterion → met / not met / unclear, with file:line.
3. Missing tests.
4. Verdict only on what is shown; list what is missing under Gaps.
Gaps (left out by this packet): the content of `.env` [secret file by name, never read]; whole changed functions and callee bodies [Small].
Other gaps: what else you needed that is not named above, at most 3 lines, or "none".

## Facts (computed)

Computed from the diff, the index and the branch's files; each line names where to check it.

- 2 files read, 1 secret by name not read; 1 changed function (0 new, 0 with a changed signature).
- Test `Axis_Moves` src/AxisTest.cpp:1 — `Axis::Move`: calls it directly (1 argument, src/AxisTest.cpp:4); its file is not part of this PR.

## Contents

- C1 Story
- C2 Pull request
- C3 Files
- C4 Commits
- C5 Changed functions and callers
- C6 Diff
- C7 Tests reaching the change
- C8 Team rules and check findings
- C9 Your notes

## C1 Story

**Story 1145: Limit the axis target** · Active

Description:

The axis must not move beyond its limits.

Acceptance criteria:

- The target is clamped to the limits.
- A move beyond the limit is refused.

## C2 Pull request

Title: Clamp the axis target
Source → target: story/1145-axis-limits → master

Description:

(empty)

## C3 Files

| File | + | - | Changed functions |
|---|---|---|---|
| `.env` | 1 | 0 | 0 |
| `src/Axis.cpp` | 1 | 1 | 1 |
| `src/Zebra.cpp` | 1 | 0 | 0 |

## C4 Commits

- abc1234 fix(axis): clamp the target
- def5678 test(axis): move is clamped

## C5 Changed functions and callers

- `src/Axis.cpp`
  - `Axis::Move` src/Axis.cpp:1
    - called from `Axis::Home` src/Axis.cpp:20 — unknown
    - called from `Drive::Run` src/Drive.cpp:4 — unknown
- `src/Zebra.cpp`

## C6 Diff

### src/Axis.cpp (+1 -1)

In `Axis::Move`:

```diff
@@ -1,4 +1,5 @@ int Axis::Move(int target)
 {
+	int limited = Clamp(target);
-	int limited = target;
 	return (limited * kScale);
 }
```

### src/Zebra.cpp (+1 -0)

Outside any function:

```diff
@@ -1,1 +1,2 @@
 a
+b
```

### First test case reaching each changed function

#### test Axis_Moves reaches Axis::Move — src/AxisTest.cpp:1

`Axis_Moves` src/AxisTest.cpp:1-5:
```cpp
TEST(Axis, Moves)
{
	Axis axis;
	axis.Move(1);
}
```

## C7 Tests reaching the change

- `Axis_Moves` src/AxisTest.cpp:1 — test file not part of this PR
  - `Axis::Move`: calls it directly (1 argument, src/AxisTest.cpp:4)

## C8 Team rules and check findings

Team rules:

- Every changed function has a test.

Checks on the changed lines:

1. `src/Axis.cpp:3` **Magic number** (warning): kScale has no name.

## C9 Your notes

Check the home move too.

## Not included (budget)

- whole changed functions and callee bodies [Small]

Small leaves out on purpose: call sites, callee bodies, class family, commits, small files and all but the first test case per changed function. Copy Large to get them.
