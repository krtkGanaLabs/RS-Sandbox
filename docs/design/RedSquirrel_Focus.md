# Focus: what is selected, app-wide

One focus decides which branch or pull request every page, flow and context uses. Sessions are chats.
Contract: `RSCore/Git/RedSquirrelFocus.h`. Acceptance tests: `RSCore/Tests/RedSquirrelFocusTests.cpp` (frozen).

## States
| State | Meaning |
|---|---|
| Repo | Repository open, nothing selected. |
| Branch | One branch selected (local or remote). |
| PullRequest | One pull request selected; always includes its source branch, against its target. |

## Events
| Event | Result |
|---|---|
| Open a repository | Repo |
| Select a branch | Branch (a branch with a PR shows "PR available", stays Branch) |
| Select a pull request | PullRequest |
| Clear (✕ on the focus chip) | Repo |
| Open anything bound to a focus (chat, PR, branch, review) | that focus |
| Fetch, tip or base moved, checkout outside the app | same state, data refreshed |
| Navigate (page, tab, Back, Forward) | same state; Back moves through pages within the focus |

## Rules
1. Only explicit picks and opening an item change the focus.
2. Every page shows exactly the focus branch or PR; the header chip shows it with ✕.
3. PullRequest: branch = source, base = target.
4. Context (Copy to agent, chains, Ask, the model) is built only from the focus; same focus and version give identical text.
5. Files = `git diff --name-only <base>...<branch>`, commits = `git log <base>..<branch>`; the base is
   `origin/<target>` when it exists.
6. A focus branch that is not checked out is read with `git show`; a note says it is not checked out.
7. In Branch or PullRequest, Static checks and Atlas default to the changed files; the whole repository is one click away.

## Mapping from before
| Before | Now |
|---|---|
| Session chip (Global, PRs, reviews, branches) | Focus chip, same list |
| Sessions made by hand | Chats |
| A tab group per session | One tab group |
| Branch and base worked out per page | Read the focus |
