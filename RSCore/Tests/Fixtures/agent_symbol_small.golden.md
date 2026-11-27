# Explain Axis::Move

Goal: Explain this code so a colleague can change it safely. Use only what is below: where the code of a caller or callee is not shown, do not guess what it does, name it under Gaps. Answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Where: module `src`
Size: Small · ≈602 tokens

## Answer format

1. What it does (3–5 lines).
2. How it is used by its callers.
3. Risks when changing it.
4. Tests that cover it or are missing.
Gaps: what this packet did not contain that you needed, at most 3 lines, or "none".

## Contents

- C1 about Axis::Move — src/Axis.cpp:1
- C2 code of Axis::Move — src/Axis.cpp:1
- C3 caller of Axis::Move: Drive::Run — src/Drive.cpp:1
- C4 caller of Axis::Move: Arm::Reach — src/Drive.cpp:8
- C5 caller of Axis::Move: Axis::Home — src/Axis.cpp:20
- C6 callee of Axis::Move: Clamp — src/Clamp.cpp:2
- C7 callee of Axis::Move: Scale::Apply — src/Types.h:1
- C8 pair of Axis::Move — src/Axis.h:4
- C9 test Axis_Moves reaches Axis::Move — src/AxisTest.cpp:1

Small leaves out on purpose: caller call sites, callee bodies, the types used, tests reaching it and recent commits. Copy Large to get them.

## C1 about Axis::Move

Signature: `int Axis::Move(int target, int speed)`

Location: src/Axis.cpp:1 · 6 lines

Purpose: Moves the axis to the target, clamped to the limits.

## C2 code of Axis::Move

Code (src/Axis.cpp:1-6):
```cpp
int Axis::Move(int target, int speed)
{
	Scale scale;
	int limited = Clamp(target);
	return (limited * speed);
}
```

## C3 caller of Axis::Move: Drive::Run

- caller `void Drive::Run()` src/Drive.cpp:1 (resolved; calls it at src/Drive.cpp:4)

## C4 caller of Axis::Move: Arm::Reach

- caller `Reach()` src/Drive.cpp:8 (resolved; calls it at src/Drive.cpp:8)

## C5 caller of Axis::Move: Axis::Home

- caller `Home()` src/Axis.cpp:20 (resolved; calls it at src/Axis.cpp:20)

## C6 callee of Axis::Move: Clamp

- callee `int Clamp(int value)` src/Clamp.cpp:2 (resolved)

## C7 callee of Axis::Move: Scale::Apply

- callee `struct Scale` src/Types.h:1 (resolved)

## C8 pair of Axis::Move

Declaration of `Axis::Move` in the paired header src/Axis.h:4:
```cpp
	int Move(int target);
```

## C9 test Axis_Moves reaches Axis::Move

`Axis_Moves` src/AxisTest.cpp:1-5:
```cpp
TEST(Axis, Moves)
{
	Axis axis;
	axis.Move(1, 1);
}
```
