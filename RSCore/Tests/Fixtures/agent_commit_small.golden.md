# Review commit 0123456

Goal: Review this commit: what it changes, whether the message matches, and what is wrong or missing. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Size: Small · ≈312 tokens

## Answer format

1. What the commit changes, in 3 lines.
2. Problems, one per line: file:line · severity (high/medium/low) · problem · suggested fix.
3. Does the message match the change?
4. Missing tests.
Gaps: what this packet did not contain that you needed, at most 3 lines, or "none".

## Contents

- C1 commit message 0123456
- C2 patch of src/Axis.cpp (+1 -1) — src/Axis.cpp:1

## Not included (budget)

- .env (secret file left out)

Small leaves out on purpose: the long patches of the files, cut to their first lines. Copy Large to get them.

## C1 commit message 0123456

fix(axis): clamp the target

Keeps it inside the limits.

Commit: 0123456
Date: 2026-11-10T09:00:00+01:00

## C2 patch of src/Axis.cpp (+1 -1)

```diff
diff --git a/src/Axis.cpp b/src/Axis.cpp
index 1..2 100644
--- a/src/Axis.cpp
+++ b/src/Axis.cpp
@@ -1,3 +1,3 @@
 int Axis::Move(int target)
 {
-	return target;
+	return Clamp(target);
```
