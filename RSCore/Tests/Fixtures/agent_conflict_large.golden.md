# Resolve the conflict in src/Axis.cpp

Goal: Resolve every conflicting region so the file builds and keeps both intents; where both cannot be kept, say so and pick the safer side. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Size: Large · ≈378 tokens

## Answer format

For each conflicting region: the resolved code, then one line why (what master changed, what my commit changed).
If both intents cannot be kept, say so, pick the safer side, and list what is lost.
Gaps: what this packet did not contain that you needed, at most 3 lines, or "none".

## Contents

- C1 conflicting regions of src/Axis.cpp — src/Axis.cpp:3
- C2 both commit messages for src/Axis.cpp — src/Axis.cpp:1
- C3 what master changed in src/Axis.cpp — src/Axis.cpp:1
- C4 master's side of src/Axis.cpp — src/Axis.cpp:1
- C5 my side of src/Axis.cpp — src/Axis.cpp:1

## Not included (budget)

Nothing was cut.

## C1 conflicting regions of src/Axis.cpp

Region 1 (line 3)

Base (before both):
```cpp
int a = 1;
```

Master:
```cpp
int a = 2;
```

Mine:
```cpp
int a = 3;
```


## C2 both commit messages for src/Axis.cpp

- Master: 9f8e7d6 feat(axis): limit changes
- Mine: 1a2b3c4 fix(axis): clamp target

## C3 what master changed in src/Axis.cpp

```diff
-int a = 1;
+int a = 2;
```

## C4 master's side of src/Axis.cpp

```cpp
MASTER SIDE LINE
```

## C5 my side of src/Axis.cpp

```cpp
MY SIDE LINE
```
