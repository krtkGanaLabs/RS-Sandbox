# Explain Axis::Move

Goal: Explain this code so a colleague can change it safely. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Size: Small · ≈438 tokens

## Answer format

1. What it does (3–5 lines).
2. How it is used by its callers.
3. Risks when changing it.
4. Tests that cover it or are missing.
Gaps: what this packet did not contain that you needed, at most 3 lines, or "none".

## Contents

- C1 about Axis::Move — src/Axis.cpp:1
- C2 caller of Axis::Move: Drive::Run — src/Drive.cpp:1
- C3 caller of Axis::Move: Arm::Reach — src/Drive.cpp:2
- C4 caller of Axis::Move: Axis::Home — src/Axis.cpp:20
- C5 callee of Axis::Move: Clamp — src/Clamp.cpp:2
- C6 callee of Axis::Move: Scale::Apply — src/Types.h:1

## Not included (budget)

Nothing was cut.

Small leaves out on purpose: caller call sites, callee bodies, the types used, tests reaching it and recent commits. Copy Large to get them.

## C1 about Axis::Move

Signature: `int Axis::Move(int target, int speed)`

Location: src/Axis.cpp:1 · 6 lines

Purpose: Moves the axis to the target, clamped to the limits.

## C2 caller of Axis::Move: Drive::Run

- caller `void Drive::Run()` src/Drive.cpp:1 (resolved; calls it at src/Drive.cpp:4)

## C3 caller of Axis::Move: Arm::Reach

- caller `Reach()` src/Drive.cpp:2 (resolved; calls it at src/Drive.cpp:2)

## C4 caller of Axis::Move: Axis::Home

- caller `Home()` src/Axis.cpp:20 (resolved; calls it at src/Axis.cpp:20)

## C5 callee of Axis::Move: Clamp

- callee `int Clamp(int value)` src/Clamp.cpp:2 (resolved)

## C6 callee of Axis::Move: Scale::Apply

- callee `struct Scale` src/Types.h:1 (resolved)
