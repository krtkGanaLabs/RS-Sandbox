---
source: RSCore/Git/RedSquirrelProcess.cpp
sha256: f59e952cad0e51b73dc6fe60ea12a512577eba5caae20350dfc34090afb94a14
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelProcess.cpp
**In one line:** Runs external programs (git, scripts, tools) without a shell and without a window, either to completion or as a long-lived line-based child.

## How it works
- `RunProcess` starts a program in a folder, sends optional stdin, and waits up to the timeout. Output and errors are read on their own threads. A timeout or a `cancel` flag kills the program.
- `ChildProcess` keeps a program running. `Start` launches it, `WriteLine` sends a line, and `ReadLine` returns the next line of output. `ReadOutput` fills the line queue on a background thread.
- `Stop` ends the child and joins its reader. `ExitCode` is available afterwards.
- On Windows the command line is built by `BuildCommandLine`, which uses `.cmd` and `.bat` wrappers where needed. `EnvironmentBlock` merges the extra environment variables.
- On other systems the code uses pipes and a fork, then a child process that runs the program.

## Who uses it
- `RSCore/Git/RedSquirrelGitService.cpp` -> `RunProcess` for git commands, and `ChildProcess` for the `catFile` helper.
- `RSCore/Git/RedSquirrelGitPlace.cpp` -> `ChildProcess`.
- `RSCore/Git/RedSquirrelBranchReplay.cpp` -> `RunProcess` for git.
- `RSCore/Review/RedSquirrelReview.cpp` -> `RunProcess` for git and `merge-tree`.
- `RSCore/Analysis/RedSquirrelAnalysisRunner.cpp` -> `RunProcess` for analysis tools, with a cancel flag.
- `RSCore/Nightly/RedSquirrelNightlyReal.cpp` -> `RunProcess` for nightly runs.

## Watch out for
- No shell is used, so arguments are passed as they are. On Windows, arguments with shell characters are refused for `.cmd` files.
- The default timeout is 30 seconds. Long git calls need a longer timeout passed in.
- `ChildProcess` is not safe to call `Start`, `WriteLine` or `Stop` from two threads at once. Only `ReadLine` is safe from any thread.
- Stderr from a `ChildProcess` goes nowhere unless `mergeErrors` is set, so a program that logs there is not blocked.
