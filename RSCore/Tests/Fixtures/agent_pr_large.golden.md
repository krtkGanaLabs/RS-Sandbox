# Review story/1145-axis-limits against its story

Goal: Review this pull request against its story and the team's rules. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Where: module `src`
Size: Large · ≈1278 tokens

## Answer format

1. Findings, one per line: file:line · severity (high/medium/low) · problem · suggested fix.
2. Story check: each acceptance criterion → met / not met / unclear, with file:line.
3. Missing tests.
4. Verdict: approve / approve with comments / changes needed.
Gaps (left out by this packet): the content of `.env` [secret file by name, never read].
Other gaps: what else you needed that is not named above, at most 3 lines, or "none".

## Facts (computed)

Computed from the diff, the index and the branch's files; each line names where to check it.

- 1 file read, 1 secret by name not read; 1 changed function (0 new, 1 with a changed signature).
- `Axis::Move` signature changed, src/Axis.cpp:1: `int Axis::Move(int target)` → `int Axis::Move(int target, int speed)`.
- `Axis::Move`: 2 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9, `Drive::Run` src/Drive.cpp:4; not checkable: `Axis::Home` src/Axis.cpp:20.
- `Axis::Move` header declaration not updated: `src/Axis.h:4` `int Move(int target);`.
- `kScale` removed from `src/Axis.cpp` but still referenced at src/Report.cpp:3, src/Scale.h:1.
- Test `Axis_Moves` src/AxisTest.cpp:1 — `Axis::Move`: calls the new signature (2 arguments, src/AxisTest.cpp:4); its file is not part of this PR.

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

## C2 Pull request

Title: Clamp the axis target
Source → target: story/1145-axis-limits → master

Description:

(empty)

## C3 Files

| File | + | - | Changed functions |
|---|---|---|---|
| `.env` | 1 | 0 | 0 |
| `src/Axis.cpp` | 2 | 2 | 1 |

## C4 Commits

- abc1234 fix(axis): clamp the target

## C5 Changed functions and callers

Signature changed (`Axis::Move`); 2 of 3 callers not updated: `Arm::Reach` src/Drive.cpp:9, `Drive::Run` src/Drive.cpp:4. 1 could not be checked: `Axis::Home` src/Axis.cpp:20.
Declaration not updated (`Axis::Move`): `src/Axis.h:4` `int Move(int target);` is unchanged in this PR.

- `src/Axis.cpp`
  - `Axis::Move` src/Axis.cpp:1, signature changed
    - signature before: `int Axis::Move(int target)`
    - called from `Arm::Reach` src/Drive.cpp:9 — not updated
      ```cpp
        7 | void Arm::Reach()
        8 | {
      > 9 | 	axis.Move(5);
        10 | }
      ```
    - called from `Axis::Home` src/Axis.cpp:20 — unknown
    - called from `Drive::Run` src/Drive.cpp:4 — not updated
      ```cpp
        2 | {
        3 | 	Axis axis;
      > 4 | 	axis.Move(5);
        5 | }
        6 |
      ```
    - declared in `src/Axis.h:4` `int Move(int target);` — not changed in this PR

Removed by this change, and what still mentions it:

- `kScale` removed from `src/Axis.cpp`; still referenced in 2 places:
  - src/Report.cpp:3 `return (value * kScale);`
  - src/Scale.h:1 `constexpr int kScale = 2;`

## C6 Diff

### src/Axis.cpp (+2 -2)

In `Axis::Move`:

```diff
@@ -1,6 +1,6 @@
-int Axis::Move(int target)
+int Axis::Move(int target, int speed)
 {
 	Scale scale;
 	int limited = Clamp(target);
-	return (limited * kScale);
+	return (limited * speed);
 }
```

### Whole changed functions

#### Axis::Move (signature changed) — src/Axis.cpp:1

Before (src/Axis.cpp:1-6):
```cpp
int Axis::Move(int target)
{
	Scale scale;
	int limited = Clamp(target);
	return (limited * kScale);
}
```
After (src/Axis.cpp:1-6):
```cpp
int Axis::Move(int target, int speed)
{
	Scale scale;
	int limited = Clamp(target);
	return (limited * speed);
}
```

### Callee bodies

#### callee Clamp — src/Clamp.cpp:2

`Clamp` src/Clamp.cpp:2-5:
```cpp
int Clamp(int value)
{
	return value;
}
```

#### callee Scale::Apply — src/Types.h:1

Body not resolved: the index points at `struct Scale` (src/Types.h:1), which is not a function named `Apply`.

### Whole changed files (after the change)

#### src/Axis.cpp

```
int Axis::Move(int target, int speed)
{
	Scale scale;
	int limited = Clamp(target);
	return (limited * speed);
}
```

## C7 Tests reaching the change

- `Axis_Moves` src/AxisTest.cpp:1 — test file not part of this PR
  - `Axis::Move`: calls the new signature (2 arguments, src/AxisTest.cpp:4)

#### test Axis_Moves reaches Axis::Move — src/AxisTest.cpp:1

`Axis_Moves` src/AxisTest.cpp:1-5:
```cpp
TEST(Axis, Moves)
{
	Axis axis;
	axis.Move(1, 1);
}
```

## C8 Team rules and check findings

Team rules:

- Every changed function has a test.

Checks on the changed lines:

1. `src/Axis.cpp:4` **Magic number** (warning): no name.

## C9 Your notes

Check the home move too.
