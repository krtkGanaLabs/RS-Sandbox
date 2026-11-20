# Judge and fix Detached thread at src/Axis.cpp:4

Goal: Judge whether this finding of the static checks is right and, if it is, give the smallest fix that follows the rule. Everything you need is below; answer in one pass and do not ask for files.

Repository: demo · branch story/1145-axis-limits · base master @ def5678 · abc1234
Where: module `src`
Size: Small · ≈317 tokens

## Answer format

1. Verdict: real problem or false positive, one line why.
2. The fix as code, following the rule and guideline above.
3. Other places with the same problem, if the packet names them.
Gaps: what this packet did not contain that you needed, at most 3 lines, or "none".

## Contents

- C1 rule detached-thread — src/Axis.cpp:4
- C2 the lines — src/Axis.cpp:4

Small leaves out on purpose: the whole function and similar findings. Copy Large to get them.

## C1 rule detached-thread

- Rule: **Detached thread** (`detached-thread`)
- Source guideline: Style guide §3.2
- Guideline text: G-THR-01 Join or own every thread: detached-thread

## C2 the lines

Finding: std::thread is detached

src/Axis.cpp:4
In `Axis::Move`, src/Axis.cpp:1-6:

```cpp
int Axis::Move(int target, int speed)
{
	Scale scale;
	int limited = Clamp(target);
	return (limited * speed);
}
```
