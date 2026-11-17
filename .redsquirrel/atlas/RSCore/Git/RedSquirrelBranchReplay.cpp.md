---
source: RSCore/Git/RedSquirrelBranchReplay.cpp
sha256: 52b66cd61fcfb8350d5a5ae26e32ed4b57e9486e5935a0f7d11e33010d4a3158
made_by: agent (Haiku), from the code at this hash
---
# RedSquirrelBranchReplay.cpp
**In one line:** Moves a branch's own commits onto a newer main branch in steps, with a backup and a way back.

## How it works
- `BranchReplay` runs the steps in order: `Check`, `Fetch`, `Backup`, `List`, `Start`, `PickNextGroup` or `PickAll`, `Verify`, and a push command that is only shown.
- `Backup` makes a backup branch and compares its hash with the branch before anything else is written.
- `List` reads the commits and suggests which to skip. `Start` creates the new branch at the remote main branch and cherry-picks the chosen commits group by group.
- Conflicts go through `Conflicts`, `Resolve`, `ApplyRules`, `MarkResolved` and `Continue`. `Abort` puts the repository back.
- Each git call runs through `RunGit` with an argument list. `ReplayCommand` records the command and its output.
- `ReplayState` is saved in the repository's git folder by `Save`, so a replay can continue after a restart.

## Who uses it
- `RSCore/Command/RedSquirrelReplayCommands.cpp` -> opens a `BranchReplay` and runs its steps for the replay commands.
- `RSCore/Command/RedSquirrelAgentCommands.cpp` -> opens a `BranchReplay` with `ReadReplaySetup`.

## Watch out for
- Nothing starts on a working tree with uncommitted changes. `Check` refuses it.
- `PushCommand` only builds text. The code never runs a push. Keep it that way.
- `BranchNameProblem` refuses names that start with "-". Keep that check on every new branch name.
- `Save` and `Load` decide whether a replay can resume. Changing `ReplayState::ToJson` or `FromJson` breaks saved replays.
- `SetCancel` stops a fetch or the picks between groups. Every call blocks, so run it off the UI thread.
